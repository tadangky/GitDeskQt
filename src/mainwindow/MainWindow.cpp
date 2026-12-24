// The main window itself: actions, menus, layout, theme and settings.

#include "mainwindow/MainWindow.h"

#include "dialogs/GitConfigDialog.h"
#include "diff/DiffView.h"
#include "git/GitRunner.h"
#include "hosting/HostingDialogs.h"
#include "mainwindow/MainWindowShared.h"
#include "ui/CommitHeader.h"
#include "ui/Icons.h"
#include "ui/Widgets.h"

#include <QAction>
#include <QActionGroup>
#include <QApplication>
#include <QCheckBox>
#include <QCloseEvent>
#include <QDateTime>
#include <QDesktopServices>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDir>
#include <QFileInfo>
#include <QGuiApplication>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMenu>
#include <QMenuBar>
#include <QMessageBox>
#include <QPlainTextEdit>
#include <QPointer>
#include <QProgressBar>
#include <QProcess>
#include <QPushButton>
#include <QScrollArea>
#include <QSettings>
#include <QShortcut>
#include <QSplitter>
#include <QStackedWidget>
#include <QStatusBar>
#include <QStyleHints>
#include <QTabWidget>
#include <QTimer>
#include <QToolButton>
#include <QUrl>
#include <QVBoxLayout>

#ifdef Q_OS_WIN
#  ifndef NOMINMAX
#    define NOMINMAX
#  endif
#  include <windows.h>
#endif

namespace {
QList<QPointer<MainWindow>> &allWindows()
{
    static QList<QPointer<MainWindow>> windows;
    return windows;
}
} // namespace

MainWindow *MainWindow::openWindow(const QString &repo)
{
    if (!repo.isEmpty()) {
        for (const QPointer<MainWindow> &w : std::as_const(allWindows()))
            if (w && QDir::cleanPath(w->m_repo).compare(QDir::cleanPath(repo), Qt::CaseInsensitive) == 0) {
                w->showNormal();
                w->raise();
                w->activateWindow();
                return w;
            }
    }
    auto *w = new MainWindow(repo, false);
    w->setAttribute(Qt::WA_DeleteOnClose);
    // Cascade from the window that asked, so the new one is visibly separate.
    if (QWidget *from = QApplication::activeWindow())
        w->move(from->pos() + QPoint(36, 36));
    w->show();
    return w;
}

MainWindow::~MainWindow()
{
    allWindows().removeAll(this);
    GitRunner::cancel(m_logProcess); // a search through all changes would go on without the window
}

MainWindow::MainWindow(const QString &initialRepo, bool restoreLast, QWidget *parent)
    : QMainWindow(parent)
    , m_git(new GitRunner(this))
{
    allWindows().removeAll(nullptr);
    allWindows().append(this);
    if (allWindows().size() == 1) // the theme is application-wide: apply it once
        Theme::apply(static_cast<Theme::Mode>(QSettings().value(QStringLiteral("theme"), 0).toInt()));
    GitRunner::setCredentialHosts(AccountStore::instance().tokenHosts());
    connect(&AccountStore::instance(), &AccountStore::changed, this,
            [] { GitRunner::setCredentialHosts(AccountStore::instance().tokenHosts()); });

    m_frameCheck = new QTimer(this);
    m_frameCheck->setSingleShot(true);
    m_frameCheck->setInterval(200); // after the window has settled
    connect(m_frameCheck, &QTimer::timeout, this, &MainWindow::restoreLostFrame);

    setupActions();
    setupMenus();
    setupUi();
    updateThemedIcons();
    loadSettings(restoreLast && initialRepo.isEmpty());
    if (!initialRepo.isEmpty())
        QTimer::singleShot(0, this, [this, initialRepo] { addRepositoryPath(initialRepo); }); // adds it if needed, opens it
    updateEnabled();
    updateSyncButton();
    updateRepoButton();

#if QT_VERSION >= QT_VERSION_CHECK(6, 5, 0)
    connect(QGuiApplication::styleHints(), &QStyleHints::colorSchemeChanged, this, [this] {
        if (Theme::mode() == Theme::Mode::System)
            QTimer::singleShot(0, this, [this] {
                updateThemedIcons();
                applyTitleBarTheme();
            });
    });
#endif
    auto *clock = new QTimer(this);
    clock->setObjectName(QStringLiteral("relativeTimeTimer"));
    connect(clock, &QTimer::timeout, this, [this] {
        if (!isVisible() || isMinimized())
            return;
        m_commitHeader->updateTimes();
        updateSyncButton(); // "Last fetched 5 min ago"
    });
    clock->start(30000);
    connect(m_git, &GitRunner::busyChanged, m_busy, &QWidget::setVisible);
    connect(m_git, &GitRunner::progress, m_statusLabel, &QLabel::setText);
}

void MainWindow::setupActions()
{
    auto make = [this](const QString &text, const QKeySequence &key, auto slot) {
        auto *a = new QAction(text, this);
        if (!key.isEmpty())
            a->setShortcut(key);
        connect(a, &QAction::triggered, this, slot);
        return a;
    };
    m_actAddRepo = make(tr("Add local repository…"), QKeySequence(Qt::CTRL | Qt::Key_O), [this] { addExistingRepository(); });
    m_actClone = make(tr("Clone repository…"), QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_O), [this] { cloneRepository(); });
    m_actNewRepo = make(tr("New repository…"), QKeySequence(Qt::CTRL | Qt::Key_N), [this] { createRepository(); });
    m_actRemoveRepo = make(tr("Remove repository from list"), {}, [this] { removeCurrentRepository(); });
    m_actRefresh = make(tr("Refresh"), QKeySequence(Qt::Key_F5), [this] { refreshAll(); });
    m_actFetch = make(tr("Fetch"), QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_T), [this] { fetch(); });
    m_actPull = make(tr("Pull"), QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_P), [this] { pull(); });
    m_actPush = make(tr("Push"), QKeySequence(Qt::CTRL | Qt::Key_P), [this] { push(); });
    m_actAddRemote = make(tr("Add remote…"), {}, [this] { addRemote(); });
    m_actStash = make(tr("Stash all changes"), {}, [this] { stash(); });
    m_actStashPop = make(tr("Restore latest stash"), {}, [this] { stashPop(); });
    m_actFileManager = make(fileManagerName(), QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_F), [this] { openInFileManager(); });
    m_actTerminal = make(tr("Open in terminal"), QKeySequence(Qt::CTRL | Qt::Key_QuoteLeft), [this] { openTerminal(); });
    m_actEditor = make(tr("Open in external editor"), QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_A), [this] { openInEditor(); });
    m_actStashes = make(tr("Stashes…"), {}, [this] { showStashes(); });
    m_actSubmodules = make(tr("Update submodules"), {}, [this] {
        runOp(tr("Updating submodules"), m_repo,
              {QStringLiteral("submodule"), QStringLiteral("update"), QStringLiteral("--init"), QStringLiteral("--recursive")});
    });
    m_actSubmodules->setToolTip(tr("Check out the commit each submodule should be at (git submodule update --init --recursive)"));
    m_actApplyPatch = make(tr("Apply patch…"), {}, [this] { choosePatch(); });
    m_actSquashMerge = make(tr("Squash and merge…"), {}, [this] { mergeBranch(true); });
    m_actRenameBranch = make(tr("Rename branch…"), {}, [this] { renameBranch(); });
    m_actNewBranch = make(tr("New branch…"), QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_N), [this] { newBranch(); });
    m_actDeleteBranch = make(tr("Delete branch…"), {}, [this] { deleteBranch(); });
    m_actMerge = make(tr("Merge into current branch…"), QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_M), [this] { mergeBranch(); });
    m_actCheckoutRemote = make(tr("Checkout remote branch…"), {}, [this] { checkoutRemoteBranch(); });

    auto *themeGroup = new QActionGroup(this);
    m_actThemeSystem = make(tr("Follow system"), {}, [this] { setTheme(Theme::Mode::System); });
    m_actThemeLight = make(tr("Light"), {}, [this] { setTheme(Theme::Mode::Light); });
    m_actThemeDark = make(tr("Dark"), {}, [this] { setTheme(Theme::Mode::Dark); });
    for (QAction *a : {m_actThemeSystem, m_actThemeLight, m_actThemeDark}) {
        a->setCheckable(true);
        themeGroup->addAction(a);
    }
    m_actAccounts = make(tr("Accounts (GitHub / GitLab)…"), {}, [this] { AccountsDialog(this).exec(); });
    m_actPublishHosted = make(tr("Publish to GitHub / GitLab…"), {}, [this] { publishToHosting(); });
    m_actOpenRemote = make(tr("Open repository in browser"), QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_G),
                           [this] { openRemoteInBrowser(false); });
    m_actCreatePR = make(tr("Create pull / merge request"), QKeySequence(Qt::CTRL | Qt::Key_R),
                         [this] { openRemoteInBrowser(true); });
    m_actUndoCommit = make(tr("Undo last commit…"), {}, [this] { undoLastCommit(); });
    m_actCherryPick = make(tr("Cherry-pick from branch…"), {}, [this] { cherryPickFromBranch(); });
    m_actRebase = make(tr("Rebase current branch onto…"), {}, [this] { rebaseOnto(); });
    m_actForcePush = make(tr("Force push…"), {}, [this] { forcePush(); });
    m_actPushTags = make(tr("Push all tags"), {}, [this] {
        if (!m_remotes.isEmpty())
            runOp(tr("Pushing tags"), m_repo, {QStringLiteral("push"), QStringLiteral("--progress"), remoteName(), QStringLiteral("--tags")});
    });
    m_actGlobalConfig = make(tr("Git settings for this computer…"), QKeySequence(Qt::CTRL | Qt::Key_Comma),
                             [this] { editGitConfig(true); });
    m_actRepoConfig = make(tr("Repository git settings…"), {}, [this] { editGitConfig(false); });
    m_actOpenSettingsDir = make(tr("Open app settings folder"), {}, [this] {
        QDesktopServices::openUrl(QUrl::fromLocalFile(QFileInfo(QSettings().fileName()).absolutePath()));
    });
    m_actSplitDiff = make(tr("Split diff view"), QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_D), [this] {
        m_diff->setSplit(m_actSplitDiff->isChecked());
    });
    m_actSplitDiff->setCheckable(true);
    m_actWrapDiff = make(tr("Wrap long lines in diffs"), QKeySequence(Qt::ALT | Qt::Key_Z), [this] {
        DiffView::setWrapLines(m_actWrapDiff->isChecked());
    });
    m_actWrapDiff->setCheckable(true);
    m_actWrapDiff->setChecked(DiffView::wrapLines());
    m_actGroupFolders = make(tr("Group files by folder"), QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_L), [this] {
        setGroupByFolder(m_actGroupFolders->isChecked());
    });
    m_actGroupFolders->setCheckable(true);
    auto stored = [&make](const QString &text, const QString &key, std::function<void()> changed) {
        QAction *act = make(text, {}, [] {});
        act->setCheckable(true);
        act->setChecked(QSettings().value(key, true).toBool());
        connect(act, &QAction::toggled, act, [key, changed](bool on) {
            QSettings().setValue(key, on);
            changed();
        });
        return act;
    };
    m_actGraph = stored(tr("Show branch graph in History"), QStringLiteral("commitGraph"), [this] { applyGraph(); });
    m_actReviewPush = stored(tr("Show commits before pushing"), QStringLiteral("reviewPush"), [] {});

    switch (Theme::mode()) {
    case Theme::Mode::System: m_actThemeSystem->setChecked(true); break;
    case Theme::Mode::Light: m_actThemeLight->setChecked(true); break;
    case Theme::Mode::Dark: m_actThemeDark->setChecked(true); break;
    }
}

void MainWindow::setupMenus()
{
    auto *file = menuBar()->addMenu(tr("&File"));
    file->addAction(tr("New &window"), QKeySequence(Qt::CTRL | Qt::ALT | Qt::Key_N), this, [] { openWindow(QString()); });
    QMenu *openIn = file->addMenu(tr("Open repository in new window"));
    connect(openIn, &QMenu::aboutToShow, this, [this, openIn] {
        openIn->clear();
        reloadRepoList();
        for (const QString &r : std::as_const(m_repos)) {
            QAction *a = openIn->addAction(QFileInfo(r).fileName(), this, [r] { openWindow(r); });
            a->setToolTip(QDir::toNativeSeparators(r));
            a->setEnabled(QDir(r).exists());
        }
        if (m_repos.isEmpty())
            openIn->addAction(tr("(no repositories yet)"))->setEnabled(false);
    });
    file->addSeparator();
    file->addAction(m_actAddRepo);
    file->addAction(m_actClone);
    file->addAction(m_actNewRepo);
    file->addSeparator();
    file->addAction(m_actRemoveRepo);
    file->addSeparator();
    file->addAction(m_actAccounts);
    file->addAction(m_actGlobalConfig);
    file->addAction(m_actOpenSettingsDir);
    file->addSeparator();
    file->addAction(tr("Close window"), QKeySequence(Qt::CTRL | Qt::Key_W), this, &QWidget::close);
    file->addAction(tr("E&xit"), QKeySequence::Quit, qApp, &QApplication::closeAllWindows);

    auto *view = menuBar()->addMenu(tr("&View"));
    view->addAction(tr("Changes"), QKeySequence(Qt::CTRL | Qt::Key_1), this, [this] { m_tabs->setCurrentIndex(0); });
    view->addAction(tr("History"), QKeySequence(Qt::CTRL | Qt::Key_2), this, [this] { m_tabs->setCurrentIndex(1); });
    view->addAction(tr("Find commit"), QKeySequence::Find, this, [this] {
        if (m_repo.isEmpty())
            return;
        m_tabs->setCurrentIndex(1);
        m_historySearch->setFocus();
        m_historySearch->selectAll();
    });
    view->addAction(tr("Find in diff"), QKeySequence(Qt::Key_F3), this, [this] {
        if (!m_repo.isEmpty())
            m_diff->find();
    });
    view->addSeparator();
    auto *theme = view->addMenu(tr("Theme"));
    theme->addAction(m_actThemeSystem);
    theme->addAction(m_actThemeLight);
    theme->addAction(m_actThemeDark);
    auto *dates = view->addMenu(tr("Date format"));
    auto *dateGroup = new QActionGroup(this);
    for (const QString &f : {GitParse::kDefaultDateFormat, QStringLiteral("dd/MM/yyyy HH:mm"), QStringLiteral("MM/dd/yyyy h:mm AP"),
                             QStringLiteral("dd.MM.yyyy HH:mm"), QStringLiteral("d MMM yyyy HH:mm"),
                             QStringLiteral("ddd dd/MM/yyyy HH:mm:ss"), GitParse::kSystemDateFormat}) {
        QAction *a = dates->addAction(QString(), this, [this, f] { setDateFormat(f); });
        a->setData(f);
        m_dateFormatActions << a;
    }
    dates->addSeparator();
    m_dateFormatActions << dates->addAction(QString(), this, &MainWindow::chooseDateFormat);
    for (QAction *a : std::as_const(m_dateFormatActions)) {
        a->setCheckable(true);
        dateGroup->addAction(a);
    }
    connect(dates, &QMenu::aboutToShow, this, &MainWindow::updateDateFormatMenu); // examples show the current time
    updateDateFormatMenu();
    view->addAction(m_actSplitDiff);
    view->addAction(m_actWrapDiff);
    view->addAction(m_actGroupFolders);
    view->addAction(m_actGraph);

    auto *repo = menuBar()->addMenu(tr("&Repository"));
    repo->addAction(tr("New changelist…"), this, [this] {
        QStringList paths;
        for (QListWidgetItem *it : m_changesList->selectedItems())
            if (const QString p = it->data(ChangeDelegate::PathRole).toString(); !p.isEmpty())
                paths << p;
        newChangelist(paths);
    });
    repo->addAction(m_actRefresh);
    repo->addAction(m_actRepoConfig);
    repo->addAction(m_actOpenRemote);
    repo->addAction(m_actUndoCommit);
    repo->addAction(m_actPublishHosted);
    repo->addSeparator();
    repo->addAction(m_actFetch);
    repo->addAction(m_actPull);
    repo->addAction(m_actPush);
    repo->addAction(m_actForcePush);
    repo->addAction(m_actReviewPush);
    repo->addAction(m_actPushTags);
    repo->addAction(m_actAddRemote);
    repo->addSeparator();
    repo->addAction(m_actStash);
    repo->addAction(m_actStashPop);
    repo->addAction(m_actStashes);
    repo->addAction(m_actApplyPatch);
    repo->addSeparator();
    repo->addAction(m_actFileManager);
    repo->addAction(m_actTerminal);
    repo->addAction(m_actEditor);
    repo->addSeparator();
    repo->addAction(m_actSubmodules);
    repo->addAction(tr("Choose external editor…"), this, [this] { chooseEditor(); });

    auto *branch = menuBar()->addMenu(tr("&Branch"));
    branch->addAction(m_actNewBranch);
    branch->addAction(m_actCheckoutRemote);
    branch->addAction(m_actMerge);
    branch->addAction(m_actSquashMerge);
    branch->addAction(m_actRebase);
    branch->addAction(m_actCherryPick);
    branch->addAction(m_actCreatePR);
    branch->addSeparator();
    branch->addAction(m_actRenameBranch);
    branch->addAction(m_actDeleteBranch);

    auto *help = menuBar()->addMenu(tr("&Help"));
    help->addAction(tr("About GitDesk Qt"), this, &MainWindow::showAbout);
}

void MainWindow::showAbout()
{
    QDialog dlg(this);
    dlg.setObjectName(QStringLiteral("about"));
    dlg.setWindowTitle(tr("About GitDesk Qt"));
    auto *box = new QVBoxLayout(&dlg);
    box->setContentsMargins(40, 28, 40, 24);
    box->setSpacing(4);
    box->setSizeConstraint(QLayout::SetFixedSize);

    auto addLabel = [&](const QString &text, const char *name) {
        auto *l = new QLabel(text);
        l->setObjectName(QLatin1String(name));
        l->setTextFormat(Qt::PlainText);
        l->setAlignment(Qt::AlignCenter);
        box->addWidget(l);
        return l;
    };
    auto *icon = addLabel(QString(), "aboutIcon");
    icon->setPixmap(QIcon(QStringLiteral(":/ui/icons/gitdesk-qt-256.png")).pixmap(QSize(72, 72), devicePixelRatioF()));
    box->addSpacing(8);
    addLabel(QStringLiteral("GitDesk Qt"), "aboutName");
    addLabel(tr("Version %1").arg(QStringLiteral(GITDESK_VERSION)), "aboutVersion")->setTextInteractionFlags(Qt::TextSelectableByMouse);
    box->addSpacing(12);
    addLabel(tr("A fast, native Git client"), "aboutTagline");
    const QString qt = QStringLiteral("Qt %1").arg(QString::fromLatin1(qVersion()));
    auto *details = addLabel(qt, "aboutDetails");
    details->setTextInteractionFlags(Qt::TextSelectableByMouse);
    // Fills in when git answers; the dialog may be closed by then.
    m_git->run(QString(), {QStringLiteral("--version")}, [details = QPointer<QLabel>(details), qt](const GitResult &r) {
        if (details && r.ok())
            details->setText(qt + QStringLiteral("  ·  ") + r.outText().trimmed().replace(QLatin1String("git version"), QLatin1String("Git")));
    });
    box->addSpacing(20);
    auto *close = new QPushButton(tr("Close"));
    close->setObjectName(QStringLiteral("primary"));
    close->setDefault(true);
    close->setMinimumWidth(110);
    connect(close, &QPushButton::clicked, &dlg, &QDialog::accept);
    box->addWidget(close, 0, Qt::AlignHCenter);
    dlg.exec();
}

QWidget *MainWindow::createWelcomePage()
{
    auto *page = new QWidget;
    page->setObjectName(QStringLiteral("welcome"));
    page->setAttribute(Qt::WA_StyledBackground);
    auto *outer = new QVBoxLayout(page);
    auto *column = new QWidget;
    column->setMaximumWidth(460);
    auto *v = new QVBoxLayout(column);
    v->setSpacing(10);

    auto *title = new QLabel(tr("Welcome to GitDesk Qt"));
    title->setObjectName(QStringLiteral("welcomeTitle"));
    auto *subtitle = new QLabel(tr("A fast, native Git client. Pick a repository to get started."));
    subtitle->setObjectName(QStringLiteral("welcomeSubtitle"));
    subtitle->setWordWrap(true);
    v->addWidget(title);
    v->addWidget(subtitle);
    v->addSpacing(16);

    auto makeButton = [&](const QString &text, QAction *action) {
        auto *b = new QPushButton(text);
        b->setObjectName(QStringLiteral("welcomeButton"));
        b->setIconSize(QSize(22, 22));
        b->setCursor(Qt::PointingHandCursor);
        connect(b, &QPushButton::clicked, action, &QAction::trigger);
        v->addWidget(b);
        return b;
    };
    m_welcomeAdd = makeButton(tr("Add an existing repository from your computer"), m_actAddRepo);
    m_welcomeClone = makeButton(tr("Clone a repository from a URL"), m_actClone);
    m_welcomeNew = makeButton(tr("Create a new repository"), m_actNewRepo);

    outer->addStretch(2);
    outer->addWidget(column, 0, Qt::AlignHCenter);
    outer->addStretch(3);
    return page;
}

void MainWindow::setupUi()
{
    auto *central = new QWidget;
    auto *root = new QVBoxLayout(central);
    root->setContentsMargins(0, 0, 0, 0);
    root->setSpacing(0);

    // ── top bar ──
    auto *topBar = new QWidget;
    topBar->setObjectName(QStringLiteral("topBar"));
    topBar->setAttribute(Qt::WA_StyledBackground);
    auto *tl = new QHBoxLayout(topBar);
    tl->setContentsMargins(0, 0, 8, 0);
    tl->setSpacing(0);

    m_repoButton = new HeaderButton(Icons::Repo);
    m_repoButton->setSubtitle(tr("Current repository"));
    m_branchButton = new HeaderButton(Icons::Branch);
    m_branchButton->setSubtitle(tr("Current branch"));
    m_syncButton = new HeaderButton(Icons::Fetch);
    m_syncButton->setSubtitleOnTop(false);
    m_syncButton->setShowArrow(false);
    m_syncButton->setContextMenuPolicy(Qt::CustomContextMenu);
    m_refreshButton = new QToolButton;
    m_refreshButton->setObjectName(QStringLiteral("flatTool"));
    m_refreshButton->setDefaultAction(m_actRefresh);
    m_refreshButton->setIconSize(QSize(18, 18));
    m_refreshButton->setToolButtonStyle(Qt::ToolButtonIconOnly);

    tl->addWidget(m_repoButton);
    tl->addWidget(m_branchButton);
    tl->addWidget(m_syncButton);
    tl->addStretch(1);
    tl->addWidget(m_refreshButton);
    root->addWidget(topBar);

    m_repoPopup = new PopupList(tr("Repositories"), this);
    m_repoPopup->addFooterButton(tr("Add local repository…"), Icons::Folder, [this] { addExistingRepository(); });
    m_repoPopup->addFooterButton(tr("Clone repository…"), Icons::Clone, [this] { cloneRepository(); });
    m_repoPopup->addFooterButton(tr("New repository…"), Icons::Plus, [this] { createRepository(); });
    connect(m_repoPopup, &PopupList::activated, this, [this](const QString &repo) {
        for (const QPointer<MainWindow> &w : std::as_const(allWindows()))
            if (w && w != this && QDir::cleanPath(w->m_repo).compare(QDir::cleanPath(repo), Qt::CaseInsensitive) == 0) {
                w->showNormal(); // already open in another window: go there instead of opening it twice
                w->raise();
                w->activateWindow();
                return;
            }
        openRepository(repo);
    });

    m_branchPopup = new PopupList(tr("Branches"), this);
    m_branchPopup->addFooterButton(tr("New branch…"), Icons::Plus, [this] { newBranch(); });
    m_branchPopup->addFooterButton(tr("Checkout remote branch…"), Icons::Remote, [this] { checkoutRemoteBranch(); });
    m_branchPopup->addFooterButton(tr("Delete branch…"), Icons::Trash, [this] { deleteBranch(); });
    connect(m_branchPopup, &PopupList::activated, this, &MainWindow::switchToRef);
    connect(m_branchPopup, &PopupList::itemMenuRequested, this, &MainWindow::branchContextMenu);

    connect(m_repoButton, &QAbstractButton::clicked, this, &MainWindow::showRepoPopup);
    connect(m_branchButton, &QAbstractButton::clicked, this, &MainWindow::showBranchPopup);
    connect(m_syncButton, &QAbstractButton::clicked, this, &MainWindow::syncPrimary);
    connect(m_syncButton, &QWidget::customContextMenuRequested, this, [this](const QPoint &pos) {
        QMenu menu(this);
        menu.addAction(m_actFetch);
        menu.addAction(m_actPull);
        menu.addAction(m_actPush);
        menu.addSeparator();
        menu.addAction(m_actForcePush);
        menu.addAction(m_actPushTags);
        menu.exec(m_syncButton->mapToGlobal(pos));
    });

    // ── changes page ──
    auto *changesPage = new QWidget;
    auto *cv = new QVBoxLayout(changesPage);
    cv->setContentsMargins(0, 0, 0, 0);
    cv->setSpacing(0);

    auto *hdrWidget = new QWidget;
    hdrWidget->setObjectName(QStringLiteral("changesHeader"));
    hdrWidget->setAttribute(Qt::WA_StyledBackground);
    auto *hdr = new QHBoxLayout(hdrWidget);
    hdr->setContentsMargins(10, 8, 10, 8);
    m_selectAll = new QCheckBox(tr("0 changed files"));
    m_selectAll->setTristate(true);
    hdr->addWidget(m_selectAll);
    hdr->addStretch(1);
    m_groupButton = new QToolButton;
    m_groupButton->setObjectName(QStringLiteral("flatTool"));
    m_groupButton->setDefaultAction(m_actGroupFolders);
    m_groupButton->setToolButtonStyle(Qt::ToolButtonIconOnly);
    m_groupButton->setCursor(Qt::PointingHandCursor);
    m_groupButton->setToolTip(tr("Group files by folder (Ctrl+Shift+L)"));
    hdr->addWidget(m_groupButton);
    cv->addWidget(hdrWidget);

    // Shown while a merge / rebase / cherry-pick / revert is in progress.
    m_opBanner = new QWidget;
    m_opBanner->setObjectName(QStringLiteral("opBanner"));
    m_opBanner->setAttribute(Qt::WA_StyledBackground);
    auto *ob = new QVBoxLayout(m_opBanner);
    ob->setContentsMargins(12, 8, 10, 8);
    ob->setSpacing(6);
    m_opLabel = new QLabel;
    m_opLabel->setWordWrap(true);
    m_opLabel->setTextFormat(Qt::PlainText);
    ob->addWidget(m_opLabel);
    auto *obButtons = new QHBoxLayout;
    m_opContinue = new QPushButton(tr("Continue"));
    m_opContinue->setObjectName(QStringLiteral("primary"));
    m_opSkip = new QPushButton(tr("Skip"));
    m_opAbort = new QPushButton(tr("Abort"));
    obButtons->addWidget(m_opContinue);
    obButtons->addWidget(m_opSkip);
    obButtons->addStretch(1);
    obButtons->addWidget(m_opAbort);
    ob->addLayout(obButtons);
    m_opBanner->hide();
    cv->addWidget(m_opBanner);
    connect(m_opContinue, &QPushButton::clicked, this, &MainWindow::continueOperation);
    connect(m_opSkip, &QPushButton::clicked, this, &MainWindow::skipOperation);
    connect(m_opAbort, &QPushButton::clicked, this, &MainWindow::abortOperation);

    auto *changesList = new ChangesListWidget;
    m_changesList = changesList;
    connect(changesList, &ChangesListWidget::filesDropped, this, [this](const QStringList &paths, const QString &list) {
        QTimer::singleShot(0, this, [this, paths, list] { moveToChangelist(paths, list); }); // after the drag ends
    });
    auto *changeDelegate = new ChangeDelegate(m_changesList);
    changeDelegate->onFolderToggled = [this](const QString &folder) {
        if (!m_collapsedChanges.remove(folder))
            m_collapsedChanges.insert(folder);
        applyCollapsed(m_changesList, m_collapsedChanges);
    };
    m_changesList->setItemDelegate(changeDelegate);
    m_changesList->setUniformItemSizes(true);
    m_changesList->setSelectionMode(QAbstractItemView::ExtendedSelection);
    m_changesList->setContextMenuPolicy(Qt::CustomContextMenu);
    m_changesList->setMouseTracking(true);
    cv->addWidget(m_changesList, 1);

    auto *commitPanel = new QWidget;
    commitPanel->setObjectName(QStringLiteral("commitPanel"));
    commitPanel->setAttribute(Qt::WA_StyledBackground);
    auto *pv = new QVBoxLayout(commitPanel);
    pv->setContentsMargins(10, 10, 10, 10);
    pv->setSpacing(8);
    m_summary = new QLineEdit;
    m_summary->setPlaceholderText(tr("Summary (required)"));
    m_description = new QPlainTextEdit;
    m_description->setPlaceholderText(tr("Description"));
    m_description->setFixedHeight(90);
    m_description->setTabChangesFocus(true);
    m_commitButton = new QPushButton(tr("Commit"));
    m_commitButton->setObjectName(QStringLiteral("primary"));
    m_commitButton->setCursor(Qt::PointingHandCursor);
    pv->addWidget(m_summary);
    pv->addWidget(m_description);
    m_amend = new QCheckBox(tr("Amend last commit"));
    m_amend->setToolTip(tr("Replace the last commit with one that also contains the checked changes and this message"));
    connect(m_amend, &QCheckBox::toggled, this, &MainWindow::onAmendToggled);
    pv->addWidget(m_amend);
    pv->addWidget(m_commitButton);
    cv->addWidget(commitPanel);

    for (auto key : {Qt::Key_Return, Qt::Key_Enter}) {
        auto *sc = new QShortcut(QKeySequence(Qt::CTRL | key), commitPanel);
        sc->setContext(Qt::WidgetWithChildrenShortcut);
        connect(sc, &QShortcut::activated, this, &MainWindow::commit);
    }

    connect(m_changesList, &QListWidget::itemSelectionChanged, this, [this] { showChangeDiff(currentChangeIndex(), false); });
    connect(m_changesList, &QListWidget::itemChanged, this, &MainWindow::onChangeItemChanged);
    connect(m_changesList, &QListWidget::customContextMenuRequested, this, &MainWindow::changesContextMenu);
    connect(m_changesList, &QListWidget::itemDoubleClicked, this, [this](QListWidgetItem *it) {
        const int i = it->data(kRoleIndex).toInt();
        if (i < 0 || i >= m_changes.size())
            return;
        const FileChange &c = m_changes[i];
        if (c.isConflicted() && c.x == c.y && !c.isDeleted())
            openMergeEditor(c.path);
        else
            openFile(absPath(c.path));
    });
    connect(m_selectAll, &QCheckBox::clicked, this, &MainWindow::onSelectAllClicked);
    connect(m_summary, &QLineEdit::textChanged, this, &MainWindow::updateCommitButton);
    connect(m_summary, &QLineEdit::returnPressed, this, [this] { m_description->setFocus(); });
    connect(m_commitButton, &QPushButton::clicked, this, &MainWindow::commit);

    // ── history page ──
    m_historySplitter = new QSplitter(Qt::Vertical);
    m_historySplitter->setChildrenCollapsible(false);
    m_historyList = new QListWidget;
    m_historyList->setItemDelegate(new CommitDelegate(m_historyList));
    m_historyList->setUniformItemSizes(true);
    m_historyList->setContextMenuPolicy(Qt::CustomContextMenu);
    m_historyList->setMouseTracking(true);
    m_historyList->setSelectionMode(QAbstractItemView::ExtendedSelection);
    // Dragging commits reorders them (an interactive rebase, after a confirmation).
    m_historyList->setDragDropMode(QAbstractItemView::InternalMove);
    m_historyList->setDefaultDropAction(Qt::MoveAction);
    connect(m_historyList->model(), &QAbstractItemModel::rowsMoved, this,
            [this] { QMetaObject::invokeMethod(this, &MainWindow::onHistoryRowsMoved, Qt::QueuedConnection); });
    m_historySearch = new QLineEdit;
    m_historySearch->setObjectName(QStringLiteral("historySearch"));
    m_historySearch->setPlaceholderText(tr("Filter commits (message, author, SHA)"));
    m_historySearch->setClearButtonEnabled(true);
    connect(m_historySearch, &QLineEdit::textChanged, this, &MainWindow::applyHistoryFilter);
    m_commitFiles = new QListWidget;
    auto *commitDelegate = new ChangeDelegate(m_commitFiles);
    commitDelegate->onFolderToggled = [this](const QString &folder) {
        if (!m_collapsedCommit.remove(folder))
            m_collapsedCommit.insert(folder);
        applyCollapsed(m_commitFiles, m_collapsedCommit);
    };
    m_commitFiles->setItemDelegate(commitDelegate);
    m_commitFiles->setMouseTracking(true);
    m_commitFiles->setUniformItemSizes(true);
    m_commitFiles->setTextElideMode(Qt::ElideMiddle);
    m_commitFiles->setIconSize(QSize(16, 16));
    m_commitFiles->setContextMenuPolicy(Qt::CustomContextMenu);
    connect(m_commitFiles, &QListWidget::customContextMenuRequested, this, &MainWindow::commitFilesContextMenu);
    // Files of the selected commit, with a header that holds the folder-grouping toggle.
    auto *filesPane = new QWidget;
    auto *fv = new QVBoxLayout(filesPane);
    fv->setContentsMargins(0, 0, 0, 0);
    fv->setSpacing(0);
    auto *filesHeader = new QWidget;
    filesHeader->setObjectName(QStringLiteral("changesHeader"));
    filesHeader->setAttribute(Qt::WA_StyledBackground);
    auto *fh = new QHBoxLayout(filesHeader);
    fh->setContentsMargins(14, 6, 10, 6);
    m_commitFilesLabel = new QLabel;
    m_commitFilesLabel->setObjectName(QStringLiteral("sectionLabel"));
    fh->addWidget(m_commitFilesLabel);
    fh->addStretch(1);
    m_commitGroupButton = new QToolButton;
    m_commitGroupButton->setObjectName(QStringLiteral("flatTool"));
    m_commitGroupButton->setDefaultAction(m_actGroupFolders);
    m_commitGroupButton->setToolButtonStyle(Qt::ToolButtonIconOnly);
    m_commitGroupButton->setCursor(Qt::PointingHandCursor);
    m_commitGroupButton->setToolTip(tr("Group files by folder (Ctrl+Shift+L)"));
    fh->addWidget(m_commitGroupButton);
    fv->addWidget(filesHeader);
    fv->addWidget(m_commitFiles, 1);
    {
        auto *pane = new QWidget;
        auto *hv = new QVBoxLayout(pane);
        hv->setContentsMargins(0, 0, 0, 0);
        hv->setSpacing(0);
        auto *bar = new QWidget;
        bar->setObjectName(QStringLiteral("changesHeader"));
        bar->setAttribute(Qt::WA_StyledBackground);
        auto *bl = new QHBoxLayout(bar);
        bl->setContentsMargins(10, 6, 10, 6);
        bl->addWidget(m_historySearch);
        hv->addWidget(bar);
        // Which branches are listed, and the filters.
        auto *bar2 = new QWidget;
        bar2->setObjectName(QStringLiteral("changesHeader"));
        bar2->setAttribute(Qt::WA_StyledBackground);
        auto *b2 = new QHBoxLayout(bar2);
        b2->setContentsMargins(8, 0, 10, 4);
        b2->setSpacing(2);
        auto link = [](const QString &tip) {
            auto *b = new QToolButton;
            b->setObjectName(QStringLiteral("linkButton"));
            b->setCursor(Qt::PointingHandCursor);
            b->setToolTip(tip);
            return b;
        };
        m_scopeButton = link(tr("Branches shown in the list"));
        connect(m_scopeButton, &QToolButton::clicked, this, &MainWindow::showScopePopup);
        m_filterButton = link(QString());
        connect(m_filterButton, &QToolButton::clicked, this, &MainWindow::editLogFilter);
        m_filterClear = link(tr("Remove the filter"));
        m_filterClear->setText(QStringLiteral("✕"));
        connect(m_filterClear, &QToolButton::clicked, this, [this] { setLogFilter({}); });
        for (QToolButton *b : {m_scopeButton, m_filterButton}) // long names are cut, not the panel widened
            b->setSizePolicy(QSizePolicy::Maximum, QSizePolicy::Fixed), b->setMinimumWidth(40);
        b2->addWidget(m_scopeButton);
        b2->addStretch(1);
        b2->addWidget(m_filterButton);
        b2->addWidget(m_filterClear);
        hv->addWidget(bar2);
        m_scopePopup = new PopupList(tr("Show commits of"), this);
        connect(m_scopePopup, &PopupList::activated, this, &MainWindow::setLogScope);
        updateLogBar();
        hv->addWidget(m_historyList, 1);
        m_historySplitter->addWidget(pane);
    }
    m_historySplitter->addWidget(filesPane);
    m_historySplitter->setStretchFactor(0, 3);
    m_historySplitter->setStretchFactor(1, 2);

    m_refreshTimer = new QTimer(this);
    m_refreshTimer->setSingleShot(true);
    connect(m_refreshTimer, &QTimer::timeout, this, &MainWindow::refresh);
    m_selectTimer = new QTimer(this);
    m_selectTimer->setSingleShot(true);
    m_selectTimer->setInterval(90);
    connect(m_selectTimer, &QTimer::timeout, this, &MainWindow::onCommitSelected);
    connect(m_historyList, &QListWidget::itemSelectionChanged, this, &MainWindow::onHistorySelectionChanged);
    connect(m_historyList, &QListWidget::customContextMenuRequested, this, &MainWindow::historyContextMenu);
    connect(m_commitFiles, &QListWidget::itemSelectionChanged, this, &MainWindow::onCommitFileSelected);

    m_tabs = new MaterialTabWidget;
    m_tabs->setDocumentMode(true);
    m_tabs->tabBar()->setExpanding(true);
    m_tabs->addTab(changesPage, tr("Changes"));
    m_tabs->addTab(m_historySplitter, tr("History"));
    connect(m_tabs, &QTabWidget::currentChanged, this, [this](int i) {
        m_commitHeaderScroll->setVisible(i == 1 && !m_selectedCommit.isEmpty() && !m_historyList->selectedItems().isEmpty());
        if (i == 0)
            showChangeDiff(currentChangeIndex(), false);
        else {
            m_commitHeader->updateTimes();
            onCommitSelected();
        }
        refreshSoon(100); // another program may have committed while this window was the active one
    });

    // ── diff ──
    m_diff = new DiffView;
    m_diff->setSplit(QSettings().value(QStringLiteral("splitDiff"), false).toBool());
    m_groupByFolder = QSettings().value(QStringLiteral("groupByFolder"), true).toBool();
    m_actGroupFolders->setChecked(m_groupByFolder);
    connect(m_diff, &DiffView::excludedLinesChanged, this, &MainWindow::onExcludedLinesChanged);
    connect(m_diff, &DiffView::discardLinesRequested, this, &MainWindow::discardLines);
    connect(m_diff, &DiffView::optionsChanged, this, &MainWindow::reshowDiff);
    connect(m_diff, &DiffView::wrapChanged, m_actWrapDiff, &QAction::setChecked);
    connect(m_diff, &DiffView::splitChanged, this, [this](bool split) {
        QSettings().setValue(QStringLiteral("splitDiff"), split);
        if (m_actSplitDiff)
            m_actSplitDiff->setChecked(split);
    });

    m_mainSplitter = new QSplitter(Qt::Horizontal);
    m_mainSplitter->setChildrenCollapsible(false);
    m_mainSplitter->addWidget(m_tabs);
    // Right side: commit summary (History tab only) above the diff, with a draggable divider.
    auto *rightPane = new QSplitter(Qt::Vertical);
    rightPane->setObjectName(QStringLiteral("commitSplitter"));
    rightPane->setChildrenCollapsible(false);
    rightPane->setHandleWidth(5);
    m_commitSplitter = rightPane;
    m_commitHeader = new CommitHeader;
    m_commitHeaderScroll = new QScrollArea;
    m_commitHeaderScroll->setObjectName(QStringLiteral("commitHeaderScroll"));
    m_commitHeaderScroll->setFrameShape(QFrame::NoFrame);
    m_commitHeaderScroll->setWidgetResizable(true);
    m_commitHeaderScroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    m_commitHeaderScroll->setMinimumHeight(60);
    m_commitHeaderScroll->setWidget(m_commitHeader);
    m_commitHeaderScroll->hide();
    connect(m_commitHeader, &CommitHeader::parentClicked, this, [this](const QString &sha) {
        for (int i = 0; i < m_historyList->count(); ++i)
            if (m_historyList->item(i)->data(kRoleIndex).toString() == sha) {
                m_historyList->setCurrentRow(i);
                m_historyList->scrollToItem(m_historyList->item(i));
                return;
            }
        m_statusLabel->setText(tr("%1 is older than the commits listed").arg(sha.left(8)));
    });
    rightPane->addWidget(m_commitHeaderScroll);
    rightPane->addWidget(m_diff);
    rightPane->setStretchFactor(0, 0);
    rightPane->setStretchFactor(1, 1);
    rightPane->setSizes({190, 600});
    m_mainSplitter->addWidget(rightPane);
    m_mainSplitter->setStretchFactor(0, 0);
    m_mainSplitter->setStretchFactor(1, 1);
    m_mainSplitter->setSizes({360, 900});
    m_tabs->setMinimumWidth(280);

    m_stack = new QStackedWidget;
    m_stack->addWidget(createWelcomePage());
    m_stack->addWidget(m_mainSplitter);
    root->addWidget(m_stack, 1);
    setCentralWidget(central);

    // ── status bar ──
    m_statusLabel = new QLabel;
    m_busy = new QProgressBar;
    m_busy->setRange(0, 0);
    m_busy->setFixedSize(110, 6);
    m_busy->setTextVisible(false);
    m_busy->hide();
    statusBar()->setSizeGripEnabled(false);
    statusBar()->addWidget(m_statusLabel, 1);
    statusBar()->addPermanentWidget(m_busy);

    resize(1280, 800);
}

void MainWindow::updateDateFormatMenu()
{
    const QString current = GitParse::dateFormat();
    const QDateTime now = QDateTime::currentDateTime();
    bool preset = false;
    for (QAction *a : std::as_const(m_dateFormatActions)) {
        const QString f = a->data().toString();
        if (f.isEmpty()) { // the last one
            const QString text = preset ? tr("Custom…") : tr("Custom: %1…").arg(GitParse::formatDate(now, current));
            a->setText(QString(text).replace(QLatin1Char('&'), QLatin1String("&&")));
            a->setChecked(!preset);
            continue;
        }
        a->setText(QStringLiteral("%1   (%2)").arg(GitParse::formatDate(now, f), f == GitParse::kSystemDateFormat ? tr("system format") : f));
        a->setChecked(f == current);
        preset = preset || f == current;
    }
}

void MainWindow::setDateFormat(const QString &format)
{
    GitParse::setDateFormat(format);
    for (const QPointer<MainWindow> &w : std::as_const(allWindows())) {
        if (!w)
            continue;
        for (int i = 0; i < w->m_historyList->count(); ++i) {
            QListWidgetItem *item = w->m_historyList->item(i);
            item->setData(CommitDelegate::TimeRole, GitParse::dateTime(item->data(CommitDelegate::DateRole).toString()));
        }
        w->m_commitHeader->updateTimes();
        w->updateSyncButton();
        w->updateDateFormatMenu();
    }
}

void MainWindow::chooseDateFormat()
{
    updateDateFormatMenu(); // the click ticked "Custom…"; nothing is chosen yet
    QDialog dlg(this);
    dlg.setWindowTitle(tr("Date format"));
    auto *box = new QVBoxLayout(&dlg);
    auto *edit = new QLineEdit;
    const QString current = GitParse::dateFormat();
    edit->setText(current == GitParse::kSystemDateFormat ? GitParse::kDefaultDateFormat : current);
    edit->setAccessibleName(tr("Date format"));
    auto *preview = new QLabel;
    preview->setTextFormat(Qt::PlainText);
    auto *help = new QLabel(tr("dd day   MM month   yyyy year   ddd weekday   MMM month name\n"
                               "HH hour (24 h)   h hour with AP (AM/PM)   mm minutes   ss seconds\n"
                               "Put other words in single quotes: 'at' HH:mm"));
    help->setTextFormat(Qt::PlainText);
    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
    box->addWidget(edit);
    box->addWidget(preview);
    box->addWidget(help);
    box->addWidget(buttons);
    auto check = [=] {
        const QString f = edit->text().trimmed();
        const bool ok = GitParse::isValidDateFormat(f);
        preview->setText(ok ? tr("Example: %1").arg(GitParse::formatDate(QDateTime::currentDateTime(), f))
                            : tr("This format does not show a date, or is too long"));
        buttons->button(QDialogButtonBox::Ok)->setEnabled(ok);
    };
    connect(edit, &QLineEdit::textChanged, &dlg, check);
    connect(buttons, &QDialogButtonBox::accepted, &dlg, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);
    check();
    edit->selectAll();
    if (dlg.exec() == QDialog::Accepted)
        setDateFormat(edit->text().trimmed());
}

void MainWindow::setTheme(Theme::Mode mode)
{
    Theme::apply(mode);
    QSettings().setValue(QStringLiteral("theme"), static_cast<int>(mode));
    for (const QPointer<MainWindow> &w : std::as_const(allWindows())) {
        if (!w)
            continue;
        w->updateThemedIcons();
        w->applyTitleBarTheme();
        QAction *a = mode == Theme::Mode::System ? w->m_actThemeSystem
                     : mode == Theme::Mode::Light ? w->m_actThemeLight
                                                  : w->m_actThemeDark;
        a->setChecked(true);
    }
}

void MainWindow::showEvent(QShowEvent *e)
{
    QMainWindow::showEvent(e);
    applyTitleBarTheme();
    m_frameCheck->start();
}

void MainWindow::resizeEvent(QResizeEvent *e)
{
    QMainWindow::resizeEvent(e);
    m_frameCheck->start(); // losing the frame enlarges the content, which ends up here
}

// Windows sometimes ends up with an empty frame for the window: the title bar with its minimize, maximize and
// close buttons is gone and the content covers its place, until something makes Windows work out the frame
// again. Seen on Windows 10 with Qt 6.12; what sets it off is not known.
void MainWindow::restoreLostFrame()
{
#ifdef Q_OS_WIN
    if (!isVisible() || isMinimized() || isFullScreen() || QGuiApplication::platformName() != QLatin1String("windows"))
        return;
    const HWND hwnd = reinterpret_cast<HWND>(winId());
    RECT window, client;
    if (IsIconic(hwnd) || (GetWindowLongPtrW(hwnd, GWL_STYLE) & WS_CAPTION) != WS_CAPTION || !GetWindowRect(hwnd, &window)
        || !GetClientRect(hwnd, &client) || client.bottom < window.bottom - window.top)
        return;
    SetWindowPos(hwnd, nullptr, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED);
#endif
}

void MainWindow::applyTitleBarTheme()
{
#ifdef Q_OS_WIN
    // Windows 10 does not always follow the app's color scheme for the title bar; set it directly.
    using DwmSetWindowAttributeFn = HRESULT(WINAPI *)(HWND, DWORD, LPCVOID, DWORD);
    static const auto setAttr = [] {
        HMODULE dwm = LoadLibraryW(L"dwmapi.dll");
        return dwm ? reinterpret_cast<DwmSetWindowAttributeFn>(GetProcAddress(dwm, "DwmSetWindowAttribute")) : nullptr;
    }();
    if (!setAttr)
        return;
    const BOOL dark = Theme::colors().dark ? TRUE : FALSE;
    const HWND hwnd = reinterpret_cast<HWND>(winId());
    // 20 = DWMWA_USE_IMMERSIVE_DARK_MODE (Win10 2004+), 19 = same attribute on Win10 1809–1909.
    if (FAILED(setAttr(hwnd, 20, &dark, sizeof(dark))))
        setAttr(hwnd, 19, &dark, sizeof(dark));
    // Windows 11: paint the title bar in the app's own colours (ignored by Windows 10).
    const ThemeColors &c = Theme::colors();
    auto ref = [](const QColor &q) { return COLORREF(q.red() | (q.green() << 8) | (q.blue() << 16)); };
    const COLORREF caption = ref(c.chrome), text = ref(c.text), border = ref(c.chrome);
    setAttr(hwnd, 35, &caption, sizeof(caption)); // DWMWA_CAPTION_COLOR
    setAttr(hwnd, 36, &text, sizeof(text));       // DWMWA_TEXT_COLOR
    setAttr(hwnd, 34, &border, sizeof(border));   // DWMWA_BORDER_COLOR
    // Force a non-client repaint so the change is visible immediately. Windows 10 only redraws the
    // title bar on an activation change, so send one (inactive, then the real state) ourselves.
    SetWindowPos(hwnd, nullptr, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED);
    const bool active = GetForegroundWindow() == hwnd;
    SendMessageW(hwnd, WM_NCACTIVATE, active ? FALSE : TRUE, 0);
    SendMessageW(hwnd, WM_NCACTIVATE, active ? TRUE : FALSE, 0);
    RedrawWindow(hwnd, nullptr, nullptr, RDW_FRAME | RDW_INVALIDATE | RDW_UPDATENOW);
#endif
}

void MainWindow::updateThemedIcons()
{
    const ThemeColors &c = Theme::colors();
    m_actRefresh->setIcon(Icons::get(Icons::Refresh, c.muted));
    m_actAddRepo->setIcon(Icons::get(Icons::Folder, c.text));
    m_actClone->setIcon(Icons::get(Icons::Clone, c.text));
    m_actNewRepo->setIcon(Icons::get(Icons::Plus, c.text));
    m_actNewBranch->setIcon(Icons::get(Icons::Branch, c.text));
    m_actFetch->setIcon(Icons::get(Icons::Fetch, c.text));
    m_actPull->setIcon(Icons::get(Icons::Pull, c.text));
    m_actPush->setIcon(Icons::get(Icons::Push, c.text));
    m_welcomeAdd->setIcon(Icons::get(Icons::Folder, c.accent));
    m_welcomeClone->setIcon(Icons::get(Icons::Clone, c.accent));
    m_welcomeNew->setIcon(Icons::get(Icons::Plus, c.accent));

    for (int i = 0; i < m_changesList->count(); ++i) {
        QListWidgetItem *it = m_changesList->item(i);
        const int idx = it->data(kRoleIndex).toInt();
        if (idx >= 0 && idx < m_changes.size())
            it->setIcon(statusIcon(m_changes[idx]));
    }
    m_groupButton->setIcon(Icons::get(Icons::Folder, c.muted));
    m_commitGroupButton->setIcon(Icons::get(Icons::Folder, c.muted));
    m_actGroupFolders->setIcon(Icons::get(Icons::Folder, c.muted));
    for (int i = 0; i < m_commitFiles->count(); ++i) {
        QListWidgetItem *it = m_commitFiles->item(i);
        if (!it->data(kRoleFolder).toString().isEmpty())
            continue;
        FileChange fc;
        fc.x = it->data(Qt::UserRole + 2).toChar().toLatin1();
        it->setIcon(statusIcon(fc));
    }
    m_repoButton->update();
    m_branchButton->update();
    m_syncButton->update();
}

void MainWindow::loadSettings(bool openLast)
{
    QSettings s;
    restoreGeometry(s.value(QStringLiteral("geometry")).toByteArray());
    m_mainSplitter->restoreState(s.value(QStringLiteral("mainSplitter")).toByteArray());
    m_historySplitter->restoreState(s.value(QStringLiteral("historySplitter")).toByteArray());
    m_tabs->setCurrentIndex(qBound(0, s.value(QStringLiteral("tab"), 0).toInt(), 1));
    m_commitSplitter->restoreState(s.value(QStringLiteral("commitSplitter")).toByteArray());
    m_repos = s.value(QStringLiteral("repositories")).toStringList();
    if (!openLast)
        return;
    const QString last = s.value(QStringLiteral("lastRepository")).toString();
    if (!last.isEmpty() && m_repos.contains(last) && QDir(last).exists()) {
        openRepository(last);
    } else {
        for (const QString &r : std::as_const(m_repos))
            if (QDir(r).exists()) {
                openRepository(r);
                break;
            }
    }
}

void MainWindow::saveSettings()
{
    QSettings s;
    s.setValue(QStringLiteral("geometry"), saveGeometry());
    s.setValue(QStringLiteral("mainSplitter"), m_mainSplitter->saveState());
    s.setValue(QStringLiteral("historySplitter"), m_historySplitter->saveState());
    s.setValue(QStringLiteral("tab"), m_tabs->currentIndex()); // the repository list is stored when it changes
    s.setValue(QStringLiteral("commitSplitter"), m_commitSplitter->saveState());
    s.setValue(QStringLiteral("lastRepository"), m_repo);
}

void MainWindow::closeEvent(QCloseEvent *e)
{
    saveSettings();
    e->accept();
}

void MainWindow::changeEvent(QEvent *e)
{
    if (e->type() == QEvent::ActivationChange || e->type() == QEvent::WindowStateChange)
        m_frameCheck->start();
    // Like other desktop git clients: refresh when the window regains focus.
    if (e->type() == QEvent::ActivationChange && isActiveWindow() && !m_repo.isEmpty()) {
        const qint64 since = m_lastRefresh.isValid() ? m_lastRefresh.elapsed() : 1500;
        if (since >= 1500)
            refresh();
        else
            refreshSoon(int(1500 - since)); // put off, not left out: something may have changed since
    }
    QMainWindow::changeEvent(e);
}

void MainWindow::updateEnabled()
{
    const bool has = !m_repo.isEmpty();
    for (QAction *a : {m_actUndoCommit, m_actCherryPick, m_actRebase, m_actForcePush, m_actPushTags, m_actRemoveRepo, m_actRepoConfig, m_actOpenRemote, m_actPublishHosted, m_actCreatePR, m_actRefresh, m_actFetch, m_actPull, m_actPush, m_actAddRemote, m_actStash,
                       m_actStashPop, m_actFileManager, m_actTerminal, m_actEditor, m_actStashes, m_actRenameBranch, m_actSquashMerge, m_actSubmodules, m_actApplyPatch, m_actNewBranch, m_actDeleteBranch, m_actMerge,
                       m_actCheckoutRemote})
        a->setEnabled(has);
    m_branchButton->setEnabled(has);
    m_stack->setCurrentIndex(has ? 1 : 0);
    updateCommitButton();
}

void MainWindow::runOp(const QString &label, const QString &workDir, const QStringList &args, std::function<void()> onSuccess)
{
    ++m_opsRunning;
    updateSyncButton();
    m_statusLabel->setText(label + QStringLiteral("…"));
    m_git->run(workDir, args, [this, label, onSuccess](const GitResult &r) {
        --m_opsRunning;
        if (r.ok()) {
            m_statusLabel->setText(label + QStringLiteral(" — ") + tr("done"));
            if (onSuccess)
                onSuccess();
        } else if (const QString text = r.errorText(); text.contains(QLatin1String("CONFLICT"))) {
            // A conflict is a normal stop, not a failure: show where to go on from.
            m_statusLabel->setText(label + QStringLiteral(" — ") + tr("stopped on conflicts"));
            m_tabs->setCurrentIndex(0);
            QMessageBox box(QMessageBox::Information, tr("Conflicts"),
                            tr("%1 stopped because some files conflict.\n\nThey are listed in Changes: double-click one to "
                               "merge it, or right-click it to keep a version, then use the banner above the list "
                               "to continue or abort.").arg(label),
                            QMessageBox::Ok, this);
            box.setTextFormat(Qt::PlainText);
            box.setDetailedText(text);
            box.exec();
        } else {
            m_statusLabel->setText(label + QStringLiteral(" — ") + tr("failed"));
            showError(label, text);
        }
        updateSyncButton();
        refresh();
    }, {}, true);
}

void MainWindow::showError(const QString &title, const QString &text, std::function<void()> retry)
{
    if (text.contains(QLatin1String("Please tell me who you are")) || text.contains(QLatin1String("empty ident name"))) {
        askForIdentity(title, std::move(retry));
        return;
    }
    QMessageBox box(QMessageBox::Warning, title, QString(), QMessageBox::Ok, this);
    setOutputText(box, text); // plain text: git / server output is never rendered as markup
    box.exec();
}

bool MainWindow::editGitConfig(bool global)
{
    if (!global && m_repo.isEmpty())
        return false;
    GitConfigDialog dlg(m_git, global ? GitConfigDialog::Scope::Global : GitConfigDialog::Scope::Local, m_repo, this);
    if (dlg.exec() != QDialog::Accepted)
        return false;
    refresh();
    return true;
}
