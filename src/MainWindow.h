#pragma once

#include "GitTypes.h"
#include "Theme.h"

#include <QElapsedTimer>
#include <QMainWindow>
#include <QSet>
#include <QStringList>
#include <functional>

class QAction;
class QCheckBox;
class QLabel;
class QLineEdit;
class QListWidget;
class QListWidgetItem;
class QPlainTextEdit;
class QProgressBar;
class QPushButton;
class QSplitter;
class QStackedWidget;
class QTabWidget;
class QToolButton;
class DiffView;
class GitRunner;
class HeaderButton;
class PopupList;
struct GitResult;

class MainWindow : public QMainWindow
{
    Q_OBJECT
public:
    explicit MainWindow(QWidget *parent = nullptr);

protected:
    void closeEvent(QCloseEvent *e) override;
    void changeEvent(QEvent *e) override;
    void showEvent(QShowEvent *e) override;

private:
    void applyTitleBarTheme();
    enum class SyncMode { None, AddRemote, Publish, Pull, Push, Fetch };

    // setup
    void setupActions();
    void setupMenus();
    void setupUi();
    QWidget *createWelcomePage();
    void loadSettings();
    void saveSettings();
    void updateEnabled();
    void setTheme(Theme::Mode mode);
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
    void applyStatus(const QByteArray &raw);
    void applyBranches(const QByteArray &raw);
    void loadHistory();
    void applyHistory(const QByteArray &raw);

    // changes
    int currentChangeIndex() const;
    void showChangeDiff(int index, bool keepScroll);
    void onChangeItemChanged(QListWidgetItem *item);
    void onSelectAllClicked();
    void updateSelectAll();
    void updateCommitButton();
    void commit();
    void changesContextMenu(const QPoint &pos);
    void discardChanges(const QList<int> &indexes);
    void ignorePath(const QString &path);
    QIcon statusIcon(const FileChange &c) const;

    // history
    void onCommitSelected();
    void onCommitFileSelected();
    void historyContextMenu(const QPoint &pos);

    // branches
    void showBranchPopup();
    void switchBranch(const QString &name);
    void newBranch(const QString &startPoint = {});
    void deleteBranch();
    void mergeBranch();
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
    void openTerminal();

    void runOp(const QString &label, const QString &workDir, const QStringList &args,
               std::function<void()> onSuccess = {});
    void showError(const QString &title, const QString &text);
    void editGitConfig(bool global);
    void publishToHosting();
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
    QSplitter *m_historySplitter = nullptr;
    QListWidget *m_historyList = nullptr;
    QListWidget *m_commitFiles = nullptr;

    DiffView *m_diff = nullptr;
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
    QAction *m_actNewBranch = nullptr;
    QAction *m_actDeleteBranch = nullptr;
    QAction *m_actMerge = nullptr;
    QAction *m_actCheckoutRemote = nullptr;
    QAction *m_actThemeSystem = nullptr;
    QAction *m_actThemeLight = nullptr;
    QAction *m_actThemeDark = nullptr;
    QAction *m_actSplitDiff = nullptr;
    QAction *m_actGlobalConfig = nullptr;
    QAction *m_actAccounts = nullptr;
    QAction *m_actPublishHosted = nullptr;
    QAction *m_actOpenRemote = nullptr;
    QAction *m_actCreatePR = nullptr;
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
    bool m_hasHead = true;
    bool m_hasUpstream = false;
    int m_ahead = 0;
    int m_behind = 0;
    QVector<CommitInfo> m_commits;
    QString m_historyKey;
    QString m_selectedCommit;
    SyncMode m_syncMode = SyncMode::None;
    int m_opsRunning = 0;
    int m_refreshGen = 0;
    quint64 m_diffToken = 0;
    bool m_committing = false;
    QElapsedTimer m_lastRefresh;
};
