// Committing: whole files, picked lines, amend and undo.

#include "mainwindow/MainWindow.h"

#include "diff/DiffView.h"
#include "git/GitRunner.h"
#include "mainwindow/MainWindowShared.h"

#include <QCheckBox>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QSet>
#include <QTabWidget>
#include <QTemporaryFile>
#include <QToolButton>
#include <memory>

namespace {

bool isChangeLine(const QString &t)
{
    return (t.startsWith(QLatin1Char('+')) && !t.startsWith(QLatin1String("+++ ")))
           || (t.startsWith(QLatin1Char('-')) && !t.startsWith(QLatin1String("--- ")));
}

} // namespace

void MainWindow::updateCommitButton()
{
    const int checked = static_cast<int>(m_changes.size() - m_excluded.size());
    const QString target = m_branch.isEmpty() ? tr("detached HEAD") : m_branch;
    const bool amend = m_amend && m_amend->isChecked();
    if (m_amend)
        m_amend->setEnabled(m_hasHead && m_operation == Operation::None && !m_committing);
    if (m_operation == Operation::Rebase || m_operation == Operation::CherryPick || m_operation == Operation::Revert) {
        m_commitButton->setText(tr("Finish the %1 above first").arg(operationGitName()));
        m_commitButton->setEnabled(false);
        return;
    }
    if (m_operation == Operation::Merge) {
        m_commitButton->setText(tr("Commit merge"));
        m_commitButton->setEnabled(!m_committing && conflictCount() == 0);
        return;
    }
    if (amend)
        m_commitButton->setText(checked > 0 ? tr("Amend last commit (+%n file(s))", nullptr, checked) : tr("Amend last commit"));
    else
        m_commitButton->setText(checked > 0 ? tr("Commit %n file(s) to %1", nullptr, checked).arg(target)
                                            : tr("Commit to %1").arg(target));
    m_commitButton->setEnabled(!m_repo.isEmpty() && !m_committing && (checked > 0 || amend)
                               && !m_summary->text().trimmed().isEmpty());
}

void MainWindow::commit()
{
    if (!m_commitButton->isEnabled())
        return;
    if (m_operation == Operation::Merge) {
        continueOperation();
        return;
    }
    const bool amend = m_amend->isChecked();
    QStringList addPaths;
    QStringList commitPaths;
    for (const FileChange &c : std::as_const(m_changes)) {
        if (m_excluded.contains(c.path))
            continue;
        addPaths << c.path;
        commitPaths << c.path;
        if (!c.origPath.isEmpty() && c.x == 'R')
            commitPaths << c.origPath;
    }
    if (addPaths.isEmpty() && !amend)
        return;

    QString msg = m_summary->text().trimmed();
    const QString desc = m_description->toPlainText().trimmed();
    if (!desc.isEmpty())
        msg += QStringLiteral("\n\n") + desc;

    auto msgFile = std::make_shared<QTemporaryFile>();
    if (!msgFile->open()) {
        showError(tr("Commit failed"), tr("Cannot create a temporary file for the commit message."));
        return;
    }
    msgFile->write(msg.toUtf8());
    msgFile->close(); // the file stays on disk until msgFile is destroyed

    m_committing = true;
    updateCommitButton();
    const QString repo = m_repo;

    auto finish = [this](bool ok) {
        m_committing = false;
        if (ok) {
            {
                QSignalBlocker block(m_amend);
                m_amend->setChecked(false);
                m_amendLoadedMsg.clear();
            }
            m_summary->clear();
            m_description->clear();
            m_excluded.clear();
            m_partial.clear();
            m_statusLabel->setText(tr("Committed."));
        }
        updateCommitButton();
        refresh();
    };

    QStringList partialPaths, fullPaths;
    for (const FileChange &c : std::as_const(m_changes)) {
        if (m_excluded.contains(c.path))
            continue;
        if (m_partial.contains(c.path) && canPickLines(c)) {
            partialPaths << c.path;
        } else {
            fullPaths << c.path;
            if (!c.origPath.isEmpty() && c.x == 'R')
                fullPaths << c.origPath; // stage the old path's removal too
        }
    }
    if (!partialPaths.isEmpty()) {
        commitPartial(msgFile, amend, fullPaths, partialPaths, finish);
        return;
    }

    QStringList commitBase{QStringLiteral("commit"), QStringLiteral("-F"), msgFile->fileName()};
    if (amend)
        commitBase << QStringLiteral("--amend");
    if (addPaths.isEmpty()) {
        // Amend with no checked files: only the message changes (--only with no paths).
        m_git->run(repo, commitBase + QStringList{QStringLiteral("--only")}, [this, finish, msgFile](const GitResult &r) {
            if (!r.ok())
                showError(tr("Commit failed"), r.errorText());
            finish(r.ok());
        });
        return;
    }
    auto commitAll = [this, repo, commitBase, msgFile, finish] {
        // Fallback used during a merge, where partial commits are not allowed.
        m_git->run(repo, commitBase, [this, finish, msgFile](const GitResult &r) {
            if (!r.ok())
                showError(tr("Commit failed"), r.errorText());
            finish(r.ok());
        });
    };

    m_git->run(repo, {QStringLiteral("add"), QStringLiteral("-A"), QStringLiteral("--pathspec-from-file=-"), QStringLiteral("--pathspec-file-nul")},
               [this, repo, commitBase, commitPaths, msgFile, finish, commitAll](const GitResult &r) {
                   if (!r.ok()) {
                       showError(tr("Staging failed"), r.errorText());
                       finish(false);
                       return;
                   }
                   QStringList args = commitBase;
                   args << QStringLiteral("--pathspec-from-file=-") << QStringLiteral("--pathspec-file-nul");
                   m_git->run(repo, args, [this, finish, commitAll, msgFile](const GitResult &r2) {
                       if (!r2.ok() && r2.errorText().contains(QLatin1String("partial commit during a merge"))) {
                           commitAll();
                           return;
                       }
                       if (!r2.ok())
                           showError(tr("Commit failed"), r2.errorText());
                       finish(r2.ok());
                   }, nulJoin(commitPaths));
               },
               nulJoin(addPaths));
}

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
