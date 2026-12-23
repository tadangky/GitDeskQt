// The repository list, opening a repository and reading its state.

#include "mainwindow/MainWindow.h"

#include "dialogs/CloneDialog.h"
#include "diff/DiffView.h"
#include "git/GitRunner.h"
#include "mainwindow/MainWindowShared.h"
#include "ui/CommitHeader.h"
#include "ui/Widgets.h"

#include <QAction>
#include <QCheckBox>
#include <QDesktopServices>
#include <QDialog>
#include <QDir>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMessageBox>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QScrollArea>
#include <QSet>
#include <QSettings>
#include <QStandardPaths>
#include <QTabWidget>
#include <QTimer>
#include <QToolButton>
#include <QUrl>
#include <memory>

void MainWindow::updateRepoButton()
{
    m_repoButton->setTitle(m_repo.isEmpty() ? tr("Choose a repository") : QFileInfo(m_repo).fileName());
    if (!m_repo.isEmpty())
        m_repoButton->setToolTip(QDir::toNativeSeparators(m_repo));
}

// Several windows share the repository list: read it fresh before using it, write it right after a change.
void MainWindow::reloadRepoList()
{
    m_repos = QSettings().value(QStringLiteral("repositories")).toStringList();
}

void MainWindow::storeRepoList()
{
    QSettings().setValue(QStringLiteral("repositories"), m_repos);
}

void MainWindow::showRepoPopup()
{
    reloadRepoList();
    QList<PopupList::Item> items;
    for (const QString &r : std::as_const(m_repos))
        items.append({QFileInfo(r).fileName(), r, QDir::toNativeSeparators(r), r == m_repo});
    m_repoPopup->setItems(items);
    m_repoPopup->popup(m_repoButton);
}

void MainWindow::addExistingRepository()
{
    const QString dir = QFileDialog::getExistingDirectory(this, tr("Add local repository"),
                                                          m_repo.isEmpty() ? QDir::homePath() : QFileInfo(m_repo).path());
    if (!dir.isEmpty())
        addRepositoryPath(dir);
}

void MainWindow::addRepositoryPath(const QString &path)
{
    m_git->run(path, {QStringLiteral("rev-parse"), QStringLiteral("--show-toplevel")}, [this, path](const GitResult &r) {
        if (!r.ok()) {
            const auto answer = QMessageBox::question(
                this, tr("Not a git repository"),
                tr("%1\nis not a git repository.\n\nCreate a new repository here?").arg(QDir::toNativeSeparators(path)));
            if (answer == QMessageBox::Yes)
                runOp(tr("Initializing repository"), path, {QStringLiteral("init")}, [this, path] { addRepositoryPath(path); });
            return;
        }
        const QString top = QDir::cleanPath(r.outText().trimmed());
#ifdef Q_OS_WIN
        const Qt::CaseSensitivity cs = Qt::CaseInsensitive;
#else
        const Qt::CaseSensitivity cs = Qt::CaseSensitive;
#endif
        reloadRepoList();
        if (!m_repos.contains(top, cs)) {
            m_repos.append(top);
            m_repos.sort(Qt::CaseInsensitive);
            storeRepoList();
        }
        for (const QString &x : std::as_const(m_repos))
            if (x.compare(top, cs) == 0) {
                openRepository(x);
                break;
            }
        saveSettings();
    });
}

void MainWindow::cloneRepository()
{
    const QString defParent = QDir(QStandardPaths::writableLocation(QStandardPaths::DocumentsLocation)).filePath(QStringLiteral("Repos"));
    CloneDialog dlg(defParent, this);
    if (dlg.exec() != QDialog::Accepted)
        return;
    const QString dest = dlg.destination();
    runOp(tr("Cloning %1").arg(dlg.url()), QString(),
          {QStringLiteral("clone"), QStringLiteral("--progress"), QStringLiteral("--"), dlg.url(), dest},
          [this, dest] { addRepositoryPath(dest); });
}

void MainWindow::createRepository()
{
    const QString dir = QFileDialog::getExistingDirectory(this, tr("Choose (or create) a folder for the new repository"),
                                                          QDir::homePath());
    if (dir.isEmpty())
        return;
    runOp(tr("Initializing repository"), dir, {QStringLiteral("init")}, [this, dir] { addRepositoryPath(dir); });
}

void MainWindow::removeCurrentRepository()
{
    if (m_repo.isEmpty())
        return;
    if (QMessageBox::question(this, tr("Remove repository"),
                              tr("Remove \"%1\" from the list?\nFiles on disk are not touched.").arg(QFileInfo(m_repo).fileName()))
        != QMessageBox::Yes)
        return;
    reloadRepoList();
    m_repos.removeAll(m_repo);
    storeRepoList();
    openRepository(m_repos.value(0));
}

void MainWindow::openRepository(const QString &path)
{
    ++m_refreshGen; // drop results of the previous repository
    ++m_diffToken;  // ... and diffs still loading
    // The commit message belongs to the repository it was written for: keep it as a draft.
    if (!m_repo.isEmpty() && !m_amend->isChecked()) {
        const QString summary = m_summary->text(), description = m_description->toPlainText();
        if (summary.trimmed().isEmpty() && description.trimmed().isEmpty())
            m_drafts.remove(m_repo);
        else
            m_drafts.insert(m_repo, {summary, description});
    }
    {
        QSignalBlocker block(m_amend);
        m_amend->setChecked(false);
    }
    m_amendLoadedMsg.clear();
    const QPair<QString, QString> draft = m_drafts.value(path);
    m_summary->setText(draft.first);
    m_description->setPlainText(draft.second);
    m_diffPath.clear();
    m_diffRaw.clear();
    m_repo = path;
    m_gitDir.clear();
    m_excluded.clear();
    m_partial.clear();
    m_collapsedChanges.clear();
    loadChangelists();
    m_changes.clear();
    // Never equal to real "git status -z" output (empty for a clean repository), so the first status
    // of the new repository is always applied in full, counts and buttons included.
    m_lastStatusRaw = QByteArray(1, '\0');
    m_commits.clear();
    m_historyKey.clear();
    m_trackKey.clear();
    m_headSha.clear();
    m_logScope.clear();
    m_logFilter = LogFilter();
    m_pendingCommit.clear();
    updateLogBar();
    m_selectedCommit.clear();
    m_branch.clear();
    m_localBranches.clear();
    m_remotes.clear();
    m_hasUpstream = false;
    m_ahead = m_behind = 0;
    m_operation = Operation::None; // detected again for the new repository
    m_operationBranch.clear();
    m_opBanner->hide();
    m_changesList->clear();
    m_historyList->clear();
    m_commitFiles->clear();
    m_commitFileChanges.clear();
    m_commitFilesLabel->clear();
    m_commitHeaderScroll->hide();
    m_branchButton->setTitle(QStringLiteral("—"));
    m_tabs->setTabText(0, tr("Changes"));
    updateSelectAll(); // "N changed files" of the previous repository
    updateCommitButton();
    updateRepoButton();
    updateEnabled();
    updateSyncButton();

    if (m_repo.isEmpty()) {
        setWindowTitle(QStringLiteral("GitDesk Qt"));
        return;
    }
    setWindowTitle(QFileInfo(m_repo).fileName()); // the app name is shown by the icon; "GitDeskQt — GitDesk Qt" read as a repeat
    QSettings().setValue(QStringLiteral("lastRepository"), m_repo);
    m_diff->setMessage(QString());
    refresh();
    checkLfs();
}

// A repository that stores files with Git LFS needs the git-lfs extension, or those files are
// checked out as small pointer files. Tells the user once per repository and session.
void MainWindow::checkLfs()
{
    static QSet<QString> warned;
    QFile f(QDir(m_repo).filePath(QStringLiteral(".gitattributes")));
    if (warned.contains(m_repo) || !f.open(QIODevice::ReadOnly) || !f.readAll().contains("filter=lfs"))
        return;
    const QString repo = m_repo;
    m_git->run(repo, {QStringLiteral("lfs"), QStringLiteral("version")}, [this, repo](const GitResult &r) {
        if (r.ok() || repo != m_repo || warned.contains(repo))
            return;
        warned.insert(repo);
        QMessageBox box(QMessageBox::Warning, tr("Git LFS"),
                        tr("This repository stores some files with Git LFS, but Git LFS is not installed.\n\n"
                           "Without it those files appear as small pointer files. Install it from git-lfs.com, "
                           "then run \"git lfs install\" once."),
                        QMessageBox::Ok, this);
        box.setTextFormat(Qt::PlainText);
        QPushButton *site = box.addButton(tr("Open git-lfs.com"), QMessageBox::ActionRole);
        box.exec();
        if (box.clickedButton() == site)
            QDesktopServices::openUrl(QUrl(QStringLiteral("https://git-lfs.com")));
    });
}

void MainWindow::refreshSoon(int ms)
{
    if (!m_repo.isEmpty() && (!m_refreshTimer->isActive() || m_refreshTimer->remainingTime() > ms))
        m_refreshTimer->start(ms);
}

void MainWindow::refresh()
{
    if (m_repo.isEmpty())
        return;
    m_refreshTimer->stop();
    m_lastRefresh.restart();
    const int gen = ++m_refreshGen;
    const QString repo = m_repo;
    auto alive = [this, gen, repo] { return gen == m_refreshGen && repo == m_repo; };

    m_git->run(repo, {QStringLiteral("status"), QStringLiteral("--porcelain=v1"), QStringLiteral("-z"), QStringLiteral("-uall")},
               [this, alive](const GitResult &r) {
                   if (!alive())
                       return;
                   if (!r.ok()) {
                       m_diff->setMessage(tr("Unable to read repository status:\n\n%1").arg(r.errorText()));
                       return;
                   }
                   applyStatus(r.out);
               });

    // Where HEAD is and where every branch and tag points. Starting git is what costs time here (30-70 ms per
    // process on Windows), so the log and the ahead / behind count only run when one of these has changed.
    struct State
    {
        QString branch, head, gitDir;
        QByteArray refs;
        int left = 2;
    };
    auto state = std::make_shared<State>();
    auto apply = [this, repo, alive, state] {
        m_branch = state->branch;
        m_headSha = state->head;
        m_hasHead = !state->head.isEmpty();
        m_gitDir = state->gitDir;
        m_refsKey = QStringLiteral("%1\n%2\n").arg(m_branch, m_headSha).toUtf8() + state->refs;
        m_localBranches.clear();
        for (const QByteArray &line : state->refs.split('\n'))
            if (line.startsWith("refs/heads/"))
                m_localBranches << QString::fromUtf8(line.left(line.indexOf(' ')).mid(11));
        detectOperation();
        updateBranchButton();
        updateCommitButton();
        updateSyncButton();
        if (m_historyKey.isEmpty() || m_logKey != logKey())
            loadHistory();
        else
            m_commitHeader->updateTimes(); // same commits, but time has passed
        if (m_trackKey == m_refsKey)
            return;
        m_git->run(repo, {QStringLiteral("rev-list"), QStringLiteral("--left-right"), QStringLiteral("--count"), QStringLiteral("HEAD...@{upstream}")},
                   [this, alive, key = m_refsKey](const GitResult &r) {
                       if (!alive())
                           return;
                       m_trackKey = key;
                       m_hasUpstream = r.ok();
                       m_ahead = m_behind = 0;
                       if (r.ok()) {
                           const QStringList p = r.outText().simplified().split(QLatin1Char(' '));
                           m_ahead = p.value(0).toInt();
                           m_behind = p.value(1).toInt();
                       }
                       updateSyncButton();
                   });
    };
    m_git->run(repo, {QStringLiteral("rev-parse"), QStringLiteral("--absolute-git-dir"), QStringLiteral("HEAD"),
                      QStringLiteral("--symbolic-full-name"), QStringLiteral("HEAD")},
               [this, repo, alive, state, apply](const GitResult &r) {
                   if (!alive())
                       return;
                   const QStringList lines = r.outText().split(QLatin1Char('\n'));
                   state->gitDir = lines.value(0).trimmed();
                   if (r.ok()) {
                       state->head = lines.value(1).trimmed();
                       const QString ref = lines.value(2).trimmed(); // "HEAD" when no branch is checked out
                       if (ref.startsWith(QLatin1String("refs/heads/")))
                           state->branch = ref.mid(11);
                       if (--state->left == 0)
                           apply();
                       return;
                   }
                   // No commit yet: only the name of the branch to be.
                   m_git->run(repo, {QStringLiteral("symbolic-ref"), QStringLiteral("--short"), QStringLiteral("-q"), QStringLiteral("HEAD")},
                              [alive, state, apply](const GitResult &r2) {
                                  if (!alive())
                                      return;
                                  state->branch = r2.ok() ? r2.outText().trimmed() : QString();
                                  if (--state->left == 0)
                                      apply();
                              });
               });
    m_git->run(repo, {QStringLiteral("for-each-ref"), QStringLiteral("--format=%(refname) %(objectname) %(upstream)")},
               [alive, state, apply](const GitResult &r) {
                   if (!alive())
                       return;
                   state->refs = r.ok() ? r.out : QByteArray();
                   state->refs.replace("\r\n", "\n");
                   if (--state->left == 0)
                       apply();
               });

    m_git->run(repo, {QStringLiteral("remote")}, [this, alive](const GitResult &r) {
        if (!alive())
            return;
        m_remotes = r.outText().split(QLatin1Char('\n'), Qt::SkipEmptyParts);
        for (QString &x : m_remotes)
            x = x.trimmed();
        updateSyncButton();
    });
}

void MainWindow::applyStatus(const QByteArray &raw)
{
    int fileRows = 0;
    for (int i = 0; i < m_changesList->count(); ++i)
        fileRows += m_changesList->item(i)->data(kRoleIndex).toInt() >= 0 ? 1 : 0;
    if (raw == m_lastStatusRaw && fileRows == m_changes.size()) {
        showChangeDiff(currentChangeIndex(), true); // file content may have changed
        return;
    }
    m_lastStatusRaw = raw;

    QString selected;
    if (const int i = currentChangeIndex(); i >= 0)
        selected = m_changes[i].path;

    m_changes = GitParse::status(raw);

    QSet<QString> present;
    for (const FileChange &c : std::as_const(m_changes))
        present.insert(c.path);
    m_excluded.intersect(present);
    for (auto it = m_partial.begin(); it != m_partial.end();)
        it = present.contains(it.key()) ? std::next(it) : m_partial.erase(it);
    // Changelists: new changes join the active list; committed or reverted files leave theirs.
    bool listsChanged = false;
    for (auto it = m_fileList.begin(); it != m_fileList.end();) {
        if (!present.contains(it.key()) || !m_changelists.contains(it.value())) {
            it = m_fileList.erase(it);
            listsChanged = true;
        } else {
            ++it;
        }
    }
    for (const FileChange &c : std::as_const(m_changes))
        if (!m_fileList.contains(c.path) && m_changelists.size() > 1) {
            m_fileList.insert(c.path, m_activeList);
            listsChanged = true;
        }
    if (listsChanged)
        saveChangelists();
    populateChanges(selected);

    m_tabs->setTabText(0, m_changes.isEmpty() ? tr("Changes") : tr("Changes (%1)").arg(m_changes.size()));
    updateSelectAll();
    updateCommitButton();
    updateOperationBanner();
    if (m_tabs->currentIndex() == 0)
        showChangeDiff(currentChangeIndex(), true);
}

// Refresh asked for by the user: nothing is taken from the last one.
void MainWindow::refreshAll()
{
    m_historyKey.clear();
    m_trackKey.clear();
    m_lastStatusRaw.clear();
    refresh();
}

void MainWindow::updateBranchButton()
{
    if (!m_branch.isEmpty())
        m_branchButton->setTitle(m_branch);
    else
        m_branchButton->setTitle(m_headSha.isEmpty() ? tr("(detached HEAD)") : tr("Commit %1 (no branch)").arg(m_headSha.left(8)));
}
