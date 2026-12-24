// Committing: whole files, picked lines, amend and undo.

#include "mainwindow/MainWindow.h"

#include "diff/DiffView.h"
#include "git/GitRunner.h"
#include "hosting/Hosting.h"
#include "mainwindow/MainWindowShared.h"

#include <QApplication>
#include <QCheckBox>
#include <QLabel>
#include <QLineEdit>
#include <QFileInfo>
#include <QMessageBox>
#include <QPlainTextEdit>
#include <QPointer>
#include <QPushButton>
#include <QSet>
#include <QSettings>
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
                showError(tr("Commit failed"), r.errorText(), [this] { commit(); });
            finish(r.ok());
        });
        return;
    }
    auto commitAll = [this, repo, commitBase, msgFile, finish] {
        // Fallback used during a merge, where partial commits are not allowed.
        m_git->run(repo, commitBase, [this, finish, msgFile](const GitResult &r) {
            if (!r.ok())
                showError(tr("Commit failed"), r.errorText(), [this] { commit(); });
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
                           showError(tr("Commit failed"), r2.errorText(), [this] { commit(); });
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
                showError(step.label, r.errorText(), [this] { commit(); });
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

// ───────────────────────────── name and email for commits ─────────────────────────────

namespace {

struct RepoIdentity
{
    QString name, email;
    QMap<QString, QString> hosts; // by remote name
};

void readRepoIdentity(GitRunner *git, const QString &repo, std::function<void(RepoIdentity)> cb)
{
    git->run(repo, {QStringLiteral("config"), QStringLiteral("--null"), QStringLiteral("--get-regexp"),
                    QStringLiteral("^(user\\.(name|email)|remote\\..*\\.url)$")},
             [cb](const GitResult &r) {
                 RepoIdentity id;
                 for (const QByteArray &entry : r.out.split('\0')) { // key\nvalue
                     const QString text = QString::fromUtf8(entry);
                     const QString key = text.section(QLatin1Char('\n'), 0, 0), value = text.section(QLatin1Char('\n'), 1);
                     if (key == QLatin1String("user.name"))
                         id.name = value;
                     else if (key == QLatin1String("user.email"))
                         id.email = value;
                     else if (key.startsWith(QLatin1String("remote.")))
                         id.hosts.insert(key.mid(7, key.size() - 11), RemoteUrl::parse(value).host);
                 }
                 cb(id);
             });
}

// Looks through `repos` for one with a remote on `host` and its own name and email.
void findInRepos(GitRunner *git, QStringList repos, const QString &host, std::function<void(RepoIdentity, QString)> cb)
{
    if (repos.isEmpty()) {
        cb({}, {});
        return;
    }
    const QString repo = repos.takeFirst();
    if (!QFileInfo::exists(repo)) {
        findInRepos(git, repos, host, cb);
        return;
    }
    readRepoIdentity(git, repo, [=](const RepoIdentity &id) {
        if (!id.name.isEmpty() && !id.email.isEmpty() && id.hosts.values().contains(host))
            cb(id, repo);
        else
            findInRepos(git, repos, host, cb);
    });
}

} // namespace

void MainWindow::findIdentity(std::function<void(QString, QString, QString)> cb)
{
    const QString repo = m_repo, remote = remoteName();
    readRepoIdentity(m_git, repo, [this, repo, remote, cb](const RepoIdentity &own) {
        const QString host = own.hosts.value(remote);
        if (host.isEmpty()) { // nothing tells which of the user's identities belongs here
            cb({}, {}, {});
            return;
        }
        QStringList others = m_repos;
        others.removeAll(repo);
        findInRepos(m_git, others, host, [this, host, cb](const RepoIdentity &id, const QString &from) {
            if (!from.isEmpty()) {
                cb(id.name, id.email, tr("As in your repository %1.").arg(QFileInfo(from).fileName()));
                return;
            }
            QPointer<MainWindow> self(this);
            AccountStore::instance().discover([self, host, cb](const QString &) {
                if (!self)
                    return;
                const Account *found = AccountStore::instance().forHost(host);
                if (!found) {
                    cb({}, {}, {});
                    return;
                }
                const Account account = *found;
                HostingApi::instance().commitIdentity(account, [self, account, cb](const QString &name, const QString &email) {
                    if (self)
                        cb(name, email, tr("From your account %1.").arg(account.displayName()));
                });
            });
        });
    });
}

void MainWindow::askForIdentity(const QString &title, std::function<void()> retry)
{
    if (m_findingIdentity)
        return;
    m_findingIdentity = true;
    m_statusLabel->setText(tr("Looking for your name and email…"));
    const QString repo = m_repo;
    findIdentity([this, repo, title, retry](const QString &name, const QString &email, const QString &source) {
        m_findingIdentity = false;
        m_statusLabel->clear();
        if (repo != m_repo)
            return; // another repository was opened meanwhile
        const bool known = !name.isEmpty() && !email.isEmpty();
        QMessageBox box(QMessageBox::Question, tr("Name and email for commits"), QString(), QMessageBox::NoButton, this);
        box.setTextFormat(Qt::PlainText);
        if (known) {
            box.setText(tr("Git needs a name and email to put in the commits of this repository.\n\nUse these?\n\n%1\n%2\n\n%3")
                            .arg(name, email, source));
            box.addButton(QMessageBox::Yes)->setText(tr("Use these"));
            box.addButton(QMessageBox::No)->setText(tr("Enter others…"));
            box.setDefaultButton(QMessageBox::Yes);
        } else {
            box.setText(tr("Git needs a name and email to put in your commits. They are not part of the sign-in to the "
                           "server.\n\nSet them now?"));
            box.addButton(QMessageBox::No)->setText(tr("Set them…"));
            box.setDefaultButton(QMessageBox::No);
        }
        box.addButton(QMessageBox::Cancel);
        box.setEscapeButton(QMessageBox::Cancel);
        const int answer = box.exec();
        if (answer == QMessageBox::No) {
            // With an identity known for this server, others are meant for this repository; otherwise for all.
            if (editGitConfig(!known) && retry && repo == m_repo)
                retry();
            return;
        }
        if (answer != QMessageBox::Yes)
            return;
        auto set = [this, repo, title](const QString &key, const QString &value, std::function<void()> next) {
            m_git->run(repo, {QStringLiteral("config"), QStringLiteral("--local"), QStringLiteral("--"), key, value},
                       [this, title, next](const GitResult &r) {
                           if (r.ok())
                               next();
                           else
                               showError(title, r.errorText());
                       });
        };
        set(QStringLiteral("user.name"), name, [this, set, email, repo, retry] {
            set(QStringLiteral("user.email"), email, [this, repo, retry] {
                m_statusLabel->setText(tr("Name and email saved for this repository."));
                if (retry && repo == m_repo)
                    retry();
            });
        });
    });
}
