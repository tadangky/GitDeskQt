// Advanced git operations of MainWindow: amend / undo commit, tags, cherry-pick, rebase,
// force push and the merge / rebase / cherry-pick / revert conflict workflow.

#include "MainWindow.h"

#include "DiffView.h"
#include "GitRunner.h"
#include "Widgets.h"

#include <QCheckBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QFormLayout>
#include <QInputDialog>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QStatusBar>
#include <QMessageBox>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QRegularExpression>
#include <QTabWidget>
#include <QTemporaryFile>
#include <QVBoxLayout>

#include <memory>

namespace {

bool optionLike(const QString &name)
{
    return name.startsWith(QLatin1Char('-'));
}

QStringList splitMessage(const QString &msg)
{
    const QString m = msg.trimmed();
    const qsizetype nl = m.indexOf(QLatin1Char('\n'));
    if (nl < 0)
        return {m, QString()};
    return {m.left(nl).trimmed(), m.mid(nl + 1).trimmed()};
}

} // namespace

// ───────────────────────────── operation state ─────────────────────────────

void MainWindow::detectOperation()
{
    Operation op = Operation::None;
    QString onto;
    if (!m_gitDir.isEmpty()) {
        const QDir g(m_gitDir);
        if (g.exists(QStringLiteral("rebase-merge")) || g.exists(QStringLiteral("rebase-apply"))) {
            op = Operation::Rebase;
            for (const char *dir : {"rebase-merge", "rebase-apply"}) {
                QFile f(g.filePath(QLatin1String(dir) + QStringLiteral("/head-name")));
                if (f.open(QIODevice::ReadOnly)) {
                    onto = QString::fromUtf8(f.readAll()).trimmed().remove(QStringLiteral("refs/heads/"));
                    break;
                }
            }
        } else if (g.exists(QStringLiteral("MERGE_HEAD"))) {
            op = Operation::Merge;
        } else if (g.exists(QStringLiteral("CHERRY_PICK_HEAD"))) {
            op = Operation::CherryPick;
        } else if (g.exists(QStringLiteral("REVERT_HEAD"))) {
            op = Operation::Revert;
        }
    }
    const bool started = (op != Operation::None && m_operation != op);
    m_operation = op;
    m_operationBranch = onto;
    if (started && op == Operation::Merge && m_summary->text().trimmed().isEmpty()) {
        QFile f(QDir(m_gitDir).filePath(QStringLiteral("MERGE_MSG")));
        if (f.open(QIODevice::ReadOnly)) {
            QStringList lines;
            for (const QString &l : QString::fromUtf8(f.readAll()).split(QLatin1Char('\n')))
                if (!l.startsWith(QLatin1Char('#')))
                    lines << l;
            const QStringList parts = splitMessage(lines.join(QLatin1Char('\n')));
            m_summary->setText(parts.value(0));
            m_description->setPlainText(parts.value(1));
        }
    }
    updateOperationBanner();
    updateCommitButton();
}

int MainWindow::conflictCount() const
{
    int n = 0;
    for (const FileChange &c : m_changes)
        if (c.isConflicted())
            ++n;
    return n;
}

void MainWindow::updateOperationBanner()
{
    if (m_operation == Operation::None) {
        m_opBanner->hide();
        return;
    }
    const int conflicts = conflictCount();
    QString what;
    switch (m_operation) {
    case Operation::Merge: what = tr("Merge in progress"); break;
    case Operation::Rebase:
        what = m_operationBranch.isEmpty() ? tr("Rebase in progress") : tr("Rebasing %1").arg(m_operationBranch);
        break;
    case Operation::CherryPick: what = tr("Cherry-pick in progress"); break;
    case Operation::Revert: what = tr("Revert in progress"); break;
    case Operation::None: break;
    }
    const QString state = conflicts > 0 ? tr("%n conflicted file(s) — right-click a file to resolve it.", nullptr, conflicts)
                                        : tr("All conflicts resolved.");
    m_opLabel->setText(what + QStringLiteral("\n") + state);
    m_opContinue->setText(m_operation == Operation::Merge ? tr("Commit merge") : tr("Continue"));
    m_opContinue->setEnabled(conflicts == 0);
    m_opSkip->setVisible(m_operation == Operation::Rebase || m_operation == Operation::CherryPick);
    m_opBanner->show();
}

QString MainWindow::operationGitName() const
{
    switch (m_operation) {
    case Operation::Merge: return QStringLiteral("merge");
    case Operation::Rebase: return QStringLiteral("rebase");
    case Operation::CherryPick: return QStringLiteral("cherry-pick");
    case Operation::Revert: return QStringLiteral("revert");
    case Operation::None: break;
    }
    return QString();
}

void MainWindow::continueOperation()
{
    if (m_operation == Operation::None)
        return;
    if (const int n = conflictCount(); n > 0) {
        QMessageBox::information(this, tr("Continue"), tr("Resolve the %n conflicted file(s) first.", nullptr, n));
        return;
    }
    const QString repo = m_repo;
    const QString op = operationGitName();
    // A merge is committed with the message in the commit box (prefilled from MERGE_MSG).
    auto msgFile = std::make_shared<QTemporaryFile>();
    if (m_operation == Operation::Merge && !m_summary->text().trimmed().isEmpty() && msgFile->open()) {
        QString msg = m_summary->text().trimmed();
        if (!m_description->toPlainText().trimmed().isEmpty())
            msg += QStringLiteral("\n\n") + m_description->toPlainText().trimmed();
        msgFile->write(msg.toUtf8());
        msgFile->close();
    }
    // Resolved files may have been edited after being marked; take the working tree version of tracked files.
    m_git->run(repo, {QStringLiteral("add"), QStringLiteral("-u")}, [this, repo, op, msgFile](const GitResult &r) {
        if (!r.ok()) {
            showError(tr("Continue"), r.errorText());
            return;
        }
        // core.editor=true accepts the prepared message without opening an editor.
        QStringList args{QStringLiteral("-c"), QStringLiteral("core.editor=true")};
        if (op == QLatin1String("merge") && !msgFile->fileName().isEmpty())
            args << QStringLiteral("commit") << QStringLiteral("-F") << msgFile->fileName();
        else if (op == QLatin1String("merge"))
            args << QStringLiteral("commit") << QStringLiteral("--no-edit");
        else
            args << op << QStringLiteral("--continue");
        runOp(tr("Continuing %1").arg(op), repo, args, [this, msgFile] {
            m_summary->clear();
            m_description->clear();
        });
    });
}

void MainWindow::abortOperation()
{
    if (m_operation == Operation::None)
        return;
    const QString op = operationGitName();
    QMessageBox box(QMessageBox::Warning, tr("Abort %1").arg(op),
                    tr("Abort the %1 and go back to the state before it started?\n"
                       "Conflict resolutions made so far are lost.").arg(op),
                    QMessageBox::Yes | QMessageBox::No, this);
    box.setDefaultButton(QMessageBox::No);
    if (box.exec() != QMessageBox::Yes)
        return;
    runOp(tr("Aborting %1").arg(op), m_repo, {op, QStringLiteral("--abort")}, [this] {
        m_summary->clear();
        m_description->clear();
    });
}

void MainWindow::skipOperation()
{
    if (m_operation != Operation::Rebase && m_operation != Operation::CherryPick)
        return;
    const QString op = operationGitName();
    if (QMessageBox::question(this, tr("Skip commit"), tr("Skip the commit that is being applied? Its changes are dropped."))
        != QMessageBox::Yes)
        return;
    runOp(tr("Skipping commit"), m_repo, {QStringLiteral("-c"), QStringLiteral("core.editor=true"), op, QStringLiteral("--skip")});
}

// "ours" / "theirs" swap meaning during a rebase: ours is the branch being rebased onto.
QString MainWindow::sideLabel(bool ours) const
{
    if (m_operation == Operation::Rebase)
        return ours ? tr("Use the version from %1 (rebasing onto)").arg(tr("upstream"))
                    : tr("Use the version from the commit being applied");
    return ours ? tr("Use my version (current branch)") : tr("Use the incoming version");
}

void MainWindow::resolveConflict(const QString &path, ConflictResolution how)
{
    const QString repo = m_repo;
    if (how == ConflictResolution::MarkResolved) {
        QFile f(absPath(path));
        if (f.exists() && f.open(QIODevice::ReadOnly)) {
            const QByteArray data = f.read(8 * 1024 * 1024);
            if (data.contains("\n<<<<<<< ") || data.startsWith("<<<<<<< ") || data.contains("\n>>>>>>> ")) {
                QMessageBox box(QMessageBox::Warning, tr("Mark as resolved"),
                                tr("%1 still contains conflict markers (<<<<<<< / >>>>>>>).\nMark it as resolved anyway?")
                                    .arg(path),
                                QMessageBox::Yes | QMessageBox::No, this);
                box.setTextFormat(Qt::PlainText);
                box.setDefaultButton(QMessageBox::No);
                if (box.exec() != QMessageBox::Yes)
                    return;
            }
        }
        const bool exists = QFileInfo::exists(absPath(path));
        runOp(tr("Marking %1 as resolved").arg(path), repo,
              exists ? QStringList{QStringLiteral("add"), QStringLiteral("--"), path}
                     : QStringList{QStringLiteral("rm"), QStringLiteral("-q"), QStringLiteral("--"), path});
        return;
    }
    const QString side = how == ConflictResolution::Ours ? QStringLiteral("--ours") : QStringLiteral("--theirs");
    m_git->run(repo, {QStringLiteral("checkout"), side, QStringLiteral("--"), path}, [this, repo, path](const GitResult &r) {
        if (!r.ok()) {
            // That side deleted the file: resolving to it means deleting.
            if (r.errorText().contains(QLatin1String("does not have"))) {
                runOp(tr("Resolving %1 (deleted)").arg(path), repo, {QStringLiteral("rm"), QStringLiteral("-q"), QStringLiteral("--"), path});
                return;
            }
            showError(tr("Resolve conflict"), r.errorText());
            refresh();
            return;
        }
        runOp(tr("Resolving %1").arg(path), repo, {QStringLiteral("add"), QStringLiteral("--"), path});
    });
}

// ───────────────────────────── amend / undo ─────────────────────────────

void MainWindow::onAmendToggled(bool on)
{
    if (!on) {
        if (m_summary->text() + QStringLiteral("\n\n") + m_description->toPlainText() == m_amendLoadedMsg) {
            m_summary->clear();
            m_description->clear();
        }
        m_amendLoadedMsg.clear();
        updateCommitButton();
        return;
    }
    if (!m_hasHead) {
        m_amend->setChecked(false);
        return;
    }
    const QString repo = m_repo;
    m_git->run(repo, {QStringLiteral("branch"), QStringLiteral("-r"), QStringLiteral("--contains"), QStringLiteral("HEAD")},
               [this, repo](const GitResult &pushed) {
                   if (repo != m_repo || !m_amend->isChecked())
                       return;
                   if (pushed.ok() && !pushed.outText().trimmed().isEmpty()) {
                       QMessageBox box(QMessageBox::Warning, tr("Amend last commit"),
                                       tr("The last commit has already been pushed.\n\nAmending rewrites it: you will need to "
                                          "force push, and anyone who pulled it will have to fix their copy.\n\nAmend anyway?"),
                                       QMessageBox::Yes | QMessageBox::No, this);
                       box.setDefaultButton(QMessageBox::No);
                       if (box.exec() != QMessageBox::Yes) {
                           m_amend->setChecked(false);
                           return;
                       }
                   }
                   m_git->run(repo, {QStringLiteral("log"), QStringLiteral("-1"), QStringLiteral("--format=%B")},
                              [this, repo](const GitResult &r) {
                                  if (repo != m_repo || !m_amend->isChecked() || !r.ok())
                                      return;
                                  const QStringList parts = splitMessage(r.outText());
                                  m_summary->setText(parts.value(0));
                                  m_description->setPlainText(parts.value(1));
                                  m_amendLoadedMsg = m_summary->text() + QStringLiteral("\n\n") + m_description->toPlainText();
                                  updateCommitButton();
                              });
               });
    updateCommitButton();
}

void MainWindow::undoLastCommit()
{
    if (m_repo.isEmpty() || !m_hasHead)
        return;
    if (m_operation != Operation::None) {
        QMessageBox::information(this, tr("Undo last commit"), tr("Finish or abort the %1 first.").arg(operationGitName()));
        return;
    }
    const QString repo = m_repo;
    m_git->run(repo, {QStringLiteral("branch"), QStringLiteral("-r"), QStringLiteral("--contains"), QStringLiteral("HEAD")},
               [this, repo](const GitResult &pushed) {
                   if (repo != m_repo)
                       return;
                   const bool isPushed = pushed.ok() && !pushed.outText().trimmed().isEmpty();
                   QMessageBox box(isPushed ? QMessageBox::Warning : QMessageBox::Question, tr("Undo last commit"),
                                   isPushed ? tr("The last commit has already been pushed. Undoing it rewrites history: you will "
                                                 "need to force push.\n\nUndo anyway? Its changes stay in your working copy.")
                                            : tr("Undo the last commit? Its changes stay in your working copy and its message "
                                                 "goes back into the commit box."),
                                   QMessageBox::Yes | QMessageBox::No, this);
                   box.setDefaultButton(isPushed ? QMessageBox::No : QMessageBox::Yes);
                   if (box.exec() != QMessageBox::Yes)
                       return;
                   m_git->run(repo, {QStringLiteral("log"), QStringLiteral("-1"), QStringLiteral("--format=%B")},
                              [this, repo](const GitResult &msg) {
                                  const QString message = msg.ok() ? msg.outText() : QString();
                                  m_git->run(repo, {QStringLiteral("rev-parse"), QStringLiteral("--verify"), QStringLiteral("-q"),
                                                    QStringLiteral("HEAD~1")},
                                             [this, repo, message](const GitResult &parent) {
                                                 // The first commit has no parent: drop the branch ref instead.
                                                 const QStringList args = parent.ok()
                                                     ? QStringList{QStringLiteral("reset"), QStringLiteral("--soft"), QStringLiteral("HEAD~1")}
                                                     : QStringList{QStringLiteral("update-ref"), QStringLiteral("-d"), QStringLiteral("HEAD")};
                                                 runOp(tr("Undoing last commit"), repo, args, [this, message] {
                                                     if (m_summary->text().trimmed().isEmpty()) {
                                                         const QStringList parts = splitMessage(message);
                                                         m_summary->setText(parts.value(0));
                                                         m_description->setPlainText(parts.value(1));
                                                     }
                                                     m_tabs->setCurrentIndex(0);
                                                 });
                                             });
                              });
               });
}

// ───────────────────────────── tags ─────────────────────────────

void MainWindow::createTag(const QString &sha)
{
    QDialog dlg(this);
    dlg.setWindowTitle(tr("Create tag"));
    dlg.setMinimumWidth(420);
    auto *v = new QVBoxLayout(&dlg);
    auto *form = new QFormLayout;
    auto *name = new QLineEdit;
    name->setPlaceholderText(QStringLiteral("v1.0.0"));
    auto *message = new QPlainTextEdit;
    message->setPlaceholderText(tr("Optional message (creates an annotated tag)"));
    message->setFixedHeight(80);
    auto *push = new QCheckBox(tr("Push the tag to %1").arg(remoteName()));
    push->setVisible(!m_remotes.isEmpty());
    form->addRow(tr("Tag name"), name);
    form->addRow(tr("Message"), message);
    v->addWidget(new QLabel(tr("On commit %1").arg(sha.left(10))));
    v->addLayout(form);
    v->addWidget(push);
    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
    buttons->button(QDialogButtonBox::Ok)->setText(tr("Create tag"));
    v->addWidget(buttons);
    connect(buttons, &QDialogButtonBox::accepted, &dlg, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);
    if (dlg.exec() != QDialog::Accepted)
        return;
    const QString tag = name->text().trimmed();
    if (tag.isEmpty() || optionLike(tag) || tag.contains(QLatin1Char(' '))) {
        showError(tr("Create tag"), tr("\"%1\" is not a valid tag name.").arg(tag));
        return;
    }
    QStringList args{QStringLiteral("tag")};
    const QString msg = message->toPlainText().trimmed();
    if (!msg.isEmpty())
        args << QStringLiteral("-a") << QStringLiteral("-m") << msg;
    args << QStringLiteral("--") << tag << sha;
    // Not push->isVisible(): the dialog is closed by now, so that is always false and the tag
    // was never pushed even with the box ticked.
    const bool doPush = !m_remotes.isEmpty() && push->isChecked();
    runOp(tr("Creating tag %1").arg(tag), m_repo, args, [this, tag, doPush] {
        if (doPush)
            pushTag(tag);
    });
}

void MainWindow::pushTag(const QString &tag)
{
    if (m_remotes.isEmpty())
        return;
    runOp(tr("Pushing tag %1").arg(tag), m_repo,
          {QStringLiteral("push"), QStringLiteral("--progress"), remoteName(), QStringLiteral("refs/tags/") + tag});
}

void MainWindow::deleteTag(const QString &tag)
{
    // Same layout as the Create tag dialog (a QMessageBox clipped the longer button labels).
    QDialog dlg(this);
    dlg.setWindowTitle(tr("Delete tag"));
    dlg.setMinimumWidth(380);
    auto *v = new QVBoxLayout(&dlg);
    auto *question = new QLabel(tr("Delete tag \"%1\"?").arg(tag));
    question->setTextFormat(Qt::PlainText);
    v->addWidget(question);
    auto *onRemote = new QCheckBox(tr("Also delete it on %1").arg(remoteName()));
    onRemote->setVisible(!m_remotes.isEmpty());
    v->addWidget(onRemote);
    v->addSpacing(4);
    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
    buttons->button(QDialogButtonBox::Ok)->setText(tr("Delete"));
    v->addWidget(buttons);
    connect(buttons, &QDialogButtonBox::accepted, &dlg, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);
    if (dlg.exec() != QDialog::Accepted)
        return;
    const bool remote = !m_remotes.isEmpty() && onRemote->isChecked();
    const QString repo = m_repo;
    runOp(tr("Deleting tag %1").arg(tag), repo, {QStringLiteral("tag"), QStringLiteral("-d"), QStringLiteral("--"), tag},
          [this, repo, tag, remote] {
              if (remote)
                  runOp(tr("Deleting tag %1 on %2").arg(tag, remoteName()), repo,
                        {QStringLiteral("push"), remoteName(), QStringLiteral("--delete"), QStringLiteral("refs/tags/") + tag});
          });
}

// ───────────────────────────── cherry-pick / rebase / force push ─────────────────────────────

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

void MainWindow::forcePush()
{
    if (m_repo.isEmpty() || m_branch.isEmpty() || m_remotes.isEmpty())
        return;
    QMessageBox box(QMessageBox::Warning, tr("Force push"),
                    tr("Force push %1 to %2?\n\nThis replaces the branch on the server with your version. "
                       "It is refused if someone else pushed in the meantime (--force-with-lease).")
                        .arg(m_branch, remoteName()),
                    QMessageBox::Yes | QMessageBox::No, this);
    box.setTextFormat(Qt::PlainText);
    box.setDefaultButton(QMessageBox::No);
    if (box.exec() != QMessageBox::Yes)
        return;
    QStringList args{QStringLiteral("push"), QStringLiteral("--progress"), QStringLiteral("--force-with-lease")};
    if (!m_hasUpstream)
        args << QStringLiteral("-u") << remoteName() << m_branch;
    runOp(tr("Force pushing %1").arg(m_branch), m_repo, args);
}

// ───────────────────────────── partial commits ─────────────────────────────

namespace {

bool isChangeLine(const QString &t)
{
    return (t.startsWith(QLatin1Char('+')) && !t.startsWith(QLatin1String("+++ ")))
           || (t.startsWith(QLatin1Char('-')) && !t.startsWith(QLatin1String("--- ")));
}

} // namespace

bool MainWindow::canPickLines(const FileChange &c) const
{
    return m_hasHead && m_operation == Operation::None && !m_excluded.contains(c.path) && !c.isUntracked() && !c.isNew()
           && !c.isDeleted() && !c.isRenamed() && !c.isConflicted();
}

void MainWindow::refreshCheckState(const QString &path)
{
    Q_UNUSED(path);
    syncCheckStates();
    updateSelectAll();
    updateCommitButton();
}

void MainWindow::onExcludedLinesChanged(const QSet<int> &lines)
{
    if (m_diffPath.isEmpty())
        return;
    const QStringList diffLines = m_diffRaw.split(QLatin1Char('\n'));
    int changeLines = 0;
    bool inHunk = false;
    for (const QString &l : diffLines) {
        if (l.startsWith(QLatin1String("@@")))
            inHunk = true;
        else if (l.startsWith(QLatin1String("diff ")))
            inHunk = false;
        else if (inHunk && isChangeLine(l))
            ++changeLines;
    }
    const QString path = m_diffPath;
    if (lines.isEmpty()) {
        m_partial.remove(path);
    } else if (lines.size() >= changeLines) {
        // Every line left out: that is simply an unchecked file.
        m_partial.remove(path);
        m_excluded.insert(path);
        m_diff->setExcludedLines({});
        m_diff->setLineSelectable(false);
    } else {
        m_partial[path] = {m_diffRaw, lines};
    }
    refreshCheckState(path);
}

void MainWindow::commitPartial(std::shared_ptr<QTemporaryFile> msgFile, bool amend, const QStringList &fullPaths,
                               const QStringList &partialPaths, std::function<void(bool)> finish)
{
    // The index is rebuilt from HEAD: whole files are added, picked lines are applied as patches,
    // then the index is committed.
    struct Step
    {
        QStringList args;
        QByteArray input;
        QString label;
    };
    auto steps = std::make_shared<QList<Step>>();
    steps->append({{QStringLiteral("reset"), QStringLiteral("-q")}, {}, tr("Preparing commit")});
    if (!fullPaths.isEmpty())
        steps->append({{QStringLiteral("add"), QStringLiteral("-A"), QStringLiteral("--pathspec-from-file=-"),
                        QStringLiteral("--pathspec-file-nul")},
                       nulJoin(fullPaths), tr("Staging files")});
    for (const QString &p : partialPaths) {
        QString error;
        const QByteArray patch = GitParse::partialPatch(m_partial.value(p).diff, m_partial.value(p).excluded, &error);
        if (!error.isEmpty()) {
            showError(tr("Commit"), p + QStringLiteral(": ") + error);
            finish(false);
            return;
        }
        if (!patch.isEmpty())
            steps->append({{QStringLiteral("apply"), QStringLiteral("--cached"), QStringLiteral("--whitespace=nowarn"),
                            QStringLiteral("-")},
                           patch, tr("Staging the picked lines of %1").arg(p)});
    }
    QStringList commitArgs{QStringLiteral("commit"), QStringLiteral("-F"), msgFile->fileName()};
    if (amend)
        commitArgs << QStringLiteral("--amend");
    steps->append({commitArgs, {}, tr("Commit failed")});

    const QString repo = m_repo;
    // Each git callback keeps the chain alive; nothing refers back to itself.
    auto runNext = std::make_shared<std::function<void()>>();
    std::weak_ptr<std::function<void()>> weakNext = runNext;
    *runNext = [this, repo, steps, weakNext, msgFile, finish] {
        if (steps->isEmpty()) {
            finish(true);
            return;
        }
        const Step step = steps->takeFirst();
        auto next = weakNext.lock();
        m_git->run(repo, step.args, [this, step, next, finish](const GitResult &r) {
            if (!r.ok()) {
                showError(step.label, r.errorText());
                finish(false);
                return;
            }
            (*next)();
        }, step.input);
    };
    (*runNext)();
}
