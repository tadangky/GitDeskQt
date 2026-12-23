#include "MainWindow.h"

#include "CloneDialog.h"
#include "CommitHeader.h"
#include "ImageDiffView.h"
#include "DiffView.h"
#include "GitConfigDialog.h"
#include "Hosting.h"
#include "HostingDialogs.h"
#include "GitRunner.h"
#include "Icons.h"
#include "Widgets.h"

#include <QAction>
#include <QActionGroup>
#include <QApplication>
#include <QPointer>
#include <QCryptographicHash>
#include <QCheckBox>
#include <QComboBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QClipboard>
#include <QCloseEvent>
#include <QDateTime>
#include <QDesktopServices>
#include <QDir>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QInputDialog>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QLocale>
#include <QMenu>
#include <QMenuBar>
#include <QMessageBox>
#include <QPlainTextEdit>
#include <QProcess>
#include <QProgressBar>
#include <QPushButton>
#include <QRadioButton>
#include <QRegularExpression>
#include <QSet>
#include <QSettings>
#include <QShortcut>
#include <QScrollArea>
#include <QSplitter>
#include <QStackedWidget>
#include <QStandardPaths>
#include <QStatusBar>
#include <QStyleHints>
#include <QTimer>
#include <QTabWidget>
#include <QTemporaryFile>
#include <QToolButton>
#include <QUrl>
#include <QVBoxLayout>
#include <memory>

#ifdef Q_OS_WIN
#  ifndef NOMINMAX
#    define NOMINMAX
#  endif
#  include <windows.h>
#endif

namespace {

constexpr int kRoleIndex = Qt::UserRole; // change index / commit sha / file path
constexpr int kRoleOrig = Qt::UserRole + 1;
constexpr int kRoleFolder = ChangeDelegate::FolderRole;
constexpr int kRoleDepth = ChangeDelegate::DepthRole;
constexpr int kRoleParent = ChangeDelegate::ParentRole;

// Fills a file list either flat, or grouped by folder like an IDE project tree: folders first, then
// files, and chains of folders that hold only one sub-folder shown as one row ("src/main/java").
// makeItem(i) creates the row for paths[i]. Group rows are not selectable; each carries a collapse key
// (kRoleKey), and every row the key of the group it sits under (kRoleParent). `scope` is the
// changelist the rows belong to (empty when changelists are not shown).
void fillFileList(QListWidget *list, const QStringList &paths, bool grouped, const QSet<QString> &collapsed,
                  bool checkableFolders, const std::function<QListWidgetItem *(int)> &makeItem,
                  const QString &scope = QString(), int baseDepth = -1, bool hiddenBase = false)
{
    const QString scopeKey = scope.isEmpty() ? QString() : QStringLiteral("\x01%1\x01").arg(scope);
    auto tag = [&](QListWidgetItem *item) {
        if (!scope.isEmpty())
            item->setData(ChangeDelegate::ListRole, scope);
    };
    if (!grouped) {
        for (int i = 0; i < paths.size(); ++i) {
            QListWidgetItem *item = makeItem(i);
            tag(item);
            if (baseDepth >= 0) {
                item->setData(kRoleDepth, baseDepth + 1);
                item->setData(kRoleParent, scopeKey);
            }
            list->addItem(item);
            item->setHidden(hiddenBase);
        }
        return;
    }
    struct Node
    {
        QMap<QString, Node> dirs;
        QVector<int> files;
        int total = 0;
    };
    Node root;
    for (int i = 0; i < paths.size(); ++i) {
        QStringList parts = paths[i].split(QLatin1Char('/'), Qt::SkipEmptyParts);
        if (!parts.isEmpty())
            parts.removeLast();
        Node *n = &root;
        ++n->total;
        for (const QString &part : std::as_const(parts)) {
            n = &n->dirs[part];
            ++n->total;
        }
        n->files.append(i);
    }
    std::function<void(Node &)> sortFiles = [&](Node &n) {
        std::sort(n.files.begin(), n.files.end(),
                  [&](int a, int b) { return paths[a].compare(paths[b], Qt::CaseInsensitive) < 0; });
        for (Node &d : n.dirs)
            sortFiles(d);
    };
    sortFiles(root);
    std::function<void(const Node &, const QString &, int, bool)> emitNode = [&](const Node &node, const QString &prefix,
                                                                                    int depth, bool hidden) {
        const QString parentKey = prefix.isEmpty() ? scopeKey : scopeKey + prefix;
        for (auto it = node.dirs.cbegin(); it != node.dirs.cend(); ++it) {
            QString name = it.key();
            const Node *child = &it.value();
            while (child->files.isEmpty() && child->dirs.size() == 1) { // compact single-child chains
                name += QLatin1Char('/') + child->dirs.firstKey();
                child = &child->dirs.first();
            }
            const QString path = prefix.isEmpty() ? name : prefix + QLatin1Char('/') + name;
            const QString key = scopeKey + path;
            const bool isCollapsed = collapsed.contains(key);
            auto *row = new QListWidgetItem(name);
            row->setData(kRoleIndex, -1);
            row->setData(kRoleFolder, path);
            row->setData(ChangeDelegate::KeyRole, key);
            row->setData(kRoleDepth, depth);
            row->setData(kRoleParent, parentKey);
            row->setData(ChangeDelegate::CountRole, child->total);
            row->setData(ChangeDelegate::CollapsedRole, isCollapsed);
            row->setToolTip(path + QLatin1Char('/'));
            row->setFlags(Qt::ItemIsEnabled | (checkableFolders ? Qt::ItemIsUserCheckable : Qt::NoItemFlags));
            if (checkableFolders)
                row->setCheckState(Qt::Checked);
            tag(row);
            list->addItem(row);
            row->setHidden(hidden);
            emitNode(*child, path, depth + 1, hidden || isCollapsed);
        }
        for (int i : node.files) {
            QListWidgetItem *item = makeItem(i);
            item->setData(kRoleDepth, depth);
            item->setData(kRoleParent, parentKey);
            tag(item);
            list->addItem(item);
            item->setHidden(hidden);
        }
    };
    emitNode(root, QString(), baseDepth + 1, hiddenBase);
}

// Hides the rows below collapsed groups and updates the arrows, without rebuilding the list.
void applyCollapsed(QListWidget *list, const QSet<QString> &collapsed)
{
    auto under = [&](const QString &parent) {
        for (const QString &f : collapsed) {
            if (parent == f || parent.startsWith(f + QLatin1Char('/')))
                return true;
            if (f.endsWith(QChar(1)) && parent.startsWith(f)) // a collapsed changelist hides all of it
                return true;
        }
        return false;
    };
    for (int i = 0; i < list->count(); ++i) {
        QListWidgetItem *it = list->item(i);
        if (!it->data(kRoleDepth).isValid())
            continue;
        if (it->data(ChangeDelegate::ListHeaderRole).toString().isEmpty())
            it->setHidden(under(it->data(kRoleParent).toString()));
        const QString key = it->data(ChangeDelegate::KeyRole).toString();
        if (!key.isEmpty())
            it->setData(ChangeDelegate::CollapsedRole, collapsed.contains(key));
    }
}
constexpr qint64 kMaxUntrackedPreview = 2 * 1024 * 1024;

QString displayPath(const FileChange &c)
{
    if (!c.origPath.isEmpty())
        return c.origPath + QStringLiteral("  \u2192  ") + c.path;
    return c.path;
}

QString untrackedAsDiff(const QString &absPath, const QString &relPath)
{
    QFile f(absPath);
    if (!f.open(QIODevice::ReadOnly))
        return QObject::tr("new file: %1\n\n(cannot read file)").arg(relPath);
    if (f.size() > kMaxUntrackedPreview)
        return QObject::tr("new file: %1\n\n(file too large to preview: %2 KB)").arg(relPath).arg(f.size() / 1024);
    const QByteArray data = f.readAll();
    if (data.left(8000).contains('\0'))
        return QObject::tr("new file: %1\n\nBinary file").arg(relPath);
    QString text = QString::fromUtf8(data);
    text.replace(QStringLiteral("\r\n"), QStringLiteral("\n"));
    QStringList lines = text.split(QLatin1Char('\n'));
    if (!lines.isEmpty() && lines.last().isEmpty())
        lines.removeLast();
    QString out = QStringLiteral("new file: %1\n@@ -0,0 +1,%2 @@\n").arg(relPath).arg(lines.size());
    out.reserve(out.size() + text.size() + lines.size() + 16);
    for (const QString &l : lines) {
        out += QLatin1Char('+');
        out += l;
        out += QLatin1Char('\n');
    }
    return out;
}

// Names that git would parse as an option ("--upload-pack=…"). Ref names from a remote are untrusted.
bool optionLike(const QString &name)
{
    return name.startsWith(QLatin1Char('-'));
}

// Shows a conflicted file as a diff: the "ours" side of each conflict as removed (red) lines,
// the "theirs" side as added (green) lines, so the split view puts the two versions side by side.
QString conflictAsDiff(const QString &absPath, const QString &relPath, bool rebase)
{
    QFile f(absPath);
    if (!f.exists())
        return QObject::tr("diff --cc %1\n\n(the file was deleted on one side; right-click it to choose a version)").arg(relPath);
    if (!f.open(QIODevice::ReadOnly))
        return QObject::tr("diff --cc %1\n\n(cannot read file)").arg(relPath);
    if (f.size() > kMaxUntrackedPreview)
        return QObject::tr("diff --cc %1\n\n(file too large to preview)").arg(relPath);
    QString text = QString::fromUtf8(f.readAll());
    text.replace(QStringLiteral("\r\n"), QStringLiteral("\n"));
    QStringList lines = text.split(QLatin1Char('\n'));
    if (!lines.isEmpty() && lines.last().isEmpty())
        lines.removeLast();
    enum { Normal, Ours, Base, Theirs } state = Normal;
    QString body;
    int oldCount = 0, newCount = 0;
    for (const QString &l : std::as_const(lines)) {
        QChar prefix = QLatin1Char(' ');
        if (l.startsWith(QLatin1String("<<<<<<<"))) {
            state = Ours;
        } else if (l.startsWith(QLatin1String("|||||||")) && state == Ours) {
            state = Base;
        } else if (l.startsWith(QLatin1String("=======")) && state != Normal) {
            state = Theirs;
        } else if (l.startsWith(QLatin1String(">>>>>>>")) && state == Theirs) {
            state = Normal;
        } else if (state == Ours) {
            prefix = QLatin1Char('-');
        } else if (state == Theirs) {
            prefix = QLatin1Char('+');
        }
        if (prefix != QLatin1Char('+'))
            ++oldCount;
        if (prefix != QLatin1Char('-'))
            ++newCount;
        body += prefix + l + QLatin1Char('\n');
    }
    const QString legend = rebase ? QObject::tr("red = upstream (ours), green = commit being applied (theirs)")
                                  : QObject::tr("red = current branch (ours), green = incoming (theirs)");
    return QStringLiteral("diff --cc %1\n@@ -1,%2 +1,%3 @@ conflict: %4\n").arg(relPath).arg(oldCount).arg(newCount).arg(legend) + body;
}

QString fileManagerName()
{
#if defined(Q_OS_WIN)
    return QObject::tr("Show in Explorer");
#elif defined(Q_OS_MACOS)
    return QObject::tr("Show in Finder");
#else
    return QObject::tr("Open in file manager");
#endif
}

} // namespace

// ───────────────────────────────── setup ─────────────────────────────────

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
}

MainWindow::MainWindow(const QString &initialRepo, bool restoreLast, QWidget *parent)
    : QMainWindow(parent)
    , m_git(new GitRunner(this))
{
    allWindows().removeAll(nullptr);
    allWindows().append(this);
    if (allWindows().size() == 1) // the theme is application-wide: apply it once
        Theme::apply(static_cast<Theme::Mode>(QSettings().value(QStringLiteral("theme"), 0).toInt()));
    GitRunner::setCredentialHosts(AccountStore::instance().hosts());
    connect(&AccountStore::instance(), &AccountStore::changed, this,
            [] { GitRunner::setCredentialHosts(AccountStore::instance().hosts()); });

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
    m_actRefresh = make(tr("Refresh"), QKeySequence(Qt::Key_F5), [this] { refresh(); });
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
    repo->addAction(m_actPushTags);
    repo->addAction(m_actAddRemote);
    repo->addSeparator();
    repo->addAction(m_actStash);
    repo->addAction(m_actStashPop);
    repo->addAction(m_actStashes);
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
    connect(m_branchPopup, &PopupList::activated, this, &MainWindow::switchBranch);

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
        if (i >= 0 && i < m_changes.size())
            openFile(absPath(m_changes[i].path));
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
        hv->addWidget(m_historyList, 1);
        m_historySplitter->addWidget(pane);
    }
    m_historySplitter->addWidget(filesPane);
    m_historySplitter->setStretchFactor(0, 3);
    m_historySplitter->setStretchFactor(1, 2);

    connect(m_historyList, &QListWidget::itemSelectionChanged, this, &MainWindow::onCommitSelected);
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

QIcon MainWindow::statusIcon(const FileChange &c) const
{
    const ThemeColors &t = Theme::colors();
    if (c.isConflicted())
        return Icons::status(QLatin1Char('!'), t.warning);
    if (c.isNew())
        return Icons::status(QLatin1Char('+'), t.success);
    if (c.isDeleted())
        return Icons::status(QChar(0x2212), t.danger);
    if (c.isRenamed())
        return Icons::status(QChar(0x2192), t.info);
    return Icons::status(QChar(0x2022), t.warning);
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
    // Like other desktop git clients: refresh when the window regains focus.
    if (e->type() == QEvent::ActivationChange && isActiveWindow() && !m_repo.isEmpty()
        && (!m_lastRefresh.isValid() || m_lastRefresh.elapsed() > 1500)) {
        refresh();
    }
    QMainWindow::changeEvent(e);
}

void MainWindow::updateEnabled()
{
    const bool has = !m_repo.isEmpty();
    for (QAction *a : {m_actUndoCommit, m_actCherryPick, m_actRebase, m_actForcePush, m_actPushTags, m_actRemoveRepo, m_actRepoConfig, m_actOpenRemote, m_actPublishHosted, m_actCreatePR, m_actRefresh, m_actFetch, m_actPull, m_actPush, m_actAddRemote, m_actStash,
                       m_actStashPop, m_actFileManager, m_actTerminal, m_actEditor, m_actStashes, m_actRenameBranch, m_actSquashMerge, m_actSubmodules, m_actNewBranch, m_actDeleteBranch, m_actMerge,
                       m_actCheckoutRemote})
        a->setEnabled(has);
    m_branchButton->setEnabled(has);
    m_stack->setCurrentIndex(has ? 1 : 0);
    updateCommitButton();
}

// ───────────────────────────── repositories ─────────────────────────────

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

// Diffs that are better told in words: a Git LFS pointer file, or a submodule that moved.
QString MainWindow::describeSpecialDiff(const QString &raw)
{
    static const QRegularExpression lfsOid(QStringLiteral("^([+-])oid sha256:([0-9a-f]{64})$"), QRegularExpression::MultilineOption);
    static const QRegularExpression lfsSize(QStringLiteral("^([+-])size (\\d+)$"), QRegularExpression::MultilineOption);
    if (raw.contains(QLatin1String("version https://git-lfs.github.com/spec/v1"))) {
        QString before, after;
        for (auto it = lfsSize.globalMatch(raw); it.hasNext();) {
            const auto m = it.next();
            (m.captured(1) == QLatin1String("-") ? before : after) = QLocale().formattedDataSize(m.captured(2).toLongLong());
        }
        if (before.isEmpty() && after.isEmpty() && !lfsOid.match(raw).hasMatch())
            return QString();
        QString text = tr("This file is stored with Git LFS.");
        if (!before.isEmpty() && !after.isEmpty())
            text += QLatin1Char('\n') + tr("Size: %1 → %2").arg(before, after);
        else if (!after.isEmpty())
            text += QLatin1Char('\n') + tr("Added, %1").arg(after);
        else if (!before.isEmpty())
            text += QLatin1Char('\n') + tr("Deleted, was %1").arg(before);
        return text;
    }
    if (raw.startsWith(QLatin1String("Submodule ")))
        return tr("Submodule") + QStringLiteral("\n\n") + raw.trimmed();
    return QString();
}

// ──────────────────────────────── refresh ────────────────────────────────

void MainWindow::refresh()
{
    if (m_repo.isEmpty())
        return;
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

    m_git->run(repo, {QStringLiteral("symbolic-ref"), QStringLiteral("--short"), QStringLiteral("-q"), QStringLiteral("HEAD")},
               [this, alive, repo](const GitResult &r) {
                   if (!alive())
                       return;
                   m_branch = r.ok() ? r.outText().trimmed() : QString();
                   m_git->run(repo, {QStringLiteral("for-each-ref"), QStringLiteral("--format=%(refname:short)"), QStringLiteral("refs/heads")},
                              [this, alive](const GitResult &r2) {
                                  if (alive())
                                      applyBranches(r2.ok() ? r2.out : QByteArray());
                              });
               });

    m_git->run(repo, {QStringLiteral("rev-parse"), QStringLiteral("--absolute-git-dir")}, [this, alive](const GitResult &r) {
        if (!alive())
            return;
        m_gitDir = r.ok() ? r.outText().trimmed() : QString();
        detectOperation();
        updateSyncButton();
    });

    m_git->run(repo, {QStringLiteral("rev-parse"), QStringLiteral("--verify"), QStringLiteral("-q"), QStringLiteral("HEAD")},
               [this, alive](const GitResult &r) {
                   if (!alive())
                       return;
                   m_hasHead = r.ok();
                   updateSyncButton();
                   loadHistory();
               });

    m_git->run(repo, {QStringLiteral("remote")}, [this, alive](const GitResult &r) {
        if (!alive())
            return;
        m_remotes = r.outText().split(QLatin1Char('\n'), Qt::SkipEmptyParts);
        for (QString &x : m_remotes)
            x = x.trimmed();
        updateSyncButton();
    });

    m_git->run(repo, {QStringLiteral("rev-list"), QStringLiteral("--left-right"), QStringLiteral("--count"), QStringLiteral("HEAD...@{upstream}")},
               [this, alive](const GitResult &r) {
                   if (!alive())
                       return;
                   m_hasUpstream = r.ok();
                   m_ahead = m_behind = 0;
                   if (r.ok()) {
                       const QStringList p = r.outText().simplified().split(QLatin1Char(' '));
                       m_ahead = p.value(0).toInt();
                       m_behind = p.value(1).toInt();
                   }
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

void MainWindow::populateChanges(const QString &selected)
{
    QSignalBlocker block(m_changesList);
    m_changesList->clear();
    QListWidgetItem *toSelect = nullptr;
    auto makeFor = [&](const QVector<int> &indexes) {
        return [&, indexes](int k) {
            const FileChange &c = m_changes[indexes[k]];
            auto *item = new QListWidgetItem(statusIcon(c), displayPath(c));
            item->setData(kRoleIndex, indexes[k]);
            item->setData(ChangeDelegate::PathRole, c.path);
            item->setFlags(item->flags() | Qt::ItemIsUserCheckable | Qt::ItemIsDragEnabled);
            item->setToolTip(QStringLiteral("%1%2  %3").arg(QLatin1Char(c.x), QLatin1Char(c.y), displayPath(c)));
            if (c.path == selected)
                toSelect = item;
            return item;
        };
    };
    if (m_changelists.size() <= 1) {
        QStringList paths;
        QVector<int> all;
        for (int i = 0; i < m_changes.size(); ++i) {
            paths << m_changes[i].path;
            all << i;
        }
        fillFileList(m_changesList, paths, m_groupByFolder, m_collapsedChanges, true, makeFor(all));
    } else {
        for (const QString &list : std::as_const(m_changelists)) {
            QStringList paths;
            QVector<int> indexes;
            for (int i = 0; i < m_changes.size(); ++i)
                if (listOf(m_changes[i].path) == list) {
                    paths << m_changes[i].path;
                    indexes << i;
                }
            const QString key = QStringLiteral("\x01%1\x01").arg(list);
            const bool collapsed = m_collapsedChanges.contains(key);
            auto *header = new QListWidgetItem(list);
            header->setData(kRoleIndex, -1);
            header->setData(ChangeDelegate::KeyRole, key);
            header->setData(ChangeDelegate::ListHeaderRole, list);
            header->setData(ChangeDelegate::ListRole, list);
            header->setData(ChangeDelegate::ActiveRole, list == m_activeList);
            header->setData(ChangeDelegate::CountRole, int(paths.size()));
            header->setData(ChangeDelegate::CollapsedRole, collapsed);
            header->setData(kRoleDepth, 0);
            header->setData(kRoleParent, QString());
            header->setToolTip(tr("Changelist \"%1\": drop files here to move them. Right-click for options.").arg(list));
            header->setFlags(Qt::ItemIsEnabled | Qt::ItemIsUserCheckable);
            header->setCheckState(Qt::Checked);
            m_changesList->addItem(header);
            fillFileList(m_changesList, paths, m_groupByFolder, m_collapsedChanges, true, makeFor(indexes), list, 0, collapsed);
        }
    }
    if (!toSelect && selected.isEmpty()) {
        for (int i = 0; i < m_changesList->count() && !toSelect; ++i) // show a diff right away
            if (m_changesList->item(i)->data(kRoleIndex).toInt() >= 0 && !m_changesList->item(i)->isHidden())
                toSelect = m_changesList->item(i);
    }
    if (toSelect)
        m_changesList->setCurrentItem(toSelect);
    block.unblock();
    syncCheckStates();
}

// Sets every row's checkbox from m_excluded / m_partial; a folder or changelist row is checked,
// unchecked or partial from the files below it.
void MainWindow::syncCheckStates()
{
    QSignalBlocker block(m_changesList);
    const bool lists = m_changelists.size() > 1;
    QHash<QString, QPair<int, int>> groupCounts; // group key -> (fully checked, total)
    QSet<QString> partialGroups;
    for (const FileChange &c : std::as_const(m_changes)) {
        const bool out = m_excluded.contains(c.path);
        const bool part = !out && m_partial.contains(c.path);
        const QString scope = lists ? QStringLiteral("\x01%1\x01").arg(listOf(c.path)) : QString();
        auto count = [&](const QString &key) {
            auto &cnt = groupCounts[key];
            cnt.second++;
            if (!out && !part)
                cnt.first++;
            if (part)
                partialGroups.insert(key);
        };
        if (lists)
            count(scope);
        QString dir = c.path;
        for (qsizetype s = dir.lastIndexOf(QLatin1Char('/')); s > 0; s = dir.lastIndexOf(QLatin1Char('/'))) {
            dir.truncate(s);
            count(scope + dir);
        }
    }
    for (int i = 0; i < m_changesList->count(); ++i) {
        QListWidgetItem *it = m_changesList->item(i);
        const QString key = it->data(ChangeDelegate::KeyRole).toString();
        if (!key.isEmpty()) {
            const auto cnt = groupCounts.value(key);
            const bool part = partialGroups.contains(key);
            it->setCheckState(cnt.second > 0 && cnt.first == cnt.second && !part ? Qt::Checked
                              : cnt.first == 0 && !part                       ? Qt::Unchecked
                                                                              : Qt::PartiallyChecked);
            continue;
        }
        const int idx = it->data(kRoleIndex).toInt();
        if (idx < 0 || idx >= m_changes.size())
            continue;
        const QString &p = m_changes[idx].path;
        it->setCheckState(m_excluded.contains(p) ? Qt::Unchecked : m_partial.contains(p) ? Qt::PartiallyChecked : Qt::Checked);
    }
    m_changesList->viewport()->update();
}

QString MainWindow::listOf(const QString &path) const
{
    return m_fileList.value(path, m_changelists.value(0));
}

static QString changelistSettingsKey(const QString &repo)
{
    QString norm = QDir::cleanPath(repo);
#ifdef Q_OS_WIN
    norm = norm.toLower();
#endif
    return QStringLiteral("changelists/")
           + QString::fromLatin1(QCryptographicHash::hash(norm.toUtf8(), QCryptographicHash::Sha1).toHex());
}

void MainWindow::loadChangelists()
{
    m_changelists = QStringList{tr("Changes")};
    m_activeList = m_changelists.first();
    m_fileList.clear();
    if (m_repo.isEmpty())
        return;
    const QVariantMap map = QSettings().value(changelistSettingsKey(m_repo)).toMap();
    const QStringList lists = map.value(QStringLiteral("lists")).toStringList();
    if (!lists.isEmpty())
        m_changelists = lists;
    m_activeList = map.value(QStringLiteral("active")).toString();
    if (!m_changelists.contains(m_activeList))
        m_activeList = m_changelists.first();
    const QVariantMap files = map.value(QStringLiteral("files")).toMap();
    for (auto it = files.cbegin(); it != files.cend(); ++it)
        if (m_changelists.contains(it.value().toString()))
            m_fileList.insert(it.key(), it.value().toString());
}

void MainWindow::saveChangelists()
{
    if (m_repo.isEmpty())
        return;
    QSettings s;
    const QString key = changelistSettingsKey(m_repo);
    if (m_changelists.size() <= 1) {
        s.remove(key);
        return;
    }
    QVariantMap files; // every file is recorded, so changing the active list never moves existing ones
    for (auto it = m_fileList.cbegin(); it != m_fileList.cend(); ++it)
        files.insert(it.key(), it.value());
    s.setValue(key, QVariantMap{{QStringLiteral("lists"), m_changelists},
                                {QStringLiteral("active"), m_activeList},
                                {QStringLiteral("files"), files}});
}

void MainWindow::moveToChangelist(const QStringList &paths, const QString &list)
{
    if (!m_changelists.contains(list))
        return;
    for (const QString &p : paths)
        m_fileList.insert(p, list);
    saveChangelists();
    QString selected;
    if (const int i = currentChangeIndex(); i >= 0)
        selected = m_changes[i].path;
    populateChanges(selected);
}

void MainWindow::newChangelist(const QStringList &paths)
{
    bool ok = false;
    const QString name = QInputDialog::getText(this, tr("New changelist"), tr("Name:"), QLineEdit::Normal, QString(), &ok).trimmed();
    if (!ok || name.isEmpty())
        return;
    if (m_changelists.contains(name)) {
        showError(tr("New changelist"), tr("A changelist named \"%1\" already exists.").arg(name));
        return;
    }
    if (m_changelists.size() == 1) // the files changed so far stay in the default list
        for (const FileChange &c : std::as_const(m_changes))
            m_fileList.insert(c.path, m_changelists.first());
    m_changelists << name;
    moveToChangelist(paths, name); // also saves and redraws
}

void MainWindow::changelistMenu(const QString &list, const QPoint &globalPos)
{
    QStringList paths;
    for (const FileChange &c : std::as_const(m_changes))
        if (listOf(c.path) == list)
            paths << c.path;
    const bool isDefault = list == m_changelists.first();
    QMenu menu(this);
    QAction *active = menu.addAction(tr("Set as active changelist"), this, [this, list] {
        m_activeList = list;
        saveChangelists();
        populateChanges(QString());
    });
    active->setEnabled(list != m_activeList);
    active->setToolTip(tr("New changes are added to the active changelist"));
    menu.addAction(tr("Commit only this changelist"), this, [this, list] {
        for (const FileChange &c : std::as_const(m_changes)) {
            if (listOf(c.path) == list) {
                m_excluded.remove(c.path);
            } else {
                m_excluded.insert(c.path);
                m_partial.remove(c.path);
            }
        }
        syncCheckStates();
        updateSelectAll();
        updateCommitButton();
        if (m_summary->text().trimmed().isEmpty() && list != m_changelists.first())
            m_summary->setText(list); // like an IDE: the changelist name as the commit summary
        m_summary->setFocus();
    })->setEnabled(!paths.isEmpty());
    menu.addSeparator();
    menu.addAction(tr("New changelist…"), this, [this] { newChangelist({}); });
    menu.addAction(tr("Rename…"), this, [this, list] {
        bool ok = false;
        const QString name = QInputDialog::getText(this, tr("Rename changelist"), tr("Name:"), QLineEdit::Normal, list, &ok).trimmed();
        if (!ok || name.isEmpty() || name == list)
            return;
        if (m_changelists.contains(name)) {
            showError(tr("Rename changelist"), tr("A changelist named \"%1\" already exists.").arg(name));
            return;
        }
        m_changelists[m_changelists.indexOf(list)] = name;
        for (auto it = m_fileList.begin(); it != m_fileList.end(); ++it)
            if (it.value() == list)
                it.value() = name;
        if (m_activeList == list)
            m_activeList = name;
        saveChangelists();
        populateChanges(QString());
    });
    menu.addAction(tr("Delete (files go back to \"%1\")").arg(m_changelists.first()), this, [this, list] {
        m_changelists.removeAll(list);
        for (auto it = m_fileList.begin(); it != m_fileList.end();)
            it = it.value() == list ? m_fileList.erase(it) : std::next(it);
        if (m_activeList == list)
            m_activeList = m_changelists.first();
        saveChangelists();
        populateChanges(QString());
    })->setEnabled(!isDefault);
    menu.exec(globalPos);
}

void MainWindow::setGroupByFolder(bool on)
{
    if (m_groupByFolder == on)
        return;
    m_groupByFolder = on;
    QSettings().setValue(QStringLiteral("groupByFolder"), on);
    QString selected;
    if (const int i = currentChangeIndex(); i >= 0)
        selected = m_changes[i].path;
    populateChanges(selected);
    populateCommitFiles();
}

void MainWindow::populateCommitFiles()
{
    QString selected;
    if (const auto sel = m_commitFiles->selectedItems(); !sel.isEmpty())
        selected = sel.first()->data(kRoleIndex).toString();
    QSignalBlocker block(m_commitFiles);
    m_commitFiles->clear();
    QStringList paths;
    for (const FileChange &c : std::as_const(m_commitFileChanges))
        paths << c.path;
    QListWidgetItem *toSelect = nullptr;
    fillFileList(m_commitFiles, paths, m_groupByFolder, m_collapsedCommit, false, [&](int i) {
        const FileChange &c = m_commitFileChanges[i];
        auto *item = new QListWidgetItem(statusIcon(c), displayPath(c));
        item->setData(kRoleIndex, c.path);
        item->setData(kRoleOrig, c.origPath);
        item->setData(Qt::UserRole + 2, QChar::fromLatin1(c.x));
        item->setToolTip(displayPath(c));
        if (!selected.isEmpty() && c.path == selected)
            toSelect = item;
        return item;
    });
    if (toSelect)
        m_commitFiles->setCurrentItem(toSelect);
    const int n = int(m_commitFileChanges.size());
    m_commitFilesLabel->setText(n == 0 ? QString() : n == 1 ? tr("1 file changed") : tr("%1 files changed").arg(n));
}

void MainWindow::applyBranches(const QByteArray &raw)
{
    m_localBranches = QString::fromUtf8(raw).split(QLatin1Char('\n'), Qt::SkipEmptyParts);
    for (QString &b : m_localBranches)
        b = b.trimmed();
    m_branchButton->setTitle(m_branch.isEmpty() ? tr("(detached HEAD)") : m_branch);
    updateCommitButton();
    updateSyncButton();
}

void MainWindow::loadHistory()
{
    if (!m_hasHead) {
        m_commits.clear();
        m_historyKey.clear();
        m_historyList->clear();
        m_commitFiles->clear();
        return;
    }
    const int gen = m_refreshGen;
    const QString repo = m_repo;
    m_git->run(repo, {QStringLiteral("log"), QStringLiteral("-n"), QStringLiteral("500"),
                      QStringLiteral("--format=%H%x1f%h%x1f%an%x1f%ae%x1f%aI%x1f%s%x1f%D%x1e")},
               [this, gen, repo](const GitResult &r) {
                   if (gen != m_refreshGen || repo != m_repo)
                       return;
                   applyHistory(r.ok() ? r.out : QByteArray());
               });
}

void MainWindow::applyHistory(const QByteArray &raw)
{
    QVector<CommitInfo> commits = GitParse::log(raw);
    // Includes decorations, so a new tag or a moved branch also refreshes the list.
    const QString key = commits.isEmpty() ? QString() : QString::number(qHash(raw)) + QLatin1Char(':') + QString::number(raw.size());
    if (key == m_historyKey) {
        m_commitHeader->updateTimes(); // same commits, but time has passed
        return;
    }
    m_historyKey = key;
    m_commits = std::move(commits);

    QSignalBlocker block(m_historyList);
    m_historyList->clear();
    QListWidgetItem *toSelect = nullptr;
    for (const CommitInfo &c : std::as_const(m_commits)) {
        auto *item = new QListWidgetItem(c.subject);
        item->setData(CommitDelegate::ShaRole, c.sha);
        item->setData(CommitDelegate::AuthorRole, c.author);
        item->setData(CommitDelegate::DateRole, c.date);
        item->setData(CommitDelegate::TimeRole, GitParse::dateTime(c.date));
        item->setData(CommitDelegate::ShortShaRole, c.shortSha);
        item->setData(CommitDelegate::RefsRole, c.refs);
        item->setToolTip(QStringLiteral("%1\n%2 <%3>\n%4").arg(c.sha, c.author, c.email, c.date));
        m_historyList->addItem(item);
        if (c.sha == m_selectedCommit)
            toSelect = item;
    }
    if (!toSelect && m_historyList->count() > 0)
        toSelect = m_historyList->item(0);
    if (toSelect)
        m_historyList->setCurrentItem(toSelect);
    applyHistoryFilter();
    block.unblock();
    if (m_tabs->currentIndex() == 1)
        onCommitSelected(); // selection was set with signals blocked
}

// ──────────────────────────────── changes ────────────────────────────────

int MainWindow::currentChangeIndex() const
{
    const auto sel = m_changesList->selectedItems();
    if (sel.size() != 1)
        return -1;
    const int i = sel.first()->data(kRoleIndex).toInt();
    return (i >= 0 && i < m_changes.size()) ? i : -1;
}

QString MainWindow::absPath(const QString &relPath) const
{
    return QDir(m_repo).absoluteFilePath(relPath);
}

void MainWindow::showChangeDiff(int index, bool keepScroll)
{
    if (m_tabs->currentIndex() != 0)
        return;
    const quint64 token = ++m_diffToken;
    auto noPicking = [this] {
        m_diffPath.clear();
        m_diffRaw.clear();
        m_diff->setLineSelectable(false);
        m_diff->setDiscardable(false);
        m_diff->setExcludedLines({});
    };
    if (index < 0) {
        noPicking();
        const int n = static_cast<int>(m_changesList->selectedItems().size());
        m_diff->setMessage(m_changes.isEmpty() ? tr("No local changes\n\nEverything is committed. Edit files and they will show up here.")
                           : n > 1             ? tr("%1 files selected").arg(n)
                                               : tr("Select a file to see its changes"));
        return;
    }
    const FileChange c = m_changes[index];
    if (!c.isConflicted() && ImageDiffView::isImagePath(c.path)) {
        noPicking();
        const QString oldPath = c.origPath.isEmpty() ? c.path : c.origPath;
        const QString before = (m_hasHead && !c.isUntracked()) ? QStringLiteral("HEAD:") + oldPath : QString();
        const QString file = absPath(c.path);
        showImageDiff(before, QString(), QFileInfo::exists(file) ? file : QString(), c.path, token);
        return;
    }
    if (c.isConflicted() || c.isUntracked())
        noPicking();
    if (c.isConflicted()) {
        m_diff->setDiff(conflictAsDiff(absPath(c.path), c.path, m_operation == Operation::Rebase), keepScroll);
        return;
    }
    if (c.isUntracked()) {
        m_diff->setDiff(untrackedAsDiff(absPath(c.path), c.path), keepScroll);
        return;
    }
    // Hidden whitespace: the diff no longer matches the file, so lines cannot be picked or discarded.
    const bool whitespaceHidden = DiffView::ignoreWhitespace();
    QStringList args{QStringLiteral("diff"), QStringLiteral("--no-color"), QStringLiteral("--no-ext-diff"),
                     QStringLiteral("-M"), QStringLiteral("--submodule=log")};
    args << DiffView::gitDiffOptions();
    if (m_hasHead)
        args << QStringLiteral("HEAD");
    else
        args << QStringLiteral("--cached");
    args << QStringLiteral("--");
    if (!c.origPath.isEmpty())
        args << c.origPath;
    args << c.path;

    const QString repo = m_repo;
    m_git->run(repo, args, [this, token, c, keepScroll, repo, noPicking, whitespaceHidden](const GitResult &r) {
        if (token != m_diffToken || repo != m_repo)
            return;
        if (r.ok() && !r.out.isEmpty() && whitespaceHidden) {
            noPicking();
            m_diff->setDiff(r.outText(), keepScroll);
            return;
        }
        if (r.ok() && !r.out.isEmpty()) {
            const QString raw = r.outText();
            m_diffPath = c.path;
            m_diffRaw = raw;
            if (auto it = m_partial.find(c.path); it != m_partial.end() && it->diff != raw) {
                m_partial.erase(it); // the file changed: old line indexes no longer apply
                refreshCheckState(c.path);
                m_statusLabel->setText(tr("%1 changed, so its line selection was reset.").arg(c.path));
            }
            if (const QString special = describeSpecialDiff(raw); !special.isEmpty()) {
                noPicking();
                m_diff->setMessage(special);
                return;
            }
            m_diff->setDiff(raw, keepScroll);
            m_diff->setExcludedLines(m_partial.value(c.path).excluded);
            m_diff->setLineSelectable(canPickLines(c));
            m_diff->setDiscardable(canPickLines(c));
            return;
        }
        noPicking();
        if (QFileInfo::exists(absPath(c.path)) && (c.isNew() || !r.ok())) {
            m_diff->setDiff(untrackedAsDiff(absPath(c.path), c.path), keepScroll);
        } else if (!r.ok()) {
            m_diff->setMessage(r.errorText());
        } else {
            m_diff->setMessage(whitespaceHidden ? tr("Only whitespace changed\n\nTurn off \"Hide whitespace changes\" in Options to see it.")
                                                : tr("No content changes (mode or line-ending change only)"));
        }
    });
}

// Loads both versions of an image and shows them as pictures. A version is given as a git object
// spec ("rev:path"), or for the working tree as a file on disk; an empty spec means it does not exist.
void MainWindow::showImageDiff(const QString &beforeSpec, const QString &afterSpec, const QString &afterFile,
                               const QString &path, quint64 token)
{
    constexpr qint64 kMaxImageBytes = 64 * 1024 * 1024;
    const QString repo = m_repo;
    auto show = [this, token, repo, path, afterSpec, afterFile](const ImageVersion &before) {
        if (token != m_diffToken || repo != m_repo)
            return;
        if (!afterFile.isEmpty()) {
            QFile f(afterFile);
            ImageVersion after;
            if (f.size() > kMaxImageBytes) {
                m_diff->setMessage(tr("%1\n\nImage too large to preview").arg(path));
                return;
            }
            if (f.open(QIODevice::ReadOnly))
                after = ImageVersion::decode(f.readAll(), path);
            m_diff->setImages(before, after);
            return;
        }
        if (afterSpec.isEmpty()) {
            m_diff->setImages(before, ImageVersion());
            return;
        }
        m_git->run(repo, {QStringLiteral("cat-file"), QStringLiteral("blob"), afterSpec},
                   [this, token, repo, path, before](const GitResult &r) {
                       if (token != m_diffToken || repo != m_repo)
                           return;
                       m_diff->setImages(before, r.ok() ? ImageVersion::decode(r.out, path) : ImageVersion());
                   });
    };
    if (beforeSpec.isEmpty()) {
        show(ImageVersion());
        return;
    }
    // Fails for a file that did not exist there (new file, root commit): then there is no "before".
    m_git->run(repo, {QStringLiteral("cat-file"), QStringLiteral("blob"), beforeSpec}, [path, show](const GitResult &r) {
        show(r.ok() ? ImageVersion::decode(r.out, path) : ImageVersion());
    });
}

void MainWindow::onChangeItemChanged(QListWidgetItem *item)
{
    if (!item->data(ChangeDelegate::KeyRole).toString().isEmpty()) {
        // A folder's or changelist's checkbox (un)checks every file below it.
        const bool on = item->checkState() == Qt::Checked;
        const QString folder = item->data(kRoleFolder).toString();
        const QString prefix = folder.isEmpty() ? QString() : folder + QLatin1Char('/');
        const QString list = item->data(ChangeDelegate::ListRole).toString();
        for (const FileChange &c : std::as_const(m_changes)) {
            if (!c.path.startsWith(prefix) || (!list.isEmpty() && listOf(c.path) != list))
                continue;
            if (on)
                m_excluded.remove(c.path);
            else
                m_excluded.insert(c.path);
            m_partial.remove(c.path);
            if (c.path == m_diffPath) {
                m_diff->setExcludedLines({});
                m_diff->setLineSelectable(canPickLines(c));
            }
        }
        syncCheckStates();
        updateSelectAll();
        updateCommitButton();
        return;
    }
    const int i = item->data(kRoleIndex).toInt();
    if (i < 0 || i >= m_changes.size())
        return;
    const bool checked = item->checkState() == Qt::Checked;
    // Toggling one of several selected rows toggles all of them.
    const auto sel = m_changesList->selectedItems();
    QSignalBlocker block(m_changesList);
    const auto targets = (sel.size() > 1 && sel.contains(item)) ? sel : QList<QListWidgetItem *>{item};
    for (QListWidgetItem *it : targets) {
        it->setCheckState(checked ? Qt::Checked : Qt::Unchecked);
        const QString &p = m_changes[it->data(kRoleIndex).toInt()].path;
        if (checked)
            m_excluded.remove(p);
        else
            m_excluded.insert(p);
        m_partial.remove(p); // the checkbox means "the whole file" again
        if (p == m_diffPath) {
            m_diff->setExcludedLines({});
            m_diff->setLineSelectable(canPickLines(m_changes[it->data(kRoleIndex).toInt()]));
        }
    }
    block.unblock();
    syncCheckStates(); // folder rows follow their files
    updateSelectAll();
    updateCommitButton();
}

void MainWindow::onSelectAllClicked()
{
    // Partial or none checked → check all; all checked → uncheck all.
    const bool all = m_excluded.isEmpty() && m_partial.isEmpty();
    QSignalBlocker block(m_changesList);
    m_excluded.clear();
    m_partial.clear();
    m_diff->setExcludedLines({});
    if (all)
        for (const FileChange &c : std::as_const(m_changes))
            m_excluded.insert(c.path);
    block.unblock();
    syncCheckStates();
    updateSelectAll();
    updateCommitButton();
}

void MainWindow::updateSelectAll()
{
    const int total = static_cast<int>(m_changes.size());
    const int checked = total - static_cast<int>(m_excluded.size());
    m_selectAll->setText(total == 1 ? tr("1 changed file") : tr("%1 changed files").arg(total));
    m_selectAll->setEnabled(total > 0);
    m_selectAll->setCheckState(checked == 0                              ? Qt::Unchecked
                               : checked == total && m_partial.isEmpty() ? Qt::Checked
                                                                         : Qt::PartiallyChecked);
    if (const int i = currentChangeIndex(); i >= 0 && m_changes[i].path == m_diffPath)
        m_diff->setLineSelectable(canPickLines(m_changes[i]));
}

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

void MainWindow::changesContextMenu(const QPoint &pos)
{
    if (QListWidgetItem *at = m_changesList->itemAt(pos); at && at->data(kRoleIndex).toInt() < 0) {
        if (const QString list = at->data(ChangeDelegate::ListHeaderRole).toString(); !list.isEmpty())
            changelistMenu(list, m_changesList->viewport()->mapToGlobal(pos));
        return;
    }
    QList<int> indexes;
    for (QListWidgetItem *it : m_changesList->selectedItems())
        if (const int i = it->data(kRoleIndex).toInt(); i >= 0 && i < m_changes.size())
            indexes << i;
    if (indexes.isEmpty())
        return;
    const FileChange first = m_changes[indexes.first()];

    QMenu menu(this);
    if (indexes.size() == 1 && first.isConflicted()) {
        const QString path = first.path;
        menu.addAction(sideLabel(true), this, [this, path] { resolveConflict(path, ConflictResolution::Ours); });
        menu.addAction(sideLabel(false), this, [this, path] { resolveConflict(path, ConflictResolution::Theirs); });
        menu.addAction(tr("Mark as resolved (I edited the file)"), this,
                       [this, path] { resolveConflict(path, ConflictResolution::MarkResolved); });
        menu.addSeparator();
    }
    QStringList selPaths;
    for (int i : std::as_const(indexes))
        selPaths << m_changes[i].path;
    QMenu *move = menu.addMenu(tr("Move to changelist"));
    for (const QString &list : std::as_const(m_changelists)) {
        QAction *a = move->addAction(list, this, [this, selPaths, list] { moveToChangelist(selPaths, list); });
        a->setEnabled(std::any_of(selPaths.cbegin(), selPaths.cend(), [&](const QString &p) { return listOf(p) != list; }));
    }
    move->addSeparator();
    move->addAction(tr("New changelist…"), this, [this, selPaths] { newChangelist(selPaths); });
    menu.addSeparator();
    menu.addAction(indexes.size() == 1 ? tr("Discard changes…") : tr("Discard %1 files…").arg(indexes.size()),
                   this, [this, indexes] { discardChanges(indexes); });
    menu.addSeparator();
    if (indexes.size() == 1) {
        menu.addAction(tr("Open file"), this, [this, first] { openFile(absPath(first.path)); });
        menu.addAction(tr("Open in external editor"), this, [this, first] { openInEditor(absPath(first.path)); });
        menu.addAction(fileManagerName(), this, [this, first] { openInFileManager(absPath(first.path)); });
        menu.addAction(tr("Copy path"), this, [first] { QGuiApplication::clipboard()->setText(first.path); });
        menu.addSeparator();
        menu.addAction(tr("Ignore file (add to .gitignore)"), this, [this, first] { ignorePath(first.path); });
        const QString ext = QFileInfo(first.path).suffix();
        if (!ext.isEmpty())
            menu.addAction(tr("Ignore all .%1 files").arg(ext), this, [this, ext] { ignorePath(QStringLiteral("*.") + ext); });
    }
    menu.exec(m_changesList->viewport()->mapToGlobal(pos));
}

void MainWindow::discardChanges(const QList<int> &indexes)
{
    QStringList rmCached, restore, trash;
    int conflicts = 0;
    for (int i : indexes) {
        const FileChange &c = m_changes[i];
        if (c.isConflicted()) {
            ++conflicts;
        } else if (c.isUntracked()) {
            trash << c.path;
        } else if (c.x == 'A' || c.x == 'R' || c.x == 'C') {
            rmCached << c.path;
            trash << c.path;
            if (c.x == 'R' && !c.origPath.isEmpty())
                restore << c.origPath;
        } else {
            restore << c.path;
        }
    }
    if (rmCached.isEmpty() && restore.isEmpty() && trash.isEmpty()) {
        if (conflicts)
            QMessageBox::information(this, tr("Discard changes"), tr("Conflicted files must be resolved, not discarded."));
        return;
    }
    const int n = static_cast<int>(indexes.size()) - conflicts;
    if (QMessageBox::question(this, tr("Discard changes"),
                              tr("Discard changes to %n file(s)?\n\nNew files are moved to the trash; "
                                 "changes to tracked files cannot be undone.", nullptr, n))
        != QMessageBox::Yes)
        return;

    const QString repo = m_repo;
    auto doTrash = [this, repo, trash] {
        for (const QString &p : trash) {
            const QString abs = QDir(repo).absoluteFilePath(p);
            if (QFileInfo::exists(abs) && !QFile::moveToTrash(abs))
                QFile::remove(abs);
        }
        refresh();
    };
    auto doRestore = [this, repo, restore, doTrash] {
        if (restore.isEmpty()) {
            doTrash();
            return;
        }
        m_git->run(repo, {QStringLiteral("restore"), QStringLiteral("--source=HEAD"), QStringLiteral("--staged"), QStringLiteral("--worktree"),
                          QStringLiteral("--pathspec-from-file=-"), QStringLiteral("--pathspec-file-nul")},
                   [this, doTrash](const GitResult &r) {
                       if (!r.ok())
                           showError(tr("Discard failed"), r.errorText());
                       doTrash();
                   },
                   nulJoin(restore));
    };
    if (rmCached.isEmpty()) {
        doRestore();
        return;
    }
    m_git->run(repo, {QStringLiteral("rm"), QStringLiteral("--cached"), QStringLiteral("-f"), QStringLiteral("-q"),
                      QStringLiteral("--pathspec-from-file=-"), QStringLiteral("--pathspec-file-nul")},
               [this, doRestore](const GitResult &r) {
                   if (!r.ok())
                       showError(tr("Discard failed"), r.errorText());
                   doRestore();
               },
               nulJoin(rmCached));
}

void MainWindow::discardLines(const QSet<int> &lines)
{
    if (m_diffPath.isEmpty() || lines.isEmpty())
        return;
    const QString path = m_diffPath;
    QMessageBox box(QMessageBox::Warning, tr("Discard lines"),
                    (lines.size() == 1 ? tr("Discard 1 changed line in %1?\n\nThis cannot be undone.").arg(path)
                                        : tr("Discard %1 changed lines in %2?\n\nThis cannot be undone.").arg(lines.size()).arg(path)),
                    QMessageBox::Yes | QMessageBox::No, this);
    box.setTextFormat(Qt::PlainText);
    box.setDefaultButton(QMessageBox::No);
    if (box.exec() != QMessageBox::Yes)
        return;
    const QByteArray patch = GitParse::discardPatch(m_diffRaw, lines);
    if (patch.isEmpty())
        return;
    const QString repo = m_repo;
    m_git->run(repo, {QStringLiteral("apply"), QStringLiteral("-R"), QStringLiteral("--recount"), QStringLiteral("--whitespace=nowarn"),
                      QStringLiteral("-")},
               [this, repo, path](const GitResult &r) {
                   if (repo != m_repo)
                       return;
                   if (!r.ok())
                       showError(tr("Discard lines"), r.errorText());
                   m_partial.remove(path); // the file changed: picked line indexes no longer apply
                   refresh();
               },
               patch);
}

// Shows the current diff again, e.g. after the diff options changed.
void MainWindow::reshowDiff()
{
    if (m_tabs->currentIndex() == 0) {
        showChangeDiff(currentChangeIndex(), true);
    } else if (!m_commitFiles->selectedItems().isEmpty()) {
        onCommitFileSelected();
    } else {
        m_commitFiles->clear(); // reload the whole commit
        onCommitSelected();
    }
}

void MainWindow::ignorePath(const QString &path)
{
    QFile f(QDir(m_repo).filePath(QStringLiteral(".gitignore")));
    QByteArray existing;
    if (f.open(QIODevice::ReadOnly)) {
        existing = f.readAll();
        f.close();
    }
    if (!f.open(QIODevice::Append)) {
        showError(tr("Ignore"), tr("Cannot write .gitignore"));
        return;
    }
    if (!existing.isEmpty() && !existing.endsWith('\n'))
        f.write("\n");
    const QString line = path.startsWith(QLatin1String("*.")) ? path : QLatin1Char('/') + path;
    f.write(line.toUtf8() + '\n');
    f.close();
    refresh();
}

// ──────────────────────────────── history ────────────────────────────────

void MainWindow::onCommitSelected()
{
    if (m_tabs->currentIndex() != 1)
        return;
    const auto sel = m_historyList->selectedItems();
    if (sel.isEmpty()) {
        m_commitFiles->clear();
        m_commitHeaderScroll->hide();
        m_diff->setMessage(m_commits.isEmpty() ? tr("No commits yet") : tr("Select a commit to see its changes"));
        return;
    }
    QListWidgetItem *shown = m_historyList->currentItem();
    if (!shown || !shown->isSelected())
        shown = sel.first();
    const QString sha = shown->data(kRoleIndex).toString();
    const bool sameCommit = (sha == m_selectedCommit) && m_commitFiles->count() > 0;
    m_selectedCommit = sha;
    const quint64 token = ++m_diffToken;
    const QString repo = m_repo;

    m_git->run(repo, QStringList{QStringLiteral("show")} + CommitDetails::formatArgs() + QStringList{sha, QStringLiteral("--")},
               [this, sha, repo](const GitResult &r) {
                   if (sha != m_selectedCommit || repo != m_repo || m_tabs->currentIndex() != 1)
                       return;
                   if (r.ok()) {
                       m_commitHeader->setCommit(CommitDetails::parse(r.out));
                       m_commitHeaderScroll->show();
                   }
               });
    // The commit's changes only: the message is shown above in the commit header.
    m_git->run(repo, QStringList{QStringLiteral("show"), QStringLiteral("--no-color"), QStringLiteral("--no-ext-diff"), QStringLiteral("-M"),
                      QStringLiteral("--diff-merges=first-parent"), QStringLiteral("--format="), QStringLiteral("-p"),
                      QStringLiteral("--submodule=log")} + DiffView::gitDiffOptions() + QStringList{sha},
               [this, token, repo](const GitResult &r) {
                   if (token != m_diffToken || repo != m_repo)
                       return;
                   if (r.ok())
                       m_diff->setDiff(r.outText());
                   else
                       m_diff->setMessage(r.errorText());
               });

    if (sameCommit)
        return;
    m_commitFiles->clear();
    m_git->run(repo, {QStringLiteral("show"), QStringLiteral("--format="), QStringLiteral("-M"), QStringLiteral("--diff-merges=first-parent"),
                      QStringLiteral("--name-status"), QStringLiteral("-z"), sha},
               [this, sha, repo](const GitResult &r) {
                   if (sha != m_selectedCommit || repo != m_repo)
                       return;
                   m_commitFileChanges = GitParse::nameStatus(r.out);
                   populateCommitFiles();
               });
}

void MainWindow::onCommitFileSelected()
{
    const auto sel = m_commitFiles->selectedItems();
    if (sel.isEmpty() || m_selectedCommit.isEmpty())
        return;
    const QString path = sel.first()->data(kRoleIndex).toString();
    const QString orig = sel.first()->data(kRoleOrig).toString();
    if (ImageDiffView::isImagePath(path)) {
        const QChar st = sel.first()->data(Qt::UserRole + 2).toChar();
        const QString before = st == QLatin1Char('A') ? QString()
                                                      : m_selectedCommit + QStringLiteral("^:") + (orig.isEmpty() ? path : orig);
        const QString after = st == QLatin1Char('D') ? QString() : m_selectedCommit + QLatin1Char(':') + path;
        showImageDiff(before, after, QString(), path, ++m_diffToken);
        return;
    }
    QStringList args{QStringLiteral("show"), QStringLiteral("--no-color"), QStringLiteral("--no-ext-diff"), QStringLiteral("-M"),
                     QStringLiteral("--diff-merges=first-parent"), QStringLiteral("--format="), QStringLiteral("--submodule=log")};
    args << DiffView::gitDiffOptions() << m_selectedCommit << QStringLiteral("--");
    if (!orig.isEmpty())
        args << orig;
    args << path;
    const quint64 token = ++m_diffToken;
    const QString repo = m_repo;
    m_git->run(repo, args, [this, token, repo](const GitResult &r) {
        if (token != m_diffToken || repo != m_repo)
            return;
        if (!r.ok())
            m_diff->setMessage(r.errorText());
        else if (const QString special = describeSpecialDiff(r.outText()); !special.isEmpty())
            m_diff->setMessage(special);
        else
            m_diff->setDiff(r.outText());
    });
}

void MainWindow::historyContextMenu(const QPoint &pos)
{
    QListWidgetItem *item = m_historyList->itemAt(pos);
    if (!item)
        return;
    const QString sha = item->data(kRoleIndex).toString();
    QMenu menu(this);
    const auto selected = m_historyList->selectedItems();
    if (selected.size() > 1 && selected.contains(item)) {
        QStringList shas;
        for (QListWidgetItem *it : selected)
            shas << it->data(kRoleIndex).toString();
        menu.addAction(tr("Squash %n commits…", nullptr, int(shas.size())), this, [this, shas] { squashCommits(shas); })
            ->setEnabled(m_operation == Operation::None);
        menu.addAction(tr("Copy SHAs"), this, [shas] { QGuiApplication::clipboard()->setText(shas.join(QLatin1Char('\n'))); });
        menu.exec(m_historyList->viewport()->mapToGlobal(pos));
        return;
    }
    menu.addAction(tr("Copy SHA"), this, [sha] { QGuiApplication::clipboard()->setText(sha); });
    menu.addAction(tr("Create branch from this commit…"), this, [this, sha] { newBranch(sha); });
    menu.addAction(tr("Create tag…"), this, [this, sha] { createTag(sha); });
    QStringList tags;
    for (const QString &ref : item->data(CommitDelegate::RefsRole).toStringList())
        if (ref.startsWith(QLatin1String("tag: ")))
            tags << ref.mid(5);
    for (const QString &tag : std::as_const(tags)) {
        auto *sub = menu.addMenu(tr("Tag %1").arg(tag));
        sub->addAction(tr("Push to %1").arg(remoteName()), this, [this, tag] { pushTag(tag); })->setEnabled(!m_remotes.isEmpty());
        sub->addAction(tr("Delete…"), this, [this, tag] { deleteTag(tag); });
    }
    menu.addSeparator();
    if (m_historyList->row(item) == 0 && m_operation == Operation::None) {
        menu.addAction(tr("Amend this commit…"), this, [this] {
            m_tabs->setCurrentIndex(0);
            m_amend->setChecked(true);
            m_summary->setFocus();
        });
        menu.addAction(tr("Undo this commit…"), this, &MainWindow::undoLastCommit);
    }
    menu.addAction(tr("Revert this commit"), this, [this, sha] {
        if (QMessageBox::question(this, tr("Revert commit"), tr("Create a new commit that undoes %1?").arg(sha.left(8)))
            == QMessageBox::Yes)
            runOp(tr("Reverting %1").arg(sha.left(8)), m_repo, {QStringLiteral("revert"), QStringLiteral("--no-edit"), sha});
    });
    menu.exec(m_historyList->viewport()->mapToGlobal(pos));
}

// ──────────────────────────────── branches ───────────────────────────────

void MainWindow::showBranchPopup()
{
    QList<PopupList::Item> items;
    if (!m_branch.isEmpty() && !m_localBranches.contains(m_branch))
        items.append({m_branch, m_branch, tr("Unborn branch (no commits yet)"), true});
    for (const QString &b : std::as_const(m_localBranches))
        items.append({b, b, QString(), b == m_branch});
    m_branchPopup->setItems(items);
    m_branchPopup->popup(m_branchButton);
}

void MainWindow::switchBranch(const QString &name)
{
    if (name.isEmpty() || name == m_branch)
        return;
    if (optionLike(name)) {
        showError(tr("Switch branch"), tr("Refusing to use a branch name that starts with \"-\"."));
        return;
    }
    switchWithChanges(name, {QStringLiteral("switch"), name});
}

namespace {
QString leftOnMessage(const QString &branch)
{
    return QStringLiteral("GitDesk Qt: changes left on ") + branch;
}
} // namespace

// Switches branch; with uncommitted changes, asks whether they stay on the current branch
// (stashed under its name, offered back when returning) or come along.
void MainWindow::switchWithChanges(const QString &target, const QStringList &switchArgs)
{
    const QString repo = m_repo;
    auto doSwitch = [this, repo, target, switchArgs] {
        runOp(tr("Switching to %1").arg(target), repo, switchArgs, [this, repo, target] { offerLeftChanges(repo, target); });
    };
    if (m_changes.isEmpty() || m_branch.isEmpty()) {
        doSwitch();
        return;
    }
    const QString current = m_branch;
    QDialog dlg(this);
    dlg.setWindowTitle(tr("Switch branch"));
    dlg.setMinimumWidth(420);
    auto *v = new QVBoxLayout(&dlg);
    auto *text = new QLabel(m_changes.size() == 1 ? tr("You have 1 changed file on %1.").arg(current)
                                                        : tr("You have %1 changed files on %2.").arg(m_changes.size()).arg(current));
    text->setTextFormat(Qt::PlainText);
    v->addWidget(text);
    auto *leave = new QRadioButton(tr("Leave my changes on %1").arg(current));
    auto *bring = new QRadioButton(tr("Bring my changes to %1").arg(target));
    leave->setChecked(true);
    v->addWidget(leave);
    v->addWidget(bring);
    auto *hint = new QLabel(tr("Left changes are stashed and offered back when you return to %1.").arg(current));
    hint->setObjectName(QStringLiteral("muted"));
    hint->setWordWrap(true);
    v->addWidget(hint);
    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
    buttons->button(QDialogButtonBox::Ok)->setText(tr("Switch branch"));
    v->addWidget(buttons);
    connect(buttons, &QDialogButtonBox::accepted, &dlg, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);
    if (dlg.exec() != QDialog::Accepted)
        return;
    if (bring->isChecked()) {
        doSwitch();
        return;
    }
    runOp(tr("Leaving changes on %1").arg(current), repo,
          {QStringLiteral("stash"), QStringLiteral("push"), QStringLiteral("-u"), QStringLiteral("-m"), leftOnMessage(current)}, doSwitch);
}

void MainWindow::offerLeftChanges(const QString &repo, const QString &branch)
{
    m_git->run(repo, {QStringLiteral("stash"), QStringLiteral("list"), QStringLiteral("--format=%gd%x1f%s%x1f%cr")},
               [this, repo, branch](const GitResult &r) {
                   if (repo != m_repo || !r.ok())
                       return;
                   for (const QString &l : r.outText().split(QLatin1Char('\n'), Qt::SkipEmptyParts)) {
                       const QStringList f = l.split(QChar(0x1f));
                       if (f.size() < 3 || !f[1].endsWith(leftOnMessage(branch)))
                           continue;
                       QMessageBox box(QMessageBox::Question, tr("Changes left on %1").arg(branch),
                                       tr("You left changes on %1 (%2). Restore them now?").arg(branch, f[2]),
                                       QMessageBox::Yes | QMessageBox::No, this);
                       box.setTextFormat(Qt::PlainText);
                       if (box.exec() == QMessageBox::Yes)
                           runOp(tr("Restoring changes"), repo, {QStringLiteral("stash"), QStringLiteral("pop"), f[0]});
                       return;
                   }
               });
}

void MainWindow::newBranch(const QString &startPoint)
{
    bool ok = false;
    const QString label = startPoint.isEmpty() ? tr("New branch name (based on current branch):")
                                               : tr("New branch name (based on %1):").arg(startPoint.left(8));
    QString name = QInputDialog::getText(this, tr("New branch"), label, QLineEdit::Normal, QString(), &ok).trimmed();
    if (!ok || name.isEmpty())
        return;
    name.replace(QLatin1Char(' '), QLatin1Char('-'));
    if (optionLike(name)) {
        showError(tr("New branch"), tr("A branch name cannot start with \"-\"."));
        return;
    }
    QStringList args{QStringLiteral("switch"), QStringLiteral("-c"), name};
    if (!startPoint.isEmpty())
        args << startPoint;
    runOp(tr("Creating branch %1").arg(name), m_repo, args);
}

void MainWindow::renameBranch()
{
    if (m_repo.isEmpty() || m_branch.isEmpty())
        return;
    const QString old = m_branch;
    QDialog dlg(this);
    dlg.setWindowTitle(tr("Rename branch"));
    dlg.setMinimumWidth(380);
    auto *v = new QVBoxLayout(&dlg);
    v->addWidget(new QLabel(tr("New name for %1:").arg(old)));
    auto *name = new QLineEdit(old);
    v->addWidget(name);
    auto *onRemote = new QCheckBox(tr("Also rename it on %1").arg(remoteName()));
    onRemote->setVisible(m_hasUpstream && !m_remotes.isEmpty());
    onRemote->setChecked(true);
    v->addWidget(onRemote);
    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
    buttons->button(QDialogButtonBox::Ok)->setText(tr("Rename"));
    v->addWidget(buttons);
    connect(buttons, &QDialogButtonBox::accepted, &dlg, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);
    if (dlg.exec() != QDialog::Accepted)
        return;
    QString newName = name->text().trimmed();
    newName.replace(QLatin1Char(' '), QLatin1Char('-'));
    if (newName.isEmpty() || newName == old)
        return;
    if (optionLike(newName)) {
        showError(tr("Rename branch"), tr("A branch name cannot start with \"-\"."));
        return;
    }
    const bool remote = m_hasUpstream && !m_remotes.isEmpty() && onRemote->isChecked();
    const QString repo = m_repo, rn = remoteName();
    runOp(tr("Renaming %1 to %2").arg(old, newName), repo, {QStringLiteral("branch"), QStringLiteral("-m"), old, newName},
          [this, repo, rn, old, newName, remote] {
              if (!remote)
                  return;
              runOp(tr("Publishing %1").arg(newName), repo,
                    {QStringLiteral("push"), QStringLiteral("--progress"), QStringLiteral("-u"), rn, newName}, [this, repo, rn, old] {
                        runOp(tr("Deleting %1 on %2").arg(old, rn), repo,
                              {QStringLiteral("push"), rn, QStringLiteral("--delete"), old});
                    });
          });
}

void MainWindow::deleteBranch()
{
    QStringList candidates = m_localBranches;
    candidates.removeAll(m_branch);
    if (candidates.isEmpty()) {
        QMessageBox::information(this, tr("Delete branch"), tr("There is no other local branch to delete."));
        return;
    }
    const QString repo = m_repo;
    // Which branches have a counterpart on a remote, to offer deleting it there too.
    m_git->run(repo, {QStringLiteral("for-each-ref"), QStringLiteral("--format=%(refname:short)%1f%(upstream:short)"),
                      QStringLiteral("refs/heads")},
               [this, repo, candidates](const GitResult &refs) {
                   if (repo != m_repo)
                       return;
                   QHash<QString, QString> upstream;
                   for (const QString &l : refs.outText().split(QLatin1Char('\n'), Qt::SkipEmptyParts)) {
                       const QStringList f = l.split(QChar(0x1f));
                       if (f.size() == 2 && !f[1].isEmpty())
                           upstream.insert(f[0], f[1]);
                   }
                   QDialog dlg(this);
                   dlg.setWindowTitle(tr("Delete branch"));
                   dlg.setMinimumWidth(380);
                   auto *v = new QVBoxLayout(&dlg);
                   v->addWidget(new QLabel(tr("Branch to delete:")));
                   auto *combo = new QComboBox;
                   combo->addItems(candidates);
                   v->addWidget(combo);
                   auto *onRemote = new QCheckBox;
                   v->addWidget(onRemote);
                   auto sync = [this, combo, onRemote, upstream] {
                       const QString up = upstream.value(combo->currentText());
                       const QString remote = up.section(QLatin1Char('/'), 0, 0);
                       onRemote->setVisible(!up.isEmpty() && m_remotes.contains(remote));
                       onRemote->setText(tr("Also delete %1 on %2").arg(up.section(QLatin1Char('/'), 1), remote));
                       onRemote->setChecked(false);
                   };
                   connect(combo, &QComboBox::currentIndexChanged, &dlg, sync);
                   sync();
                   auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
                   buttons->button(QDialogButtonBox::Ok)->setText(tr("Delete"));
                   v->addWidget(buttons);
                   connect(buttons, &QDialogButtonBox::accepted, &dlg, &QDialog::accept);
                   connect(buttons, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);
                   if (dlg.exec() != QDialog::Accepted)
                       return;
                   const QString name = combo->currentText();
                   if (name.isEmpty() || optionLike(name))
                       return;
                   const QString up = upstream.value(name);
                   const bool remote = onRemote->isVisibleTo(&dlg) && onRemote->isChecked(); // the dialog is closed by now
                   const QString remoteName_ = up.section(QLatin1Char('/'), 0, 0), remoteBranch = up.section(QLatin1Char('/'), 1);
                   auto deleteRemote = [this, repo, remote, remoteName_, remoteBranch] {
                       if (remote)
                           runOp(tr("Deleting %1 on %2").arg(remoteBranch, remoteName_), repo,
                                 {QStringLiteral("push"), remoteName_, QStringLiteral("--delete"), remoteBranch});
                   };
                   m_git->run(repo, {QStringLiteral("branch"), QStringLiteral("-d"), name},
                              [this, repo, name, deleteRemote](const GitResult &r) {
                                  if (r.ok()) {
                                      deleteRemote();
                                      refresh();
                                      return;
                                  }
                                  if (!r.errorText().contains(QLatin1String("not fully merged"))) {
                                      showError(tr("Delete branch"), r.errorText());
                                      return;
                                  }
                                  if (QMessageBox::warning(this, tr("Delete branch"),
                                                           tr("\"%1\" has commits that are not merged anywhere.\nDelete it anyway?").arg(name),
                                                           QMessageBox::Yes | QMessageBox::No)
                                      == QMessageBox::Yes)
                                      runOp(tr("Deleting %1").arg(name), repo, {QStringLiteral("branch"), QStringLiteral("-D"), name},
                                            deleteRemote);
                              });
               });
}

void MainWindow::mergeBranch(bool squash)
{
    const QString repo = m_repo;
    m_git->run(repo, {QStringLiteral("for-each-ref"), QStringLiteral("--format=%(refname:short)"), QStringLiteral("refs/heads"), QStringLiteral("refs/remotes")},
               [this, repo, squash](const GitResult &r) {
                   QStringList refs;
                   for (const QString &x : r.outText().split(QLatin1Char('\n'), Qt::SkipEmptyParts)) {
                       const QString t = x.trimmed();
                       if (t != m_branch && !t.endsWith(QLatin1String("/HEAD")) && !m_remotes.contains(t))
                           refs << t;
                   }
                   if (refs.isEmpty())
                       return;
                   bool ok = false;
                   const QString into = m_branch.isEmpty() ? tr("HEAD") : m_branch;
                   const QString name = QInputDialog::getItem(this, squash ? tr("Squash and merge") : tr("Merge"),
                                                              squash ? tr("Squash all commits of a branch into %1:").arg(into)
                                                                     : tr("Merge into %1:").arg(into),
                                                              refs, 0, false, &ok);
                   if (!ok || name.isEmpty() || optionLike(name))
                       return;
                   if (!squash) {
                       runOp(tr("Merging %1").arg(name), repo, {QStringLiteral("merge"), QStringLiteral("--no-edit"), name});
                       return;
                   }
                   // The changes are staged but not committed: the user writes the message.
                   runOp(tr("Squashing %1").arg(name), repo, {QStringLiteral("merge"), QStringLiteral("--squash"), name}, [this, repo, name] {
                       if (repo != m_repo)
                           return;
                       m_tabs->setCurrentIndex(0);
                       if (m_summary->text().trimmed().isEmpty())
                           m_summary->setText(tr("Squash merge of %1").arg(name));
                       m_summary->setFocus();
                   });
               });
}

void MainWindow::checkoutRemoteBranch()
{
    const QString repo = m_repo;
    m_git->run(repo, {QStringLiteral("for-each-ref"), QStringLiteral("--format=%(refname:short)"), QStringLiteral("refs/remotes")},
               [this, repo](const GitResult &r) {
                   QStringList refs;
                   for (const QString &x : r.outText().split(QLatin1Char('\n'), Qt::SkipEmptyParts)) {
                       const QString t = x.trimmed();
                       if (!t.endsWith(QLatin1String("/HEAD")) && !m_remotes.contains(t))
                           refs << t;
                   }
                   if (refs.isEmpty()) {
                       QMessageBox::information(this, tr("Checkout remote branch"), tr("No remote branches. Try Fetch first."));
                       return;
                   }
                   bool ok = false;
                   const QString ref = QInputDialog::getItem(this, tr("Checkout remote branch"), tr("Remote branch:"), refs, 0, false, &ok);
                   if (!ok || ref.isEmpty())
                       return;
                   const QString local = ref.section(QLatin1Char('/'), 1);
                   if (optionLike(ref) || optionLike(local)) {
                       showError(tr("Checkout remote branch"), tr("Refusing to use a branch name that starts with \"-\"."));
                       return;
                   }
                   if (m_localBranches.contains(local))
                       switchWithChanges(local, {QStringLiteral("switch"), local});
                   else
                       switchWithChanges(local, {QStringLiteral("switch"), QStringLiteral("--track"), QStringLiteral("-c"), local, ref});
               });
}

// ───────────────────────────── remote / misc ─────────────────────────────

QString MainWindow::remoteName() const
{
    if (m_remotes.contains(QStringLiteral("origin")))
        return QStringLiteral("origin");
    return m_remotes.value(0);
}

void MainWindow::updateSyncButton()
{
    if (m_repo.isEmpty()) {
        m_syncMode = SyncMode::None;
        m_syncButton->setIconKind(Icons::Fetch);
        m_syncButton->setTitle(tr("Fetch"));
        m_syncButton->setSubtitle(tr("No repository"));
        m_syncButton->setEnabled(false);
        return;
    }
    m_syncButton->setEnabled(m_opsRunning == 0);

    QString lastFetched = tr("Never fetched");
    if (!m_gitDir.isEmpty()) {
        const QFileInfo fh(QDir(m_gitDir).filePath(QStringLiteral("FETCH_HEAD")));
        if (fh.exists())
            lastFetched = tr("Last fetched %1").arg(GitParse::relativeTime(fh.lastModified().toString(Qt::ISODate)));
    }

    if (m_remotes.isEmpty()) {
        m_syncMode = SyncMode::AddRemote;
        m_syncButton->setIconKind(Icons::Remote);
        m_syncButton->setTitle(tr("Add remote"));
        m_syncButton->setSubtitle(tr("Connect this repository to a server"));
    } else if (m_hasHead && !m_hasUpstream && !m_branch.isEmpty()) {
        m_syncMode = SyncMode::Publish;
        m_syncButton->setIconKind(Icons::Publish);
        m_syncButton->setTitle(tr("Publish branch"));
        m_syncButton->setSubtitle(tr("Push %1 to %2").arg(m_branch, remoteName()));
    } else if (m_behind > 0) {
        m_syncMode = SyncMode::Pull;
        m_syncButton->setIconKind(Icons::Pull);
        QString t = tr("Pull %1").arg(remoteName());
        m_syncButton->setTitle(t + QStringLiteral("   \u2193%1").arg(m_behind)
                               + (m_ahead > 0 ? QStringLiteral(" \u2191%1").arg(m_ahead) : QString()));
        m_syncButton->setSubtitle(lastFetched);
    } else if (m_ahead > 0) {
        m_syncMode = SyncMode::Push;
        m_syncButton->setIconKind(Icons::Push);
        m_syncButton->setTitle(tr("Push %1").arg(remoteName()) + QStringLiteral("   \u2191%1").arg(m_ahead));
        m_syncButton->setSubtitle(lastFetched);
    } else {
        m_syncMode = SyncMode::Fetch;
        m_syncButton->setIconKind(Icons::Fetch);
        m_syncButton->setTitle(tr("Fetch %1").arg(remoteName()));
        m_syncButton->setSubtitle(lastFetched);
    }
    if (m_opsRunning > 0)
        m_syncButton->setSubtitle(tr("Working…"));
}

void MainWindow::syncPrimary()
{
    switch (m_syncMode) {
    case SyncMode::AddRemote:
        if (!AccountStore::instance().accounts().isEmpty())
            publishToHosting();
        else
            addRemote();
        break;
    case SyncMode::Publish:
    case SyncMode::Push: push(); break;
    case SyncMode::Pull: pull(); break;
    case SyncMode::Fetch: fetch(); break;
    case SyncMode::None: break;
    }
}

void MainWindow::fetch()
{
    if (m_remotes.isEmpty()) {
        addRemote();
        return;
    }
    runOp(tr("Fetching %1").arg(remoteName()), m_repo,
          {QStringLiteral("fetch"), QStringLiteral("--prune"), QStringLiteral("--progress"), remoteName()});
}

void MainWindow::pull()
{
    // Without pull.rebase / pull.ff git refuses to pull into a branch that has its own new commits
    // ("Need to specify how to reconcile divergent branches"). Then merge, like GitHub Desktop does;
    // a configured preference is left to git.
    const QString repo = m_repo;
    m_git->run(repo, {QStringLiteral("config"), QStringLiteral("--get-regexp"), QStringLiteral("^pull\\.(rebase|ff)$")},
               [this, repo](const GitResult &cfg) {
                   QStringList args{QStringLiteral("pull"), QStringLiteral("--progress")};
                   if (cfg.outText().trimmed().isEmpty())
                       args << QStringLiteral("--no-rebase");
                   runOp(tr("Pulling"), repo, args);
               });
}

void MainWindow::push()
{
    if (m_remotes.isEmpty()) {
        addRemote();
        return;
    }
    if (m_branch.isEmpty()) {
        QMessageBox::information(this, tr("Push"), tr("You are on a detached HEAD. Create a branch first."));
        return;
    }
    if (!m_hasUpstream)
        runOp(tr("Publishing %1").arg(m_branch), m_repo,
              {QStringLiteral("push"), QStringLiteral("--progress"), QStringLiteral("-u"), remoteName(), m_branch});
    else
        runOp(tr("Pushing"), m_repo, {QStringLiteral("push"), QStringLiteral("--progress")});
}

void MainWindow::addRemote()
{
    bool ok = false;
    const QString url = QInputDialog::getText(this, tr("Add remote"), tr("Remote URL:"), QLineEdit::Normal, QString(), &ok).trimmed();
    if (!ok || url.isEmpty())
        return;
    const QString name = m_remotes.contains(QStringLiteral("origin"))
                             ? QInputDialog::getText(this, tr("Add remote"), tr("Remote name:"), QLineEdit::Normal, QStringLiteral("upstream"), &ok).trimmed()
                             : QStringLiteral("origin");
    if (!ok || name.isEmpty())
        return;
    runOp(tr("Adding remote %1").arg(name), m_repo, {QStringLiteral("remote"), QStringLiteral("add"), name, url});
}

void MainWindow::stash()
{
    runOp(tr("Stashing changes"), m_repo,
          {QStringLiteral("stash"), QStringLiteral("push"), QStringLiteral("-u"), QStringLiteral("-m"), QStringLiteral("GitDesk Qt stash")});
}

void MainWindow::stashPop()
{
    runOp(tr("Restoring stash"), m_repo, {QStringLiteral("stash"), QStringLiteral("pop")});
}

void MainWindow::openInFileManager(const QString &path)
{
    const QString target = path.isEmpty() ? m_repo : path;
    if (target.isEmpty())
        return;
    const QFileInfo fi(target);
#if defined(Q_OS_WIN)
    if (fi.isFile()) {
        QProcess::startDetached(QStringLiteral("explorer.exe"), {QStringLiteral("/select,"), QDir::toNativeSeparators(target)});
        return;
    }
#elif defined(Q_OS_MACOS)
    if (fi.isFile()) {
        QProcess::startDetached(QStringLiteral("open"), {QStringLiteral("-R"), target});
        return;
    }
#endif
    // Linux & others: open the containing folder with the default file manager (xdg-open).
    QDesktopServices::openUrl(QUrl::fromLocalFile(fi.isFile() ? fi.path() : target));
}

void MainWindow::openTerminal()
{
    if (m_repo.isEmpty())
        return;
#if defined(Q_OS_WIN)
    QProcess p;
    p.setWorkingDirectory(m_repo);
    p.setProgram(QStringLiteral("cmd.exe"));
    p.setArguments({QStringLiteral("/K")});
    p.setCreateProcessArgumentsModifier([](QProcess::CreateProcessArguments *a) { a->flags |= CREATE_NEW_CONSOLE; });
    p.startDetached();
#elif defined(Q_OS_MACOS)
    QProcess::startDetached(QStringLiteral("open"), {QStringLiteral("-a"), QStringLiteral("Terminal"), m_repo});
#else
    // Try $TERMINAL first, then common Linux terminal emulators.
    struct Term { QString exe; QStringList args; };
    QList<Term> terms;
    if (const QString env = qEnvironmentVariable("TERMINAL"); !env.isEmpty())
        terms.append({env, {}});
    terms.append({QStringLiteral("x-terminal-emulator"), {}});
    terms.append({QStringLiteral("gnome-terminal"), {QStringLiteral("--working-directory=") + m_repo}});
    terms.append({QStringLiteral("konsole"), {QStringLiteral("--workdir"), m_repo}});
    terms.append({QStringLiteral("xfce4-terminal"), {QStringLiteral("--working-directory=") + m_repo}});
    terms.append({QStringLiteral("kitty"), {QStringLiteral("--directory"), m_repo}});
    terms.append({QStringLiteral("alacritty"), {QStringLiteral("--working-directory"), m_repo}});
    terms.append({QStringLiteral("tilix"), {QStringLiteral("--working-directory=") + m_repo}});
    terms.append({QStringLiteral("xterm"), {}});
    for (const Term &t : std::as_const(terms)) {
        const QString exe = QStandardPaths::findExecutable(t.exe);
        if (!exe.isEmpty() && QProcess::startDetached(exe, t.args, m_repo))
            return;
    }
    showError(tr("Open in terminal"), tr("No terminal emulator found. Set the TERMINAL environment variable."));
#endif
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
                            tr("%1 stopped because some files conflict.\n\nThey are listed in Changes: right-click each one "
                               "to keep a version or mark it resolved after editing, then use the banner above the list "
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

void MainWindow::showError(const QString &title, const QString &text)
{
    if (text.contains(QLatin1String("Please tell me who you are")) || text.contains(QLatin1String("empty ident name"))) {
        if (QMessageBox::question(this, title,
                                  tr("Git does not know your name and email yet, so it cannot create commits.\n\n"
                                     "Set them now?"))
            == QMessageBox::Yes)
            editGitConfig(true);
        return;
    }
    QMessageBox box(QMessageBox::Warning, title, QString(), QMessageBox::Ok, this);
    setOutputText(box, text); // plain text: git / server output is never rendered as markup
    box.exec();
}

void MainWindow::editGitConfig(bool global)
{
    if (!global && m_repo.isEmpty())
        return;
    GitConfigDialog dlg(m_git, global ? GitConfigDialog::Scope::Global : GitConfigDialog::Scope::Local, m_repo, this);
    if (dlg.exec() == QDialog::Accepted)
        refresh();
}

void MainWindow::publishToHosting()
{
    if (m_repo.isEmpty())
        return;
    if (AccountStore::instance().accounts().isEmpty()) {
        if (QMessageBox::question(this, tr("Publish repository"),
                                  tr("No GitHub or GitLab account is connected yet.\n\nConnect one now?"))
            == QMessageBox::Yes)
            AccountsDialog(this).exec();
        if (AccountStore::instance().accounts().isEmpty())
            return;
    }
    if (m_remotes.contains(QStringLiteral("origin"))) {
        QMessageBox::information(this, tr("Publish repository"),
                                 tr("This repository already has a remote named \"origin\"."));
        return;
    }
    PublishDialog dlg(QFileInfo(m_repo).fileName(), this);
    if (dlg.exec() != QDialog::Accepted)
        return;
    const HostedRepo r = dlg.created();
    const QString repo = m_repo;
    runOp(tr("Adding remote origin"), repo, {QStringLiteral("remote"), QStringLiteral("add"), QStringLiteral("origin"), r.cloneUrl},
          [this, repo] {
              if (repo != m_repo || !m_hasHead || m_branch.isEmpty())
                  return;
              runOp(tr("Publishing %1").arg(m_branch), repo,
                    {QStringLiteral("push"), QStringLiteral("--progress"), QStringLiteral("-u"), QStringLiteral("origin"),
                     QStringLiteral("HEAD")});
          });
}

void MainWindow::openRemoteInBrowser(bool pullRequest)
{
    if (m_repo.isEmpty())
        return;
    if (m_remotes.isEmpty()) {
        QMessageBox::information(this, windowTitle(), tr("This repository has no remote yet."));
        return;
    }
    if (pullRequest && (m_branch.isEmpty() || !m_hasUpstream)) {
        QMessageBox::information(this, tr("Create pull request"),
                                 tr("Push (publish) the current branch first, then create the pull request."));
        return;
    }
    const QString branch = m_branch;
    m_git->run(m_repo, {QStringLiteral("remote"), QStringLiteral("get-url"), QStringLiteral("--"), remoteName()},
               [this, pullRequest, branch](const GitResult &r) {
                   const RemoteUrl remote = RemoteUrl::parse(r.outText().trimmed());
                   if (!r.ok() || !remote.valid()) {
                       showError(windowTitle(), tr("Cannot work out a web address for this remote:\n%1").arg(r.outText().trimmed()));
                       return;
                   }
                   QDesktopServices::openUrl(QUrl(pullRequest ? Hosting::newPullRequestUrl(remote, branch)
                                                              : Hosting::repoWebUrl(remote)));
               });
}

void MainWindow::openFile(const QString &path)
{
    // Files come from the repository, i.e. possibly from someone else: opening a script or
    // executable with the default handler would run it, so ask first.
    static const QStringList risky{
        QStringLiteral("exe"), QStringLiteral("com"), QStringLiteral("bat"), QStringLiteral("cmd"), QStringLiteral("ps1"),
        QStringLiteral("psm1"), QStringLiteral("vbs"), QStringLiteral("vbe"), QStringLiteral("js"), QStringLiteral("jse"),
        QStringLiteral("wsf"), QStringLiteral("wsh"), QStringLiteral("msi"), QStringLiteral("msp"), QStringLiteral("scr"),
        QStringLiteral("pif"), QStringLiteral("lnk"), QStringLiteral("url"), QStringLiteral("hta"), QStringLiteral("cpl"),
        QStringLiteral("jar"), QStringLiteral("reg"), QStringLiteral("inf"), QStringLiteral("scf"), QStringLiteral("sh"),
        QStringLiteral("run"), QStringLiteral("desktop"), QStringLiteral("appimage"), QStringLiteral("command"),
        QStringLiteral("app")};
    const QFileInfo fi(path);
    bool canRun = risky.contains(fi.suffix().toLower());
#ifndef Q_OS_WIN
    canRun = canRun || (fi.isFile() && fi.isExecutable());
#endif
    if (canRun) {
        QMessageBox box(QMessageBox::Warning, tr("Open file"),
                        tr("\"%1\" can run programs on this computer.\nOpen it only if you trust where it came from.\n\n"
                           "Open anyway?").arg(fi.fileName()),
                        QMessageBox::Yes | QMessageBox::No, this);
        box.setTextFormat(Qt::PlainText);
        box.setDefaultButton(QMessageBox::No);
        if (box.exec() != QMessageBox::Yes)
            return;
    }
    QDesktopServices::openUrl(QUrl::fromLocalFile(path));
}
