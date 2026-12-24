#pragma once

#include "git/GitTypes.h"
#include "ui/Theme.h"

#include <QDate>
#include <QElapsedTimer>
#include <QHash>
#include <QMainWindow>
#include <QPointer>
#include <QSet>
#include <QStringList>
#include <functional>
#include <memory>

class QTemporaryFile;

class QAction;
class QCheckBox;
class QLabel;
class QLineEdit;
class QListWidget;
class QListWidgetItem;
class QPlainTextEdit;
class QProcess;
class QProgressBar;
class QPushButton;
class QSplitter;
class QStackedWidget;
class QTabWidget;
class QTimer;
class QToolButton;
class CommitHeader;
class QScrollArea;
class DiffView;
class GitRunner;
class HeaderButton;
class PopupList;
struct FileWindowActions;
struct GitResult;

class MainWindow : public QMainWindow
{
    Q_OBJECT
public:
    // initialRepo: open this repository; otherwise restoreLast reopens the last one (or shows the welcome page).
    explicit MainWindow(const QString &initialRepo = QString(), bool restoreLast = true, QWidget *parent = nullptr);
    ~MainWindow() override;

    // Opens another window, for `repo` (may be empty). If a window already shows that repository,
    // that window is raised instead.
    static MainWindow *openWindow(const QString &repo);
    QString repository() const { return m_repo; }

protected:
    void closeEvent(QCloseEvent *e) override;
    void reloadRepoList();
    void storeRepoList();
    void changeEvent(QEvent *e) override;
    void resizeEvent(QResizeEvent *e) override;
    void showEvent(QShowEvent *e) override;

private:
    friend class OperationsTest; // tests/tst_operations.cpp drives the window directly
    void applyTitleBarTheme();
    void restoreLostFrame();
    enum class SyncMode { None, AddRemote, Publish, Pull, Push, Fetch };
    enum class Operation { None, Merge, Rebase, CherryPick, Revert };
    enum class ConflictResolution { Ours, Theirs, MarkResolved };

    // setup
    void setupActions();
    void setupMenus();
    void setupUi();
    QWidget *createWelcomePage();
    void loadSettings(bool openLast);
    void saveSettings();
    void updateEnabled();
    void setTheme(Theme::Mode mode);
    void setDateFormat(const QString &format);
    void updateDateFormatMenu();
    void chooseDateFormat();
    void showAbout();
    void updateThemedIcons();

    // repositories
    void addExistingRepository();
    void addRepositoryPath(const QString &path);
    void cloneRepository();
    void createRepository();
    void removeCurrentRepository();
    void updateRepoButton();
    void showRepoPopup();
    void openRepository(const QString &path);

    // refresh
    void refresh();
    void refreshAll();
    void refreshSoon(int ms);
    void applyStatus(const QByteArray &raw);
    void loadHistory();
    void applyHistory(const QByteArray &raw);

    // changes
    int currentChangeIndex() const;
    void showChangeDiff(int index, bool keepScroll);
    void showImageDiff(const QString &beforeSpec, const QString &afterSpec, const QString &afterFile,
                       const QString &path, quint64 token);
    void onChangeItemChanged(QListWidgetItem *item);
    void onSelectAllClicked();
    void updateSelectAll();
    void updateCommitButton();
    void commit();
    void changesContextMenu(const QPoint &pos);
    void discardChanges(const QList<int> &indexes);
    void discardLines(const QSet<int> &lines);
    void reshowDiff();
    void ignorePath(const QString &path);
    QIcon statusIcon(const FileChange &c) const;

    // history
    void onCommitSelected();
    void onCommitFileSelected();
    void historyContextMenu(const QPoint &pos);

    // the log: what it shows, and actions on its commits and files (MainWindowLog.cpp)
    struct LogFilter
    {
        QString author;
        QDate since, until;
        QString path;
        QString code; // text that the commit adds or removes
        bool active() const { return !author.isEmpty() || since.isValid() || until.isValid() || !path.isEmpty() || !code.isEmpty(); }
    };
    bool plainLog() const; // the current branch without filters: m_commits is HEAD and its ancestors
    void setLogScope(const QString &scope);
    void setLogFilter(const LogFilter &filter);
    void reloadLog();
    void updateLogBar();
    void showScopePopup();
    void editLogFilter();
    QStringList logArgs() const;
    QByteArray logKey() const { return m_refsKey + logArgs().join(QChar(0)).toUtf8(); }
    void onHistorySelectionChanged();
    void applyGraph();
    void showCommit(const QString &sha);
    bool selectPendingCommit();
    FileWindowActions fileActions();
    void showFileHistory(const QString &path, const QString &rev = {});
    void annotateFile(const QString &path, const QString &rev = {});
    void restoreFile(const QString &path, const QString &rev);
    void commitFilesContextMenu(const QPoint &pos);
    void resetToCommit(const QString &sha, const QString &subject);
    void withCommitRange(const QString &title, const QStringList &shas, std::function<void(const QStringList &range)> go);
    void rewordCommit(const QString &sha);
    void dropCommits(const QStringList &shas);
    void cherryPickCommits(const QStringList &shas);
    void reviewPush(std::function<void()> go);
    void openMergeEditor(const QString &path);

    // patch files; without `file` the user is asked where to save
    void writePatch(const QByteArray &patch, const QString &suggestedName, QString file);
    void saveChangesPatch(const QStringList &paths, const QString &file = {});
    void saveCommitsPatch(const QStringList &shas, const QString &file = {});
    void choosePatch();
    void applyPatch(const QString &file);

    // branches
    void showBranchPopup();
    void switchBranch(const QString &name);
    void switchWithChanges(const QString &target, const QStringList &switchArgs);
    void checkoutCommit(const QString &sha, const QString &subject);
    void leaveDetachedHead(const QString &target, std::function<void()> go);
    void updateBranchButton();
    void offerLeftChanges(const QString &repo, const QString &branch);
    void showStashes();
    void applyHistoryFilter();
    void checkLfs();
    static QString describeSpecialDiff(const QString &raw);
    void onHistoryRowsMoved();
    void newBranch(const QString &startPoint = {});
    void deleteBranch(const QString &preselect = QString());
    void branchContextMenu(const QString &ref, const QPoint &globalPos);
    void switchToRef(const QString &ref); // refs/heads/… or refs/remotes/…
    void checkoutRemoteRef(const QString &ref); // "origin/topic"
    QString remoteOf(const QString &ref) const; // "origin" for "origin/topic"
    void renameBranch();
    void mergeBranch(bool squash = false);
    void checkoutRemoteBranch();

    // remote / misc
    void updateSyncButton();
    void syncPrimary();
    void fetch();
    void pull();
    void push();
    void addRemote();
    void stash();
    void stashPop();
    void openInFileManager(const QString &path = {});
    void openFile(const QString &path);
    void openInEditor(const QString &path = {});
    bool chooseEditor();
    void squashCommits(const QStringList &shas);
    void reorderCommits(const QStringList &newOrder);
    void rewriteHistory(const QString &label, const QString &oldest, const QStringList &todo);

    // advanced operations (MainWindowOps.cpp)
    void detectOperation();
    int conflictCount() const;
    void updateOperationBanner();
    QString operationGitName() const;
    void continueOperation();
    void abortOperation();
    void skipOperation();
    QString sideLabel(bool ours) const;
    void resolveConflict(const QString &path, ConflictResolution how);
    void onAmendToggled(bool on);
    void undoLastCommit();
    void createTag(const QString &sha);
    void pushTag(const QString &tag);
    void deleteTag(const QString &tag);
    void chooseRef(const QString &title, const QString &label, std::function<void(QString)> onChosen);
    void cherryPickFromBranch();
    void rebaseOnto();
    void forcePush();

    // partial commits (line picking in the diff)
    bool canPickLines(const FileChange &c) const;
    void onExcludedLinesChanged(const QSet<int> &lines);
    void refreshCheckState(const QString &path);
    void syncCheckStates();
    void populateChanges(const QString &selected);
    void populateCommitFiles();
    void setGroupByFolder(bool on);
    void loadChangelists();
    void saveChangelists();
    QString listOf(const QString &path) const;
    void moveToChangelist(const QStringList &paths, const QString &list);
    void newChangelist(const QStringList &paths);
    void changelistMenu(const QString &list, const QPoint &globalPos);
    void commitPartial(std::shared_ptr<QTemporaryFile> msgFile, bool amend, const QStringList &fullPaths,
                       const QStringList &partialPaths, std::function<void(bool)> finish);
    void openTerminal();

    void runOp(const QString &label, const QString &workDir, const QStringList &args,
               std::function<void()> onSuccess = {});
    // `retry` runs again what failed, once a missing name and email have been filled in.
    void showError(const QString &title, const QString &text, std::function<void()> retry = {});
    // git has no name and email for commits: offers the ones known from elsewhere.
    void askForIdentity(const QString &title, std::function<void()> retry);
    void findIdentity(std::function<void(QString name, QString email, QString source)> cb);
    bool editGitConfig(bool global);
    void publishToHosting();
    // Runs `then` once accounts are known: with none connected, sign-ins saved by git are looked up first.
    void withAccounts(std::function<void()> then);
    void publishWithAccount();
    void openRemoteInBrowser(bool pullRequest);
    QString remoteName() const;
    QString absPath(const QString &relPath) const;

    GitRunner *m_git = nullptr;

    // top bar
    HeaderButton *m_repoButton = nullptr;
    HeaderButton *m_branchButton = nullptr;
    HeaderButton *m_syncButton = nullptr;
    QToolButton *m_refreshButton = nullptr;
    PopupList *m_repoPopup = nullptr;
    PopupList *m_branchPopup = nullptr;

    QStackedWidget *m_stack = nullptr;

    // left panel
    QSplitter *m_mainSplitter = nullptr;
    QTabWidget *m_tabs = nullptr;
    QCheckBox *m_selectAll = nullptr;
    QListWidget *m_changesList = nullptr;
    QLineEdit *m_summary = nullptr;
    QPlainTextEdit *m_description = nullptr;
    QPushButton *m_commitButton = nullptr;
    QCheckBox *m_amend = nullptr;
    QString m_amendLoadedMsg;
    QHash<QString, QPair<QString, QString>> m_drafts; // repo -> unfinished commit summary/description
    QWidget *m_opBanner = nullptr;
    QLabel *m_opLabel = nullptr;
    QPushButton *m_opContinue = nullptr;
    QPushButton *m_opSkip = nullptr;
    QPushButton *m_opAbort = nullptr;
    QSplitter *m_historySplitter = nullptr;
    QListWidget *m_historyList = nullptr;
    QLineEdit *m_historySearch = nullptr;
    QListWidget *m_commitFiles = nullptr;
    QToolButton *m_scopeButton = nullptr;
    QToolButton *m_filterButton = nullptr;
    QToolButton *m_filterClear = nullptr;
    PopupList *m_scopePopup = nullptr;

    DiffView *m_diff = nullptr;
    CommitHeader *m_commitHeader = nullptr;
    QScrollArea *m_commitHeaderScroll = nullptr;
    QSplitter *m_commitSplitter = nullptr;
    QLabel *m_statusLabel = nullptr;
    QProgressBar *m_busy = nullptr;

    // welcome page buttons (icons follow the theme)
    QPushButton *m_welcomeAdd = nullptr;
    QPushButton *m_welcomeClone = nullptr;
    QPushButton *m_welcomeNew = nullptr;

    // actions
    QAction *m_actAddRepo = nullptr;
    QAction *m_actClone = nullptr;
    QAction *m_actNewRepo = nullptr;
    QAction *m_actRemoveRepo = nullptr;
    QAction *m_actRefresh = nullptr;
    QAction *m_actFetch = nullptr;
    QAction *m_actPull = nullptr;
    QAction *m_actPush = nullptr;
    QAction *m_actAddRemote = nullptr;
    QAction *m_actStash = nullptr;
    QAction *m_actStashPop = nullptr;
    QAction *m_actFileManager = nullptr;
    QAction *m_actTerminal = nullptr;
    QAction *m_actEditor = nullptr;
    QAction *m_actSquashMerge = nullptr;
    QAction *m_actSubmodules = nullptr;
    QAction *m_actApplyPatch = nullptr;
    QAction *m_actStashes = nullptr;
    QAction *m_actRenameBranch = nullptr;
    QAction *m_actNewBranch = nullptr;
    QAction *m_actDeleteBranch = nullptr;
    QAction *m_actMerge = nullptr;
    QAction *m_actCheckoutRemote = nullptr;
    QAction *m_actThemeSystem = nullptr;
    QAction *m_actThemeLight = nullptr;
    QAction *m_actThemeDark = nullptr;
    QAction *m_actSplitDiff = nullptr;
    QList<QAction *> m_dateFormatActions; // data = format; the last one is "Custom…"
    QAction *m_actWrapDiff = nullptr;
    QAction *m_actGroupFolders = nullptr;
    QAction *m_actGraph = nullptr;
    QAction *m_actReviewPush = nullptr;
    QToolButton *m_groupButton = nullptr;
    QToolButton *m_commitGroupButton = nullptr;
    QLabel *m_commitFilesLabel = nullptr;
    bool m_groupByFolder = true;
    QSet<QString> m_collapsedChanges; // folder rows collapsed in the changes list
    QSet<QString> m_collapsedCommit;  // ... and in the commit's file list
    QVector<FileChange> m_commitFileChanges;
    // Changelists (local only, per repository): named groups of changed files, like an IDE's.
    QStringList m_changelists;          // the first one is the default list
    QString m_activeList;               // new changes go here
    QHash<QString, QString> m_fileList; // path -> changelist
    QAction *m_actGlobalConfig = nullptr;
    QAction *m_actAccounts = nullptr;
    QAction *m_actPublishHosted = nullptr;
    QAction *m_actOpenRemote = nullptr;
    QAction *m_actCreatePR = nullptr;
    QAction *m_actUndoCommit = nullptr;
    QAction *m_actCherryPick = nullptr;
    QAction *m_actRebase = nullptr;
    QAction *m_actForcePush = nullptr;
    QAction *m_actPushTags = nullptr;
    QAction *m_actRepoConfig = nullptr;
    QAction *m_actOpenSettingsDir = nullptr;

    // state
    QStringList m_repos;
    QString m_repo;
    QString m_gitDir;
    QVector<FileChange> m_changes;
    QByteArray m_lastStatusRaw;
    QSet<QString> m_excluded; // paths unchecked by the user
    QString m_branch;         // empty when detached
    QStringList m_localBranches;
    QStringList m_remotes;
    bool m_findingAccounts = false;
    bool m_findingIdentity = false;
    QTimer *m_frameCheck = nullptr;
    bool m_hasHead = true;
    QString m_headSha;
    bool m_hasUpstream = false;
    int m_ahead = 0;
    int m_behind = 0;
    QVector<CommitInfo> m_commits;
    QString m_historyKey;
    quint64 m_historyToken = 0;
    QPointer<QProcess> m_logProcess; // the log being read, and what for
    QByteArray m_logRunning;
    QByteArray m_refsKey;      // HEAD, branches and tags as of the last refresh
    QByteArray m_trackKey;     // m_refsKey that m_ahead / m_behind belong to
    QByteArray m_logKey;       // logKey() of the listed commits
    QTimer *m_selectTimer = nullptr;
    QTimer *m_refreshTimer = nullptr;
    QElapsedTimer m_lastSelect;
    QString m_logScope;        // empty = current branch, "*" = all branches, else a full ref name
    LogFilter m_logFilter;
    QString m_pendingCommit;   // to be selected once the list is loaded
    QString m_selectedCommit;
    SyncMode m_syncMode = SyncMode::None;
    Operation m_operation = Operation::None;
    QString m_operationBranch;
    struct PartialSelection
    {
        QString diff;          // the diff the line indexes refer to
        QSet<int> excluded;    // diff lines left out of the commit
    };
    QHash<QString, PartialSelection> m_partial;
    QString m_diffPath;        // file whose working-copy diff is shown (Changes tab)
    QString m_diffRaw;
    int m_opsRunning = 0;
    int m_refreshGen = 0;
    quint64 m_diffToken = 0;
    bool m_committing = false;
    QElapsedTimer m_lastRefresh;
};
