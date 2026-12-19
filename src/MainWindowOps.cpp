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
#include <QFileDialog>
#include <QFileInfo>
#include <QFormLayout>
#include <QInputDialog>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMessageBox>
#include <QPlainTextEdit>
#include <QPointer>
#include <QProcess>
#include <QPushButton>
#include <QRegularExpression>
#include <QSettings>
#include <QSplitter>
#include <QStandardPaths>
#include <QStatusBar>
#include <QTabWidget>
#include <QTemporaryFile>
#include <QVBoxLayout>

#include <algorithm>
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

// Lists the stashes with their changes; each can be applied, restored (applied and dropped) or dropped.
void MainWindow::showStashes()
{
    if (m_repo.isEmpty())
        return;
    const QString repo = m_repo;
    QDialog dlg(this);
    dlg.setObjectName(QStringLiteral("stashDialog"));
    dlg.setWindowTitle(tr("Stashes"));
    dlg.resize(900, 560);
    auto *v = new QVBoxLayout(&dlg);
    auto *split = new QSplitter;
    auto *list = new QListWidget;
    list->setObjectName(QStringLiteral("stashList"));
    auto *diff = new DiffView;
    split->addWidget(list);
    split->addWidget(diff);
    split->setStretchFactor(1, 1);
    split->setSizes({260, 640});
    v->addWidget(split, 1);
    auto *buttons = new QDialogButtonBox;
    QPushButton *apply = buttons->addButton(tr("Apply"), QDialogButtonBox::ActionRole);
    QPushButton *pop = buttons->addButton(tr("Restore"), QDialogButtonBox::ActionRole);
    QPushButton *drop = buttons->addButton(tr("Drop…"), QDialogButtonBox::ActionRole);
    buttons->addButton(QDialogButtonBox::Close);
    apply->setToolTip(tr("Apply the changes and keep the stash"));
    pop->setToolTip(tr("Apply the changes and remove the stash"));
    v->addWidget(buttons);
    connect(buttons, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);

    QPointer<QDialog> guard(&dlg);
    auto reload = [this, repo, list, diff, guard, apply, pop, drop] {
        m_git->run(repo, {QStringLiteral("stash"), QStringLiteral("list"), QStringLiteral("--format=%gd%x1f%s%x1f%cr")},
                   [list, diff, guard, apply, pop, drop](const GitResult &r) {
                       if (!guard)
                           return;
                       list->clear();
                       for (const QString &l : r.outText().split(QLatin1Char('\n'), Qt::SkipEmptyParts)) {
                           const QStringList f = l.split(QChar(0x1f));
                           if (f.size() < 3)
                               continue;
                           auto *it = new QListWidgetItem(f[1] + QStringLiteral("\n") + f[2]);
                           it->setData(Qt::UserRole, f[0]);
                           it->setToolTip(f[0]);
                           list->addItem(it);
                       }
                       const bool any = list->count() > 0;
                       for (QPushButton *b : {apply, pop, drop})
                           b->setEnabled(any);
                       if (any)
                           list->setCurrentRow(0);
                       else
                           diff->setMessage(QObject::tr("No stashes"));
                   });
    };
    connect(list, &QListWidget::currentItemChanged, &dlg, [this, repo, diff, guard](QListWidgetItem *it) {
        if (!it)
            return;
        m_git->run(repo, {QStringLiteral("stash"), QStringLiteral("show"), QStringLiteral("-p"), QStringLiteral("--include-untracked"),
                          QStringLiteral("--no-color"), QStringLiteral("--no-ext-diff"), it->data(Qt::UserRole).toString()},
                   [diff, guard](const GitResult &r) {
                       if (!guard)
                           return;
                       if (r.ok() && !r.out.isEmpty())
                           diff->setDiff(r.outText());
                       else
                           diff->setMessage(r.ok() ? tr("No changes") : r.errorText());
                   });
    });
    auto current = [list] { return list->currentItem() ? list->currentItem()->data(Qt::UserRole).toString() : QString(); };
    connect(apply, &QPushButton::clicked, &dlg, [this, repo, current, reload] {
        if (const QString ref = current(); !ref.isEmpty())
            runOp(tr("Applying %1").arg(ref), repo, {QStringLiteral("stash"), QStringLiteral("apply"), ref}, reload);
    });
    connect(pop, &QPushButton::clicked, &dlg, [this, repo, current, reload] {
        if (const QString ref = current(); !ref.isEmpty())
            runOp(tr("Restoring %1").arg(ref), repo, {QStringLiteral("stash"), QStringLiteral("pop"), ref}, reload);
    });
    connect(drop, &QPushButton::clicked, &dlg, [this, repo, current, reload, &dlg] {
        const QString ref = current();
        if (ref.isEmpty()
            || QMessageBox::warning(&dlg, tr("Drop stash"), tr("Drop %1? Its changes will be lost.").arg(ref),
                                    QMessageBox::Yes | QMessageBox::No, QMessageBox::No)
                   != QMessageBox::Yes)
            return;
        runOp(tr("Dropping %1").arg(ref), repo, {QStringLiteral("stash"), QStringLiteral("drop"), ref}, reload);
    });
    reload();
    dlg.exec();
}

namespace {
struct Editor
{
    QString name;
    QString path;
};

// Editors found on this machine, most popular first.
QList<Editor> detectEditors()
{
    QList<Editor> found;
    auto add = [&found](const QString &name, const QStringList &paths, const QStringList &commands) {
        for (const QString &p : paths)
            if (!p.isEmpty() && QFileInfo(p).isFile()) {
                found.append({name, QDir::toNativeSeparators(p)});
                return;
            }
        for (const QString &c : commands)
            if (const QString p = QStandardPaths::findExecutable(c); !p.isEmpty()) {
                found.append({name, QDir::toNativeSeparators(p)});
                return;
            }
    };
#ifdef Q_OS_WIN
    const QString local = qEnvironmentVariable("LOCALAPPDATA");
    const QString pf = qEnvironmentVariable("ProgramFiles");
    const QString pf86 = qEnvironmentVariable("ProgramFiles(x86)");
    add(QStringLiteral("Visual Studio Code"),
        {local + QStringLiteral("/Programs/Microsoft VS Code/Code.exe"), pf + QStringLiteral("/Microsoft VS Code/Code.exe")},
        {QStringLiteral("code")});
    add(QStringLiteral("Cursor"), {local + QStringLiteral("/Programs/cursor/Cursor.exe")}, {QStringLiteral("cursor")});
    add(QStringLiteral("Zed"), {local + QStringLiteral("/Programs/Zed/Zed.exe")}, {});
    add(QStringLiteral("Sublime Text"), {pf + QStringLiteral("/Sublime Text/sublime_text.exe"), pf + QStringLiteral("/Sublime Text 3/sublime_text.exe")},
        {QStringLiteral("subl")});
    add(QStringLiteral("Notepad++"), {pf + QStringLiteral("/Notepad++/notepad++.exe"), pf86 + QStringLiteral("/Notepad++/notepad++.exe")}, {});
#else
    add(QStringLiteral("Visual Studio Code"), {}, {QStringLiteral("code")});
    add(QStringLiteral("VSCodium"), {}, {QStringLiteral("codium")});
    add(QStringLiteral("Cursor"), {}, {QStringLiteral("cursor")});
    add(QStringLiteral("Zed"), {}, {QStringLiteral("zed"), QStringLiteral("zeditor")});
    add(QStringLiteral("Sublime Text"), {}, {QStringLiteral("subl")});
    add(QStringLiteral("Kate"), {}, {QStringLiteral("kate")});
    add(QStringLiteral("gedit"), {}, {QStringLiteral("gedit"), QStringLiteral("gnome-text-editor")});
#endif
    return found;
}
} // namespace

// Lets the user pick the external editor; returns false when cancelled.
bool MainWindow::chooseEditor()
{
    const QList<Editor> editors = detectEditors();
    const QString current = QSettings().value(QStringLiteral("externalEditor")).toString();
    QStringList items;
    int selected = 0;
    for (const Editor &e : editors) {
        if (QDir::toNativeSeparators(current) == e.path)
            selected = int(items.size());
        items << e.name;
    }
    const QString browse = tr("Other program…");
    if (!current.isEmpty() && !std::any_of(editors.begin(), editors.end(), [&](const Editor &e) { return e.path == QDir::toNativeSeparators(current); })) {
        selected = int(items.size());
        items << QFileInfo(current).fileName();
    }
    items << browse;
    bool ok = false;
    const QString pick = QInputDialog::getItem(this, tr("External editor"), tr("Open files and repositories with:"), items, selected, false, &ok);
    if (!ok)
        return false;
    QString path;
    for (const Editor &e : editors)
        if (e.name == pick)
            path = e.path;
    if (pick == browse) {
#ifdef Q_OS_WIN
        const QString filter = tr("Programs (*.exe *.cmd *.bat)");
#else
        const QString filter;
#endif
        path = QFileDialog::getOpenFileName(this, tr("Choose an editor"), QString(), filter);
        if (path.isEmpty())
            return false;
    } else if (path.isEmpty()) {
        path = current; // kept the custom program
    }
    QSettings().setValue(QStringLiteral("externalEditor"), path);
    return true;
}

void MainWindow::openInEditor(const QString &path)
{
    const QString target = path.isEmpty() ? m_repo : path;
    if (target.isEmpty())
        return;
    QString editor = QSettings().value(QStringLiteral("externalEditor")).toString();
    if (editor.isEmpty() || !QFileInfo(editor).isFile()) {
        if (!chooseEditor())
            return;
        editor = QSettings().value(QStringLiteral("externalEditor")).toString();
    }
    // VS Code-style launchers (bin/code.cmd) open a console; start the real program instead.
    const QFileInfo fi(editor);
    if (fi.suffix().compare(QLatin1String("cmd"), Qt::CaseInsensitive) == 0 && fi.dir().dirName() == QLatin1String("bin")) {
        QDir up = fi.dir();
        up.cdUp();
        const QStringList exes = up.entryList({QStringLiteral("*.exe")}, QDir::Files);
        for (const QString &exe : exes)
            if (exe.compare(fi.completeBaseName() + QStringLiteral(".exe"), Qt::CaseInsensitive) == 0
                || (fi.completeBaseName() == QLatin1String("code") && exe == QLatin1String("Code.exe"))) {
                editor = up.filePath(exe);
                break;
            }
    }
    bool started = false;
#ifdef Q_OS_WIN
    const QString suffix = QFileInfo(editor).suffix().toLower();
    if (suffix == QLatin1String("cmd") || suffix == QLatin1String("bat"))
        started = QProcess::startDetached(QStringLiteral("cmd.exe"), {QStringLiteral("/c"), QDir::toNativeSeparators(editor),
                                                                     QDir::toNativeSeparators(target)});
    else
#endif
        started = QProcess::startDetached(editor, {QDir::toNativeSeparators(target)});
    if (!started)
        showError(tr("External editor"), tr("Could not start %1.").arg(QDir::toNativeSeparators(editor)));
}

// ───────────────────────────── history editing ─────────────────────────────

void MainWindow::applyHistoryFilter()
{
    const QString text = m_historySearch->text().trimmed();
    const QStringList words = text.split(QLatin1Char(' '), Qt::SkipEmptyParts);
    for (int i = 0; i < m_historyList->count(); ++i) {
        QListWidgetItem *it = m_historyList->item(i);
        bool match = true;
        for (const QString &w : words) {
            if (!it->text().contains(w, Qt::CaseInsensitive) && !it->data(CommitDelegate::AuthorRole).toString().contains(w, Qt::CaseInsensitive)
                && !it->data(CommitDelegate::ShaRole).toString().startsWith(w, Qt::CaseInsensitive)
                && !it->toolTip().contains(w, Qt::CaseInsensitive)) {
                match = false;
                break;
            }
        }
        it->setHidden(!match);
    }
    // Reordering needs every commit in sight.
    m_historyList->setDragEnabled(words.isEmpty());
}

namespace {
QString shellQuote(const QString &s)
{
    QString q = s;
    q.replace(QLatin1Char('\''), QLatin1String("'\\''"));
    return QLatin1Char('\'') + q + QLatin1Char('\'');
}
} // namespace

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
    if (newOrder.size() != m_commits.size()) {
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
    rewriteHistory(tr("Reordering commits"), deepest, todo);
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
                   rewriteHistory(tr("Squashing %n commits", nullptr, int(idx.size())), oldest, todo);
               });
}

// Runs an interactive rebase with a ready-made todo list, starting below m_commits[oldestIndex].
void MainWindow::rewriteHistory(const QString &label, int oldestIndex, const QStringList &todo)
{
    auto restore = [this] {
        m_historyKey.clear();
        loadHistory();
    };
    if (oldestIndex < 0 || oldestIndex >= m_commits.size() || m_gitDir.isEmpty()) {
        restore();
        return;
    }
    if (m_operation != Operation::None) {
        showError(label, tr("Finish or abort the current merge, rebase or cherry-pick first."));
        restore();
        return;
    }
    const QString repo = m_repo;
    const QString oldest = m_commits[oldestIndex].sha;
    const bool pushed = m_hasUpstream && oldestIndex >= m_ahead;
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
                                         QStringLiteral("rebase"), QStringLiteral("-i"), QStringLiteral("--autostash"),
                                         base.isEmpty() ? QStringLiteral("--root") : base});
                              });
               });
}
