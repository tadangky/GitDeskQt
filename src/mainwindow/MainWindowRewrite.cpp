// Changing the commits of a branch: reset, reword, drop, squash, reorder, and copying commits onto it.

#include "mainwindow/MainWindow.h"

#include "git/GitRunner.h"
#include "mainwindow/MainWindowShared.h"
#include "ui/Widgets.h"

#include <QCheckBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDir>
#include <QFile>
#include <QInputDialog>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMessageBox>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QRadioButton>
#include <QVBoxLayout>
#include <algorithm>

namespace {
QString quoted(const QString &subject)
{
    return QLatin1Char('"') + (subject.size() > 70 ? subject.left(69) + QChar(0x2026) : subject) + QLatin1Char('"');
}
} // namespace

void MainWindow::resetToCommit(const QString &sha, const QString &subject)
{
    if (m_repo.isEmpty() || !m_hasHead || m_operation != Operation::None)
        return;
    const QString repo = m_repo;
    m_git->run(repo, {QStringLiteral("rev-list"), QStringLiteral("--count"), sha + QStringLiteral("..HEAD")}, [this, repo, sha, subject](const GitResult &r) {
        if (repo != m_repo)
            return;
        const int leaving = r.outText().trimmed().toInt();
        const QString branch = m_branch.isEmpty() ? tr("HEAD") : m_branch;
        QDialog dlg(this);
        dlg.setObjectName(QStringLiteral("resetDialog"));
        dlg.setWindowTitle(tr("Reset %1").arg(branch));
        dlg.setMinimumWidth(460);
        auto *v = new QVBoxLayout(&dlg);
        auto label = [&](const QString &text) {
            auto *l = new QLabel(text);
            l->setTextFormat(Qt::PlainText);
            l->setWordWrap(true);
            v->addWidget(l);
            return l;
        };
        QString intro = tr("Move %1 to %2 %3.").arg(branch, sha.left(8), quoted(subject));
        if (leaving > 0)
            intro += QLatin1Char(' ') + (leaving == 1 ? tr("1 commit leaves the branch.") : tr("%1 commits leave the branch.").arg(leaving));
        label(intro);
        if (m_hasUpstream && leaving > m_ahead)
            label(tr("Some of them are already on %1: you will need to force push.").arg(remoteName()));
        v->addSpacing(6);
        auto *soft = new QRadioButton(tr("Soft: keep all their changes, ready to commit"));
        auto *mixed = new QRadioButton(tr("Mixed: keep all their changes, as edited files"));
        auto *hard = new QRadioButton(tr("Hard: throw their changes away"));
        soft->setObjectName(QStringLiteral("resetSoft"));
        mixed->setObjectName(QStringLiteral("resetMixed"));
        hard->setObjectName(QStringLiteral("resetHard"));
        for (QRadioButton *b : {soft, mixed, hard})
            v->addWidget(b);
        mixed->setChecked(true);
        QCheckBox *keep = nullptr;
        if (!m_changes.isEmpty()) {
            keep = new QCheckBox(tr("Put my uncommitted changes in a stash first"));
            keep->setObjectName(QStringLiteral("resetStash"));
            keep->setChecked(true);
            keep->setEnabled(false);
            keep->setToolTip(tr("Without it, a hard reset deletes them for good"));
            connect(hard, &QRadioButton::toggled, keep, &QWidget::setEnabled);
            v->addWidget(keep);
        }
        v->addSpacing(6);
        auto *back = label(tr("To undo this later, reset to %1.").arg(m_headSha.left(10)));
        back->setTextInteractionFlags(Qt::TextSelectableByMouse);
        auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
        buttons->button(QDialogButtonBox::Ok)->setText(tr("Reset"));
        v->addWidget(buttons);
        connect(buttons, &QDialogButtonBox::accepted, &dlg, &QDialog::accept);
        connect(buttons, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);
        if (dlg.exec() != QDialog::Accepted || repo != m_repo)
            return;
        const QString mode = soft->isChecked() ? QStringLiteral("--soft") : hard->isChecked() ? QStringLiteral("--hard") : QStringLiteral("--mixed");
        const QString from = m_headSha.left(10);
        auto reset = [this, repo, mode, sha, branch, from] {
            runOp(tr("Resetting %1 (it was at %2)").arg(branch, from), repo, {QStringLiteral("reset"), mode, sha});
        };
        if (hard->isChecked() && keep && keep->isChecked())
            runOp(tr("Stashing changes"), repo,
                  {QStringLiteral("stash"), QStringLiteral("push"), QStringLiteral("-u"), QStringLiteral("-m"),
                   QStringLiteral("GitDesk Qt: before resetting %1").arg(branch)},
                  reset);
        else
            reset();
    });
}

// Finds the commits in the current branch and hands over the todo list base: every commit from the oldest of
// them up to HEAD, oldest first.
void MainWindow::withCommitRange(const QString &title, const QStringList &shas, std::function<void(const QStringList &range)> go)
{
    if (m_operation != Operation::None) {
        showError(title, tr("Finish or abort the current merge, rebase or cherry-pick first."));
        return;
    }
    const QString repo = m_repo;
    m_git->run(repo, {QStringLiteral("rev-list"), QStringLiteral("--topo-order"), QStringLiteral("HEAD")}, [this, repo, title, shas, go](const GitResult &r) {
        if (repo != m_repo)
            return;
        QStringList missing = shas, range;
        for (const QByteArray &line : r.out.split('\n')) {
            if (missing.isEmpty() || line.trimmed().isEmpty())
                break;
            const QString sha = QString::fromLatin1(line.trimmed());
            range.prepend(sha);
            missing.removeAll(sha);
        }
        if (!missing.isEmpty()) {
            showError(title, tr("%1 is not part of the current branch.").arg(missing.first().left(8)));
            return;
        }
        go(range);
    });
}

void MainWindow::rewordCommit(const QString &sha)
{
    withCommitRange(tr("Edit commit message"), {sha}, [this, sha](const QStringList &range) {
        const QString repo = m_repo;
        m_git->run(repo, {QStringLiteral("show"), QStringLiteral("-s"), QStringLiteral("--format=%B"), sha}, [this, repo, sha, range](const GitResult &r) {
            if (repo != m_repo || m_gitDir.isEmpty())
                return;
            const QString old = r.outText().trimmed();
            QDialog dlg(this);
            dlg.setObjectName(QStringLiteral("rewordDialog"));
            dlg.setWindowTitle(tr("Edit commit message"));
            dlg.setMinimumWidth(480);
            auto *v = new QVBoxLayout(&dlg);
            auto *summary = new QLineEdit(old.section(QLatin1Char('\n'), 0, 0));
            summary->setObjectName(QStringLiteral("rewordSummary"));
            auto *body = new QPlainTextEdit(old.section(QLatin1Char('\n'), 1).trimmed());
            body->setObjectName(QStringLiteral("rewordDescription"));
            v->addWidget(new QLabel(tr("New message for %1:").arg(sha.left(8))));
            v->addWidget(summary);
            v->addWidget(body, 1);
            auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
            QPushButton *ok = buttons->button(QDialogButtonBox::Ok);
            ok->setText(tr("Save message"));
            v->addWidget(buttons);
            connect(summary, &QLineEdit::textChanged, ok, [ok](const QString &t) { ok->setEnabled(!t.trimmed().isEmpty()); });
            connect(buttons, &QDialogButtonBox::accepted, &dlg, &QDialog::accept);
            connect(buttons, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);
            if (dlg.exec() != QDialog::Accepted || repo != m_repo)
                return;
            QString message = summary->text().trimmed();
            if (const QString d = body->toPlainText().trimmed(); !d.isEmpty())
                message += QStringLiteral("\n\n") + d;
            if (message == old)
                return;
            const QString file = QDir(m_gitDir).filePath(QStringLiteral("GITDESK_REWORD_MSG"));
            QFile f(file);
            if (!f.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
                showError(tr("Edit commit message"), f.errorString());
                return;
            }
            f.write(message.toUtf8() + '\n');
            f.close();
            QStringList todo;
            for (const QString &s : range) {
                todo << QStringLiteral("pick ") + s;
                if (s == sha)
                    todo << QStringLiteral("exec git commit --amend -q --no-verify --allow-empty -F ") + shellQuote(QDir::fromNativeSeparators(file));
            }
            rewriteHistory(tr("Editing commit message"), range.first(), todo);
        });
    });
}

void MainWindow::dropCommits(const QStringList &shas)
{
    const QString title = shas.size() == 1 ? tr("Drop commit") : tr("Drop %1 commits").arg(shas.size());
    withCommitRange(title, shas, [this, title, shas](const QStringList &range) {
        QStringList subjects;
        for (const CommitInfo &c : std::as_const(m_commits))
            if (shas.contains(c.sha) && subjects.size() < 8)
                subjects << QStringLiteral("%1  %2").arg(c.shortSha, c.subject.left(70));
        if (shas.size() > subjects.size())
            subjects << QStringLiteral("…");
        QMessageBox box(QMessageBox::Warning, title,
                        tr("Remove from the branch, with their changes:") + QStringLiteral("\n\n") + subjects.join(QLatin1Char('\n'))
                            + QStringLiteral("\n\n") + tr("To undo this later, reset to %1.").arg(m_headSha.left(10)),
                        QMessageBox::Cancel, this);
        box.setTextFormat(Qt::PlainText);
        QPushButton *drop = box.addButton(tr("Drop"), QMessageBox::DestructiveRole);
        box.setDefaultButton(QMessageBox::Cancel);
        const QString repo = m_repo;
        box.exec();
        if (box.clickedButton() != drop || repo != m_repo)
            return;
        QStringList todo;
        for (const QString &s : range)
            if (!shas.contains(s))
                todo << QStringLiteral("pick ") + s;
        if (todo.isEmpty())
            todo << QStringLiteral("noop"); // an empty list would cancel the rebase
        rewriteHistory(title, range.first(), todo);
    });
}

void MainWindow::onHistoryRowsMoved()
{
    QStringList order;
    for (int i = 0; i < m_historyList->count(); ++i)
        order << m_historyList->item(i)->data(CommitDelegate::ShaRole).toString();
    reorderCommits(order);
}

void MainWindow::reorderCommits(const QStringList &newOrder)
{
    auto restore = [this] {
        m_historyKey.clear();
        loadHistory();
    };
    if (newOrder.size() != m_commits.size() || !plainLog()) {
        restore();
        return;
    }
    int deepest = -1;
    for (int i = 0; i < newOrder.size(); ++i)
        if (newOrder[i] != m_commits[i].sha)
            deepest = i;
    if (deepest < 0)
        return;
    QStringList todo;
    for (int k = deepest; k >= 0; --k)
        todo << QStringLiteral("pick ") + newOrder[k];
    rewriteHistory(tr("Reordering commits"), m_commits[deepest].sha, todo);
}

void MainWindow::squashCommits(const QStringList &shas)
{
    QList<int> idx;
    for (const QString &s : shas)
        for (int i = 0; i < m_commits.size(); ++i)
            if (m_commits[i].sha == s)
                idx << i;
    if (idx.size() < 2)
        return;
    std::sort(idx.begin(), idx.end(), std::greater<int>()); // oldest first
    QStringList ordered;
    for (int i : idx)
        ordered << m_commits[i].sha;
    const QString repo = m_repo;
    // Full messages, oldest first, to start the squashed message from.
    m_git->run(repo, QStringList{QStringLiteral("show"), QStringLiteral("-s"), QStringLiteral("--no-walk=unsorted"), QStringLiteral("--format=%B%x1e")} + ordered,
               [this, repo, idx, ordered](const GitResult &r) {
                   if (repo != m_repo)
                       return;
                   QStringList msgs;
                   for (const QString &m : r.outText().split(QChar(0x1e)))
                       if (const QString t = m.trimmed(); !t.isEmpty())
                           msgs << t;
                   const QString first = msgs.value(0);
                   QString summary = first.section(QLatin1Char('\n'), 0, 0);
                   QStringList rest;
                   if (const QString body = first.section(QLatin1Char('\n'), 1).trimmed(); !body.isEmpty())
                       rest << body;
                   rest += msgs.mid(1);

                   QDialog dlg(this);
                   dlg.setObjectName(QStringLiteral("squashDialog"));
                   dlg.setWindowTitle(tr("Squash %n commits", nullptr, int(idx.size())));
                   dlg.setMinimumWidth(480);
                   auto *v = new QVBoxLayout(&dlg);
                   auto *intro = new QLabel(tr("The %n selected commits become one commit with this message:", nullptr, int(idx.size())));
                   intro->setWordWrap(true);
                   v->addWidget(intro);
                   auto *sum = new QLineEdit(summary);
                   sum->setObjectName(QStringLiteral("squashSummary"));
                   v->addWidget(sum);
                   auto *desc = new QPlainTextEdit(rest.join(QStringLiteral("\n\n")));
                   desc->setObjectName(QStringLiteral("squashDescription"));
                   v->addWidget(desc, 1);
                   auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
                   buttons->button(QDialogButtonBox::Ok)->setText(tr("Squash"));
                   v->addWidget(buttons);
                   connect(buttons, &QDialogButtonBox::accepted, &dlg, &QDialog::accept);
                   connect(buttons, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);
                   connect(sum, &QLineEdit::textChanged, buttons, [buttons](const QString &t) {
                       buttons->button(QDialogButtonBox::Ok)->setEnabled(!t.trimmed().isEmpty());
                   });
                   if (dlg.exec() != QDialog::Accepted || m_gitDir.isEmpty())
                       return;
                   QString message = sum->text().trimmed();
                   if (const QString d = desc->toPlainText().trimmed(); !d.isEmpty())
                       message += QStringLiteral("\n\n") + d;
                   const QString msgFile = QDir(m_gitDir).filePath(QStringLiteral("GITDESK_SQUASH_MSG"));
                   QFile f(msgFile);
                   if (!f.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
                       showError(tr("Squash commits"), f.errorString());
                       return;
                   }
                   f.write(message.toUtf8() + '\n');
                   f.close();

                   const int oldest = idx.first();
                   QStringList todo{QStringLiteral("pick ") + ordered.first()};
                   for (int k = 1; k < ordered.size(); ++k)
                       todo << QStringLiteral("fixup ") + ordered[k];
                   todo << QStringLiteral("exec git commit --amend -q --no-verify -F ") + shellQuote(QDir::fromNativeSeparators(msgFile));
                   for (int i = oldest - 1; i >= 0; --i)
                       if (!idx.contains(i))
                           todo << QStringLiteral("pick ") + m_commits[i].sha;
                   rewriteHistory(tr("Squashing %n commits", nullptr, int(idx.size())), ordered.first(), todo);
               });
}

// Runs an interactive rebase with a ready-made todo list, starting below the commit `oldest`.
void MainWindow::rewriteHistory(const QString &label, const QString &oldest, const QStringList &todo)
{
    auto restore = [this] {
        m_historyKey.clear();
        loadHistory();
    };
    if (oldest.isEmpty() || m_gitDir.isEmpty()) {
        restore();
        return;
    }
    if (m_operation != Operation::None) {
        showError(label, tr("Finish or abort the current merge, rebase or cherry-pick first."));
        restore();
        return;
    }
    const QString repo = m_repo;
    m_git->run(repo, {QStringLiteral("branch"), QStringLiteral("-r"), QStringLiteral("--contains"), oldest},
               [this, repo, label, oldest, todo, restore](const GitResult &remotes) {
        if (repo != m_repo)
            return;
        const bool pushed = remotes.ok() && !remotes.outText().trimmed().isEmpty();
        m_git->run(repo, {QStringLiteral("rev-parse"), QStringLiteral("--verify"), QStringLiteral("-q"), oldest + QStringLiteral("^")},
                   [this, repo, label, todo, pushed, restore](const GitResult &parent) {
                       if (repo != m_repo)
                           return;
                       const QString base = parent.ok() ? parent.outText().trimmed() : QString();
                       const QString range = base.isEmpty() ? QStringLiteral("HEAD") : base + QStringLiteral("..HEAD");
                       m_git->run(repo, {QStringLiteral("rev-list"), QStringLiteral("--merges"), range},
                                  [this, repo, label, todo, pushed, restore, base](const GitResult &merges) {
                                      if (repo != m_repo)
                                          return;
                                      if (!merges.outText().trimmed().isEmpty()) {
                                          showError(label, tr("These commits include a merge, which cannot be rewritten here."));
                                          restore();
                                          return;
                                      }
                                      if (pushed
                                          && QMessageBox::warning(this, label,
                                                                  tr("Some of these commits are already on %1. After rewriting them "
                                                                     "you will need to force push.\n\nContinue?")
                                                                      .arg(remoteName()),
                                                                  QMessageBox::Yes | QMessageBox::No, QMessageBox::No)
                                                 != QMessageBox::Yes) {
                                          restore();
                                          return;
                                      }
                                      const QString todoFile = QDir(m_gitDir).filePath(QStringLiteral("GITDESK_REBASE_TODO"));
                                      QFile f(todoFile);
                                      if (!f.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
                                          showError(label, f.errorString());
                                          restore();
                                          return;
                                      }
                                      f.write(todo.join(QLatin1Char('\n')).toUtf8() + '\n');
                                      f.close();
                                      m_historyKey.clear(); // the list is rebuilt whatever happens
                                      runOp(label, repo,
                                            {QStringLiteral("-c"),
                                             QStringLiteral("sequence.editor=cp ") + shellQuote(QDir::fromNativeSeparators(todoFile)),
                                             QStringLiteral("-c"), QStringLiteral("core.editor=true"),
                                             QStringLiteral("-c"), QStringLiteral("rebase.missingCommitsCheck=ignore"),
                                             QStringLiteral("rebase"), QStringLiteral("-i"), QStringLiteral("--autostash"),
                                             base.isEmpty() ? QStringLiteral("--root") : base});
                                  });
                   });
    });
}

void MainWindow::chooseRef(const QString &title, const QString &label, std::function<void(QString)> onChosen)
{
    const QString repo = m_repo;
    m_git->run(repo, {QStringLiteral("for-each-ref"), QStringLiteral("--format=%(refname:short)"), QStringLiteral("refs/heads"),
                      QStringLiteral("refs/remotes")},
               [this, repo, title, label, onChosen](const GitResult &r) {
                   if (repo != m_repo)
                       return;
                   QStringList refs;
                   for (const QString &x : r.outText().split(QLatin1Char('\n'), Qt::SkipEmptyParts)) {
                       const QString t = x.trimmed();
                       if (t != m_branch && !t.endsWith(QLatin1String("/HEAD")) && !m_remotes.contains(t) && !optionLike(t))
                           refs << t;
                   }
                   if (refs.isEmpty()) {
                       QMessageBox::information(this, title, tr("There is no other branch."));
                       return;
                   }
                   bool ok = false;
                   const QString ref = QInputDialog::getItem(this, title, label, refs, 0, false, &ok);
                   if (ok && !ref.isEmpty())
                       onChosen(ref);
               });
}

void MainWindow::cherryPickFromBranch()
{
    if (m_repo.isEmpty() || !m_hasHead)
        return;
    if (m_operation != Operation::None) {
        QMessageBox::information(this, tr("Cherry-pick"), tr("Finish or abort the %1 first.").arg(operationGitName()));
        return;
    }
    chooseRef(tr("Cherry-pick"), tr("Take commits from:"), [this](const QString &ref) {
        const QString repo = m_repo;
        m_git->run(repo, {QStringLiteral("log"), QStringLiteral("-n"), QStringLiteral("300"), QStringLiteral("--no-merges"),
                          QStringLiteral("--format=%H%x1f%h%x1f%an%x1f%ae%x1f%aI%x1f%s%x1f%D%x1e"), QStringLiteral("HEAD..") + ref,
                          QStringLiteral("--")},
                   [this, repo, ref](const GitResult &r) {
                       if (repo != m_repo)
                           return;
                       if (!r.ok()) {
                           showError(tr("Cherry-pick"), r.errorText());
                           return;
                       }
                       const QVector<CommitInfo> commits = GitParse::log(r.out);
                       if (commits.isEmpty()) {
                           QMessageBox::information(this, tr("Cherry-pick"),
                                                    tr("%1 has no commits that are not already in %2.").arg(ref, m_branch));
                           return;
                       }
                       QDialog dlg(this);
                       dlg.setWindowTitle(tr("Cherry-pick from %1").arg(ref));
                       dlg.resize(560, 480);
                       auto *v = new QVBoxLayout(&dlg);
                       v->addWidget(new QLabel(tr("Check the commits to copy onto %1 (applied oldest first):")
                                                   .arg(m_branch.isEmpty() ? tr("HEAD") : m_branch)));
                       auto *list = new QListWidget;
                       for (const CommitInfo &c : commits) {
                           auto *it = new QListWidgetItem(QStringLiteral("%1  %2  —  %3").arg(c.shortSha, c.subject, c.author));
                           it->setData(Qt::UserRole, c.sha);
                           it->setFlags(it->flags() | Qt::ItemIsUserCheckable);
                           it->setCheckState(Qt::Unchecked);
                           list->addItem(it);
                       }
                       v->addWidget(list, 1);
                       auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
                       buttons->button(QDialogButtonBox::Ok)->setText(tr("Cherry-pick"));
                       v->addWidget(buttons);
                       connect(buttons, &QDialogButtonBox::accepted, &dlg, &QDialog::accept);
                       connect(buttons, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);
                       connect(list, &QListWidget::itemDoubleClicked, &dlg, [](QListWidgetItem *it) {
                           it->setCheckState(it->checkState() == Qt::Checked ? Qt::Unchecked : Qt::Checked);
                       });
                       if (dlg.exec() != QDialog::Accepted)
                           return;
                       QStringList shas;
                       for (int i = list->count() - 1; i >= 0; --i) // the log is newest first
                           if (list->item(i)->checkState() == Qt::Checked)
                               shas << list->item(i)->data(Qt::UserRole).toString();
                       if (shas.isEmpty())
                           return;
                       runOp(tr("Cherry-picking %n commit(s)", nullptr, int(shas.size())), repo,
                             QStringList{QStringLiteral("cherry-pick")} + shas);
                   });
    });
}

void MainWindow::cherryPickCommits(const QStringList &shas)
{
    if (m_repo.isEmpty() || !m_hasHead || m_operation != Operation::None)
        return;
    QStringList ordered; // oldest first
    for (const CommitInfo &c : std::as_const(m_commits))
        if (shas.contains(c.sha)) {
            if (c.parents.size() > 1) {
                showError(tr("Cherry-pick"), tr("%1 is a merge commit, which cannot be cherry-picked here.").arg(c.shortSha));
                return;
            }
            ordered.prepend(c.sha);
        }
    if (ordered.isEmpty())
        return;
    const QString repo = m_repo;
    m_git->run(repo, QStringList{QStringLiteral("rev-list")} + ordered + QStringList{QStringLiteral("--not"), QStringLiteral("HEAD")},
               [this, repo, ordered](const GitResult &r) {
                   if (repo != m_repo)
                       return;
                   if (!r.ok()) {
                       showError(tr("Cherry-pick"), r.errorText());
                       return;
                   }
                   const QString onto = m_branch.isEmpty() ? tr("HEAD") : m_branch;
                   for (const QString &sha : ordered)
                       if (!r.out.contains(sha.toLatin1())) {
                           QMessageBox::information(this, tr("Cherry-pick"), tr("%1 is already in %2.").arg(sha.left(8), onto));
                           return;
                       }
                   if (QMessageBox::question(this, tr("Cherry-pick"),
                                             ordered.size() == 1 ? tr("Copy commit %1 onto %2?").arg(ordered.first().left(8), onto)
                                                                 : tr("Copy %1 commits onto %2, oldest first?").arg(ordered.size()).arg(onto))
                           != QMessageBox::Yes
                       || repo != m_repo)
                       return;
                   runOp(ordered.size() == 1 ? tr("Cherry-picking %1").arg(ordered.first().left(8)) : tr("Cherry-picking %1 commits").arg(ordered.size()),
                         repo, QStringList{QStringLiteral("cherry-pick")} + ordered);
               });
}

void MainWindow::rebaseOnto()
{
    if (m_repo.isEmpty() || !m_hasHead || m_branch.isEmpty()) {
        QMessageBox::information(this, tr("Rebase"), tr("Switch to the branch you want to rebase first."));
        return;
    }
    if (m_operation != Operation::None) {
        QMessageBox::information(this, tr("Rebase"), tr("Finish or abort the %1 first.").arg(operationGitName()));
        return;
    }
    chooseRef(tr("Rebase %1").arg(m_branch), tr("Replay the commits of %1 on top of:").arg(m_branch), [this](const QString &ref) {
        QString text = tr("Rebase %1 onto %2?\n\nYour commits are re-applied one by one on top of %2. "
                          "If a conflict happens you can resolve it, continue, skip or abort.")
                           .arg(m_branch, ref);
        if (m_hasUpstream)
            text += tr("\n\n%1 has been pushed: after the rebase you will need to force push.").arg(m_branch);
        QMessageBox box(QMessageBox::Question, tr("Rebase"), text, QMessageBox::Yes | QMessageBox::No, this);
        box.setTextFormat(Qt::PlainText);
        if (box.exec() != QMessageBox::Yes)
            return;
        if (!m_changes.isEmpty()) {
            QMessageBox::information(this, tr("Rebase"), tr("Commit or stash your local changes before rebasing."));
            return;
        }
        runOp(tr("Rebasing %1 onto %2").arg(m_branch, ref), m_repo,
              {QStringLiteral("-c"), QStringLiteral("core.editor=true"), QStringLiteral("rebase"), ref});
    });
}
