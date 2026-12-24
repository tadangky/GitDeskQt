// End-to-end tests for GitDesk Qt.
//
// Each test drives the real MainWindow against throw-away repositories: a bare "remote", a working
// clone opened in the window and a second clone that plays "someone else". Actions are invoked the
// way the buttons and menus invoke them, dialogs are answered by a watcher, and the result is checked
// with git itself. Nothing outside a temporary folder is touched (settings, git config, HOME).
//
// The watcher also checks every dialog it sees for clipped text (a button or label narrower than its
// text) and saves a screenshot of it in the folder printed at start-up.

#include "diff/CodePane.h"
#include "dialogs/BlameDialog.h"
#include "dialogs/CommitBrowser.h"
#include "git/CommitGraph.h"
#include "ui/CommitHeader.h"
#include "diff/DiffView.h"
#include "diff/Syntax.h"
#include "dialogs/GitConfigDialog.h"
#include "git/GitRunner.h"
#include "git/Patch.h"
#include "hosting/Hosting.h"
#include "hosting/HostingDialogs.h"
#include "mainwindow/MainWindow.h"
#include "dialogs/MergeEditor.h"
#include "ui/Theme.h"
#include "ui/Widgets.h"

#include <QAbstractButton>
#include <QAbstractNativeEventFilter>
#include <QApplication>
#include <QCheckBox>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QJsonObject>
#include <QInputDialog>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMenu>
#include <QMessageBox>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QPlainTextEdit>
#include <QProcess>
#include <QPushButton>
#include <QRadioButton>
#include <QScrollBar>
#include <QSettings>
#include <QStyleFactory>
#include <QTabWidget>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTemporaryDir>
#include <QTextBlock>
#include <QTimer>
#include <QToolButton>
#include <QtTest>

#include <functional>

#ifdef Q_OS_WIN
#  ifndef NOMINMAX
#    define NOMINMAX
#  endif
#  include <windows.h>
#  include <tlhelp32.h>
#endif

// What a diff view shows: its text or its message.
static QString shownText(const QWidget *diff)
{
    QString text;
    for (const QPlainTextEdit *e : diff->findChildren<QPlainTextEdit *>())
        if (e->isVisibleTo(diff))
            text += e->toPlainText();
    for (const QLabel *l : diff->findChildren<QLabel *>())
        if (l->isVisibleTo(diff))
            text += l->text();
    return text;
}

class OperationsTest : public QObject
{
    Q_OBJECT

private slots:
    void initTestCase();
    void init();
    void cleanup();

    void commitCheckedFilesOnly();
    void commitPickedLines();
    void amendLastCommit();
    void undoLastCommit();
    void publishAndPushBranch();
    void fetchAndPull();
    void pullWhenBranchesDiverged();
    void createPushAndDeleteTags();
    void deleteUnmergedBranch();
    void mergeConflictResolveAndCommit();
    void cherryPickFromBranch();
    void rebaseOntoBranch();
    void revertFromHistoryMenu();
    void stashAndRestore();
    void discardTrackedChanges();
    void forcePushAfterUndo();
    void dialogsAndWindowLayout();
    void clippingCheckWorks();
    void switchingRepositoryClearsTheOldOne();
    void switchBranchLeavesChanges();
    void switchBranchBringsChanges();
    void stashManager();
    void renameBranchOnRemote();
    void deleteBranchOnRemote();
    void deleteBranchFromPicker();
    void pickerShowsLocalAndRemoteBranches();
    void discardSelectedLines();
    void diffOptions();
    void wrapLongLines();
    void wrapLargeDiffIsFast();
    void externalEditor();
    void squashCommits();
    void reorderCommitsByDragging();
    void squashMerge();
    void historyFilter();
    void commitTimesStayCurrent();
    void chooseDateFormat();
    void popupsHaveCleanCorners();
    void aboutDialog();
    void checkoutCommit();
    void branchGraphAndScope();
    void refreshLoadsOnlyWhatChanged();
    void logFilters();
    void resetBranch();
    void rewordAndDropCommits();
    void cherryPickFromHistory();
    void fileHistoryAndRestore();
    void annotate();
    void previewPush();
    void mergeText();
    void mergeEditor();
    void lfsAndSubmoduleDiffs();
    void longTextKeepsWindowOnScreen_data();
    void longTextKeepsWindowOnScreen();
    void longErrorFitsOnScreen();
    void closeGitSettingsWhileLoading();
    void newCommitsShowUp();
    void syntaxScanner();
    void syntaxColours();
    void syntaxLargeDiffIsFast();
    void findInDiff();
    void filterByCode();
    void cancelEndsGit();
    void patchOfChanges();
    void patchOfCommits();
    void patchParsing();
    void signInSavedByGit();
    void missingNameAndEmail();
    void lostWindowFrameComesBack();
    void noClippedTextInDialogs();

private:
    using Handler = std::function<void(QWidget *)>;
    struct Expected
    {
        QString what;
        Handler handler;
    };

    // dialogs
    void expect(const QString &what, Handler h) { m_expected.append({what, std::move(h)}); }
    void pumpDialogs();
    void checkClipping(QWidget *root, const QString &where);
    void shot(QWidget *w, const QString &name);
    static QString describe(QWidget *w);
    static Handler clickMessageBox(QMessageBox::StandardButton b);
    static Handler chooseInInput(const QString &value);
    static Handler triggerMenu(const QString &text);
    static Handler rejectDialog();

    // repositories
    QString git(const QString &dir, const QStringList &args, bool mustSucceed = true);
    void write(const QString &dir, const QString &rel, const QByteArray &data);
    QByteArray read(const QString &dir, const QString &rel);
    void commitFile(const QString &dir, const QString &rel, const QByteArray &data, const QString &msg);
    bool waitIdle(int timeoutMs = 30000);
    bool waitChanges(int count, int timeoutMs = 15000);
    void setSummary(const QString &s);
    int changeIndex(const QString &path) const;
    QListWidgetItem *changeItem(const QString &path) const;

    QTemporaryDir m_tmp;
    QString m_shots;
    int m_caseNo = 0;
    int m_shotNo = 0;
    QString m_remote, m_repo, m_peer;
    MainWindow *m_w = nullptr;
    QTimer m_pump;
    QList<Expected> m_expected;
    QStringList m_unexpected;
    QStringList m_clipped;
};

// ───────────────────────────── set-up ─────────────────────────────

void OperationsTest::initTestCase()
{
    QVERIFY(m_tmp.isValid());
    const QString root = m_tmp.path();
    // Isolate from the user's settings, git config and home folder.
    QDir(root).mkpath(QStringLiteral("config"));
    QDir(root).mkpath(QStringLiteral("home"));
    QFile cfg(root + QStringLiteral("/gitconfig"));
    QVERIFY(cfg.open(QIODevice::WriteOnly));
    cfg.write("[user]\n\tname = Test User\n\temail = test@example.com\n"
              "[init]\n\tdefaultBranch = main\n[core]\n\tautocrlf = false\n[advice]\n\tdetachedHead = false\n");
    cfg.close();
    qputenv("GIT_CONFIG_GLOBAL", (root + QStringLiteral("/gitconfig")).toLocal8Bit());
    qputenv("GIT_CONFIG_NOSYSTEM", "1");
    qputenv("HOME", (root + QStringLiteral("/home")).toLocal8Bit());
    qputenv("GIT_TERMINAL_PROMPT", "0");

    // Same identity, settings and look as main.cpp.
    QCoreApplication::setApplicationName(QStringLiteral("GitDesk Qt"));
    QCoreApplication::setOrganizationName(QStringLiteral("GitDeskQt"));
    QSettings::setDefaultFormat(QSettings::IniFormat);
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, root + QStringLiteral("/config"));
    QApplication::setStyle(QStyleFactory::create(QStringLiteral("Fusion")));
#ifdef Q_OS_WIN
    QFont f(QStringLiteral("Segoe UI"));
    f.setPointSizeF(9.5);
    QApplication::setFont(f);
#endif
    QSettings().setValue(QStringLiteral("theme"), qEnvironmentVariableIsSet("GITDESK_TEST_DARK") ? 2 : 1); // for the screenshots
    QSettings().setValue(QStringLiteral("reviewPush"), false); // its own test turns it on

    m_shots = qEnvironmentVariable("GITDESK_TEST_SHOTS", root + QStringLiteral("/shots"));
    QDir().mkpath(m_shots);
    qInfo().noquote() << "screenshots:" << QDir::toNativeSeparators(m_shots)
                      << "| font:" << QFontInfo(QApplication::font()).family();

    connect(&m_pump, &QTimer::timeout, this, &OperationsTest::pumpDialogs);
    m_pump.start(25);
}

void OperationsTest::init()
{
    ++m_caseNo;
    m_expected.clear();
    m_unexpected.clear();
    const QString base = m_tmp.path() + QStringLiteral("/case%1").arg(m_caseNo);
    m_remote = base + QStringLiteral("/remote.git");
    m_repo = base + QStringLiteral("/work");
    m_peer = base + QStringLiteral("/peer");
    QDir().mkpath(base);
    git(base, {QStringLiteral("init"), QStringLiteral("-q"), QStringLiteral("--bare"), m_remote});
    git(base, {QStringLiteral("clone"), QStringLiteral("-q"), m_remote, m_repo}, false); // "empty repository" warning
    commitFile(m_repo, QStringLiteral("a.txt"), "one\ntwo\nthree\nfour\nfive\n", QStringLiteral("Initial commit"));
    git(m_repo, {QStringLiteral("push"), QStringLiteral("-q"), QStringLiteral("-u"), QStringLiteral("origin"), QStringLiteral("main")});
    git(base, {QStringLiteral("clone"), QStringLiteral("-q"), m_remote, m_peer});

    QSettings().setValue(QStringLiteral("tab"), 1); // start on History: operations must bring the user where needed
    m_w = new MainWindow(m_repo, false);
    m_w->resize(1200, 800);
    m_w->show();
    QTRY_VERIFY_WITH_TIMEOUT(QDir(m_w->m_repo) == QDir(m_repo), 10000);
    QTRY_COMPARE_WITH_TIMEOUT(m_w->m_branch, QStringLiteral("main"), 10000);
    QTRY_VERIFY_WITH_TIMEOUT(!m_w->m_remotes.isEmpty(), 10000);
    QVERIFY(waitIdle());
}

void OperationsTest::cleanup()
{
    if (m_w) {
        waitIdle(10000);
        m_w->close();
        delete m_w;
        m_w = nullptr;
    }
    QStringList pending;
    for (const Expected &e : std::as_const(m_expected))
        pending << e.what;
    QVERIFY2(pending.isEmpty(), qPrintable(QStringLiteral("dialogs that never appeared: ") + pending.join(QStringLiteral(", "))));
    QVERIFY2(m_unexpected.isEmpty(), qPrintable(QStringLiteral("unexpected dialogs:\n  ") + m_unexpected.join(QStringLiteral("\n  "))));
}

// ───────────────────────────── helpers ─────────────────────────────

QString OperationsTest::git(const QString &dir, const QStringList &args, bool mustSucceed)
{
    QProcess p;
    p.setWorkingDirectory(dir);
    p.start(QStringLiteral("git"), args);
    p.waitForFinished(60000);
    const QString out = QString::fromUtf8(p.readAllStandardOutput()).trimmed();
    if (mustSucceed && (p.exitStatus() != QProcess::NormalExit || p.exitCode() != 0))
        qWarning().noquote() << "git" << args.join(QLatin1Char(' ')) << "failed:" << p.readAllStandardError();
    return out;
}

void OperationsTest::write(const QString &dir, const QString &rel, const QByteArray &data)
{
    const QString path = dir + QLatin1Char('/') + rel;
    QDir().mkpath(QFileInfo(path).path());
    QFile f(path);
    QVERIFY(f.open(QIODevice::WriteOnly));
    f.write(data);
}

QByteArray OperationsTest::read(const QString &dir, const QString &rel)
{
    QFile f(dir + QLatin1Char('/') + rel);
    return f.open(QIODevice::ReadOnly) ? f.readAll() : QByteArray();
}

void OperationsTest::commitFile(const QString &dir, const QString &rel, const QByteArray &data, const QString &msg)
{
    write(dir, rel, data);
    git(dir, {QStringLiteral("add"), QStringLiteral("--"), rel});
    git(dir, {QStringLiteral("commit"), QStringLiteral("-q"), QStringLiteral("-m"), msg});
}

bool OperationsTest::waitIdle(int timeoutMs)
{
    QElapsedTimer t;
    t.start();
    int calm = 0;
    while (t.elapsed() < timeoutMs) {
        QTest::qWait(40);
        const bool idle = m_w->m_opsRunning == 0 && m_w->m_git->runningCount() == 0 && !QApplication::activeModalWidget()
                          && !QApplication::activePopupWidget();
        calm = idle ? calm + 1 : 0;
        if (calm >= 6)
            return true;
    }
    qWarning() << "still busy after" << timeoutMs << "ms";
    return false;
}

bool OperationsTest::waitChanges(int count, int timeoutMs)
{
    QElapsedTimer t;
    t.start();
    while (t.elapsed() < timeoutMs) {
        m_w->refresh();
        if (waitIdle() && m_w->m_changes.size() == count)
            return true;
    }
    qWarning() << "changes:" << m_w->m_changes.size() << "expected" << count;
    return false;
}

void OperationsTest::setSummary(const QString &s)
{
    m_w->m_summary->setText(s);
}

int OperationsTest::changeIndex(const QString &path) const
{
    for (int i = 0; i < m_w->m_changes.size(); ++i)
        if (m_w->m_changes[i].path == path)
            return i;
    return -1;
}

QListWidgetItem *OperationsTest::changeItem(const QString &path) const
{
    const int idx = changeIndex(path);
    for (int i = 0; i < m_w->m_changesList->count(); ++i) {
        QListWidgetItem *it = m_w->m_changesList->item(i);
        if (idx >= 0 && it->data(Qt::UserRole).toInt() == idx) // group rows (folders, changelists) hold -1
            return it;
    }
    return nullptr;
}

// ───────────────────────────── dialog watcher ─────────────────────────────

QString OperationsTest::describe(QWidget *w)
{
    QString s = QStringLiteral("[%1] \"%2\"").arg(QString::fromLatin1(w->metaObject()->className()), w->windowTitle());
    if (auto *mb = qobject_cast<QMessageBox *>(w))
        s += QStringLiteral(": ") + mb->text().simplified();
    if (auto *menu = qobject_cast<QMenu *>(w)) {
        QStringList items;
        for (QAction *a : menu->actions())
            if (!a->isSeparator())
                items << a->text();
        s += QStringLiteral(": ") + items.join(QStringLiteral(" | "));
    }
    return s;
}

void OperationsTest::pumpDialogs()
{
    QWidget *d = QApplication::activePopupWidget();
    if (!d)
        d = QApplication::activeModalWidget();
    if (!d || !d->isVisible())
        return;
    // Let the dialog finish laying itself out before measuring and answering it.
    // Marked on the object itself: dialogs built on the stack often reuse the address of the previous one.
    if (!d->property("tst_seen").toBool()) {
        d->setProperty("tst_seen", true);
        QTimer::singleShot(80, d, [this, d] {
            if (!d->isVisible())
                return;
            const QString where = describe(d);
            checkClipping(d, where);
            shot(d, d->windowTitle().isEmpty() ? QString::fromLatin1(d->metaObject()->className()) : d->windowTitle());
            if (m_expected.isEmpty()) {
                m_unexpected << where;
                if (auto *menu = qobject_cast<QMenu *>(d))
                    menu->close();
                else if (auto *dlg = qobject_cast<QDialog *>(d))
                    dlg->reject();
                else
                    d->close();
                return;
            }
            const Expected e = m_expected.takeFirst();
            qInfo().noquote() << "  answering" << e.what << "->" << where;
            e.handler(d);
        });
    }
}

void OperationsTest::checkClipping(QWidget *root, const QString &where)
{
    for (QAbstractButton *b : root->findChildren<QAbstractButton *>()) {
        if (!b->isVisibleTo(root) || b->text().isEmpty())
            continue;
        const int need = b->sizeHint().width();
        if (b->width() + 1 < need)
            m_clipped << QStringLiteral("%1: button \"%2\" is %3 px wide, needs %4").arg(where, b->text()).arg(b->width()).arg(need);
    }
    for (QLabel *l : root->findChildren<QLabel *>()) {
        if (!l->isVisibleTo(root) || l->text().isEmpty() || l->wordWrap())
            continue;
        const int need = l->sizeHint().width();
        if (l->width() + 1 < need)
            m_clipped << QStringLiteral("%1: label \"%2\" is %3 px wide, needs %4")
                             .arg(where, l->text().left(60).simplified())
                             .arg(l->width())
                             .arg(need);
    }
}

void OperationsTest::shot(QWidget *w, const QString &name)
{
    QString safe = name;
    safe.replace(QRegularExpression(QStringLiteral("[^A-Za-z0-9._-]+")), QStringLiteral("_"));
    const QString file = QStringLiteral("%1/%2-%3-%4.png")
                             .arg(m_shots)
                             .arg(m_caseNo, 2, 10, QLatin1Char('0'))
                             .arg(++m_shotNo, 3, 10, QLatin1Char('0'))
                             .arg(safe.left(50));
    w->grab().save(file);
}

OperationsTest::Handler OperationsTest::clickMessageBox(QMessageBox::StandardButton b)
{
    return [b](QWidget *w) {
        auto *mb = qobject_cast<QMessageBox *>(w);
        QVERIFY2(mb, "expected a message box");
        QAbstractButton *button = mb->button(b);
        QVERIFY2(button, "message box has no such button");
        button->click();
    };
}

OperationsTest::Handler OperationsTest::chooseInInput(const QString &value)
{
    return [value](QWidget *w) {
        auto *in = qobject_cast<QInputDialog *>(w);
        QVERIFY2(in, "expected an input dialog");
        if (!in->comboBoxItems().isEmpty())
            QVERIFY2(in->comboBoxItems().contains(value), qPrintable(QStringLiteral("no item ") + value));
        in->setTextValue(value);
        QCOMPARE(in->textValue(), value);
        in->accept();
    };
}

OperationsTest::Handler OperationsTest::triggerMenu(const QString &text)
{
    return [text](QWidget *w) {
        auto *menu = qobject_cast<QMenu *>(w);
        QVERIFY2(menu, "expected a menu");
        for (QAction *a : menu->actions())
            if (a->text() == text) {
                menu->setActiveAction(a);
                QTest::keyClick(menu, Qt::Key_Return);
                return;
            }
        menu->close();
        QFAIL(qPrintable(QStringLiteral("menu has no item ") + text));
    };
}

OperationsTest::Handler OperationsTest::rejectDialog()
{
    return [](QWidget *w) {
        if (auto *d = qobject_cast<QDialog *>(w))
            d->reject();
        else
            w->close();
    };
}

// ───────────────────────────── tests ─────────────────────────────

void OperationsTest::commitCheckedFilesOnly()
{
    write(m_repo, QStringLiteral("a.txt"), "one\nTWO\nthree\nfour\nfive\n");
    write(m_repo, QStringLiteral("b.txt"), "new file\n");
    QVERIFY(waitChanges(2));
    QListWidgetItem *b = changeItem(QStringLiteral("b.txt"));
    QVERIFY(b);
    b->setCheckState(Qt::Unchecked);
    setSummary(QStringLiteral("Change a only"));
    QVERIFY(m_w->m_commitButton->isEnabled());
    m_w->commit();
    QVERIFY(waitIdle());
    QCOMPARE(git(m_repo, {QStringLiteral("log"), QStringLiteral("-1"), QStringLiteral("--format=%s")}), QStringLiteral("Change a only"));
    QCOMPARE(git(m_repo, {QStringLiteral("status"), QStringLiteral("--porcelain")}), QStringLiteral("?? b.txt"));
    QVERIFY(m_w->m_summary->text().isEmpty());
}

void OperationsTest::commitPickedLines()
{
    write(m_repo, QStringLiteral("a.txt"), "one\nTWO\nthree\nfour\nFIVE\n");
    QVERIFY(waitChanges(1));
    m_w->m_tabs->setCurrentIndex(0);
    QListWidgetItem *it = changeItem(QStringLiteral("a.txt"));
    QVERIFY(it);
    m_w->m_changesList->setCurrentItem(it);
    QTRY_COMPARE_WITH_TIMEOUT(m_w->m_diffPath, QStringLiteral("a.txt"), 10000);
    QTRY_VERIFY_WITH_TIMEOUT(m_w->m_diffRaw.contains(QStringLiteral("+FIVE")), 10000);
    // Leave the "five" -> "FIVE" change out.
    const QStringList lines = m_w->m_diffRaw.split(QLatin1Char('\n'));
    QSet<int> excluded;
    for (int i = 0; i < lines.size(); ++i)
        if (lines[i] == QLatin1String("-five") || lines[i] == QLatin1String("+FIVE"))
            excluded.insert(i);
    QCOMPARE(excluded.size(), 2);
    m_w->onExcludedLinesChanged(excluded);
    setSummary(QStringLiteral("Only TWO"));
    m_w->commit();
    QVERIFY(waitIdle());
    QCOMPARE(git(m_repo, {QStringLiteral("show"), QStringLiteral("HEAD:a.txt")}), QStringLiteral("one\nTWO\nthree\nfour\nfive"));
    QCOMPARE(read(m_repo, QStringLiteral("a.txt")), QByteArray("one\nTWO\nthree\nfour\nFIVE\n"));
}

void OperationsTest::amendLastCommit()
{
    commitFile(m_repo, QStringLiteral("c.txt"), "c\n", QStringLiteral("Add c (typo)"));
    m_w->refresh();
    QVERIFY(waitIdle());
    const QString count = git(m_repo, {QStringLiteral("rev-list"), QStringLiteral("--count"), QStringLiteral("HEAD")});
    m_w->m_amend->setChecked(true);
    QTRY_COMPARE_WITH_TIMEOUT(m_w->m_summary->text(), QStringLiteral("Add c (typo)"), 10000);
    setSummary(QStringLiteral("Add c"));
    QVERIFY(m_w->m_commitButton->isEnabled());
    m_w->commit();
    QVERIFY(waitIdle());
    QCOMPARE(git(m_repo, {QStringLiteral("log"), QStringLiteral("-1"), QStringLiteral("--format=%s")}), QStringLiteral("Add c"));
    QCOMPARE(git(m_repo, {QStringLiteral("rev-list"), QStringLiteral("--count"), QStringLiteral("HEAD")}), count);
    QVERIFY(!m_w->m_amend->isChecked());
}

void OperationsTest::undoLastCommit()
{
    const QString before = git(m_repo, {QStringLiteral("rev-parse"), QStringLiteral("HEAD")});
    commitFile(m_repo, QStringLiteral("c.txt"), "c\n", QStringLiteral("Add c\n\nWith a body"));
    m_w->refresh();
    QVERIFY(waitIdle());
    expect(QStringLiteral("undo confirmation"), clickMessageBox(QMessageBox::Yes));
    m_w->undoLastCommit();
    QVERIFY(waitIdle());
    QCOMPARE(git(m_repo, {QStringLiteral("rev-parse"), QStringLiteral("HEAD")}), before);
    QCOMPARE(m_w->m_summary->text(), QStringLiteral("Add c"));
    QCOMPARE(m_w->m_description->toPlainText(), QStringLiteral("With a body"));
    QCOMPARE(git(m_repo, {QStringLiteral("status"), QStringLiteral("--porcelain")}), QStringLiteral("A  c.txt"));
}

void OperationsTest::publishAndPushBranch()
{
    expect(QStringLiteral("new branch name"), chooseInInput(QStringLiteral("feature/x")));
    m_w->newBranch();
    QVERIFY(waitIdle());
    QCOMPARE(m_w->m_branch, QStringLiteral("feature/x"));
    commitFile(m_repo, QStringLiteral("f.txt"), "f\n", QStringLiteral("Feature"));
    m_w->refresh();
    QVERIFY(waitIdle());
    QVERIFY(!m_w->m_hasUpstream);
    m_w->push(); // publish
    QVERIFY(waitIdle());
    QCOMPARE(git(m_remote, {QStringLiteral("rev-parse"), QStringLiteral("feature/x")}),
             git(m_repo, {QStringLiteral("rev-parse"), QStringLiteral("HEAD")}));
    QVERIFY(m_w->m_hasUpstream);
    commitFile(m_repo, QStringLiteral("f.txt"), "f2\n", QStringLiteral("Feature 2"));
    m_w->refresh();
    QVERIFY(waitIdle());
    m_w->push();
    QVERIFY(waitIdle());
    QCOMPARE(git(m_remote, {QStringLiteral("rev-parse"), QStringLiteral("feature/x")}),
             git(m_repo, {QStringLiteral("rev-parse"), QStringLiteral("HEAD")}));
}

void OperationsTest::fetchAndPull()
{
    commitFile(m_peer, QStringLiteral("p.txt"), "p\n", QStringLiteral("From peer"));
    git(m_peer, {QStringLiteral("push"), QStringLiteral("-q")});
    const QString remoteHead = git(m_peer, {QStringLiteral("rev-parse"), QStringLiteral("HEAD")});
    m_w->fetch();
    QVERIFY(waitIdle());
    QCOMPARE(git(m_repo, {QStringLiteral("rev-parse"), QStringLiteral("origin/main")}), remoteHead);
    QTRY_COMPARE_WITH_TIMEOUT(m_w->m_behind, 1, 5000);
    m_w->pull();
    QVERIFY(waitIdle());
    QCOMPARE(git(m_repo, {QStringLiteral("rev-parse"), QStringLiteral("HEAD")}), remoteHead);
}

void OperationsTest::pullWhenBranchesDiverged()
{
    commitFile(m_peer, QStringLiteral("p.txt"), "p\n", QStringLiteral("From peer"));
    git(m_peer, {QStringLiteral("push"), QStringLiteral("-q")});
    commitFile(m_repo, QStringLiteral("mine.txt"), "m\n", QStringLiteral("Mine"));
    m_w->refresh();
    QVERIFY(waitIdle());
    m_w->pull();
    QVERIFY(waitIdle());
    // Both commits are now in the local branch.
    QVERIFY(QFile::exists(m_repo + QStringLiteral("/p.txt")));
    QVERIFY(QFile::exists(m_repo + QStringLiteral("/mine.txt")));
    git(m_repo, {QStringLiteral("merge-base"), QStringLiteral("--is-ancestor"), QStringLiteral("origin/main"), QStringLiteral("HEAD")});
}

void OperationsTest::createPushAndDeleteTags()
{
    // Create from the History context menu, annotated, pushed.
    m_w->m_tabs->setCurrentIndex(1);
    QTRY_VERIFY_WITH_TIMEOUT(m_w->m_historyList->count() > 0, 10000);
    const QRect r = m_w->m_historyList->visualItemRect(m_w->m_historyList->item(0));
    expect(QStringLiteral("history menu"), triggerMenu(QStringLiteral("Create tag…")));
    expect(QStringLiteral("create tag dialog"), [](QWidget *w) {
        w->findChild<QLineEdit *>()->setText(QStringLiteral("v1.0"));
        w->findChild<QPlainTextEdit *>()->setPlainText(QStringLiteral("Release 1.0"));
        QCheckBox *push = w->findChild<QCheckBox *>();
        QVERIFY(push && push->isVisible());
        push->setChecked(true);
        qobject_cast<QDialog *>(w)->accept();
    });
    m_w->historyContextMenu(r.center());
    QVERIFY(waitIdle());
    QCOMPARE(git(m_repo, {QStringLiteral("cat-file"), QStringLiteral("-t"), QStringLiteral("v1.0")}), QStringLiteral("tag"));
    QVERIFY(git(m_repo, {QStringLiteral("ls-remote"), QStringLiteral("--tags"), QStringLiteral("origin")}).contains(QStringLiteral("refs/tags/v1.0")));

    // A local tag pushed afterwards.
    git(m_repo, {QStringLiteral("tag"), QStringLiteral("local-only")});
    m_w->pushTag(QStringLiteral("local-only"));
    QVERIFY(waitIdle());
    QVERIFY(git(m_repo, {QStringLiteral("ls-remote"), QStringLiteral("--tags"), QStringLiteral("origin")}).contains(QStringLiteral("refs/tags/local-only")));

    // Delete here only: the remote keeps it.
    expect(QStringLiteral("delete tag (local)"), [](QWidget *w) { qobject_cast<QDialog *>(w)->accept(); });
    m_w->deleteTag(QStringLiteral("local-only"));
    QVERIFY(waitIdle());
    QVERIFY(git(m_repo, {QStringLiteral("tag"), QStringLiteral("-l"), QStringLiteral("local-only")}).isEmpty());
    QVERIFY(git(m_repo, {QStringLiteral("ls-remote"), QStringLiteral("--tags"), QStringLiteral("origin")}).contains(QStringLiteral("refs/tags/local-only")));

    // Delete here and on origin.
    expect(QStringLiteral("delete tag (both)"), [](QWidget *w) {
        QCheckBox *remote = w->findChild<QCheckBox *>();
        QVERIFY(remote && remote->isVisible());
        remote->setChecked(true);
        qobject_cast<QDialog *>(w)->accept();
    });
    m_w->deleteTag(QStringLiteral("v1.0"));
    QVERIFY(waitIdle());
    QVERIFY(git(m_repo, {QStringLiteral("tag"), QStringLiteral("-l"), QStringLiteral("v1.0")}).isEmpty());
    QVERIFY(!git(m_repo, {QStringLiteral("ls-remote"), QStringLiteral("--tags"), QStringLiteral("origin")}).contains(QStringLiteral("refs/tags/v1.0")));

    // "Push all tags" from the menu.
    git(m_repo, {QStringLiteral("tag"), QStringLiteral("t1")});
    git(m_repo, {QStringLiteral("tag"), QStringLiteral("t2")});
    m_w->m_actPushTags->trigger();
    QVERIFY(waitIdle());
    const QString tags = git(m_repo, {QStringLiteral("ls-remote"), QStringLiteral("--tags"), QStringLiteral("origin")});
    QVERIFY(tags.contains(QStringLiteral("refs/tags/t1")) && tags.contains(QStringLiteral("refs/tags/t2")));
}

void OperationsTest::deleteUnmergedBranch()
{
    git(m_repo, {QStringLiteral("switch"), QStringLiteral("-q"), QStringLiteral("-c"), QStringLiteral("scratch")});
    commitFile(m_repo, QStringLiteral("s.txt"), "s\n", QStringLiteral("Unmerged work"));
    git(m_repo, {QStringLiteral("switch"), QStringLiteral("-q"), QStringLiteral("main")});
    m_w->refresh();
    QVERIFY(waitIdle());
    QTRY_VERIFY_WITH_TIMEOUT(m_w->m_localBranches.contains(QStringLiteral("scratch")), 5000);
    expect(QStringLiteral("delete branch dialog"), [](QWidget *w) {
        auto *combo = w->findChild<QComboBox *>();
        QVERIFY(combo);
        combo->setCurrentText(QStringLiteral("scratch"));
        QCOMPARE(combo->currentText(), QStringLiteral("scratch"));
        QVERIFY(!w->findChild<QCheckBox *>()->isVisible()); // never pushed: nothing to delete on origin
        qobject_cast<QDialog *>(w)->accept();
    });
    expect(QStringLiteral("not merged warning"), clickMessageBox(QMessageBox::Yes));
    m_w->deleteBranch();
    QVERIFY(waitIdle());
    QVERIFY(git(m_repo, {QStringLiteral("branch"), QStringLiteral("--list"), QStringLiteral("scratch")}).isEmpty());
}

void OperationsTest::mergeConflictResolveAndCommit()
{
    git(m_repo, {QStringLiteral("switch"), QStringLiteral("-q"), QStringLiteral("-c"), QStringLiteral("other")});
    commitFile(m_repo, QStringLiteral("a.txt"), "one\nOTHER\nthree\nfour\nfive\n", QStringLiteral("Other side"));
    git(m_repo, {QStringLiteral("switch"), QStringLiteral("-q"), QStringLiteral("main")});
    commitFile(m_repo, QStringLiteral("a.txt"), "one\nMAIN\nthree\nfour\nfive\n", QStringLiteral("Main side"));
    m_w->refresh();
    QVERIFY(waitIdle());
    expect(QStringLiteral("branch to merge"), chooseInInput(QStringLiteral("other")));
    expect(QStringLiteral("merge conflicts notice"), [](QWidget *w) {
        auto *mb = qobject_cast<QMessageBox *>(w);
        QVERIFY(mb && mb->icon() == QMessageBox::Information);
        QVERIFY(mb->detailedText().contains(QStringLiteral("CONFLICT")));
        mb->button(QMessageBox::Ok)->click();
    });
    m_w->mergeBranch();
    QVERIFY(waitIdle());
    QTRY_VERIFY_WITH_TIMEOUT(m_w->m_operation == MainWindow::Operation::Merge, 5000);
    QTRY_COMPARE_WITH_TIMEOUT(m_w->conflictCount(), 1, 5000);
    QCOMPARE(m_w->m_tabs->currentIndex(), 0); // taken to Changes, where the banner and the files are
    QVERIFY(m_w->m_opBanner->isVisible());
    m_w->resolveConflict(QStringLiteral("a.txt"), MainWindow::ConflictResolution::Theirs);
    QVERIFY(waitIdle());
    QTRY_COMPARE_WITH_TIMEOUT(m_w->conflictCount(), 0, 5000);
    QVERIFY(!m_w->m_summary->text().isEmpty()); // prefilled from MERGE_MSG
    m_w->commit();
    QVERIFY(waitIdle());
    QVERIFY(!QFile::exists(m_repo + QStringLiteral("/.git/MERGE_HEAD")));
    QCOMPARE(git(m_repo, {QStringLiteral("rev-list"), QStringLiteral("--parents"), QStringLiteral("-n1"), QStringLiteral("HEAD")}).split(QLatin1Char(' ')).size(), 3);
    QCOMPARE(read(m_repo, QStringLiteral("a.txt")), QByteArray("one\nOTHER\nthree\nfour\nfive\n"));
    QTRY_VERIFY_WITH_TIMEOUT(m_w->m_operation == MainWindow::Operation::None, 5000);
}

void OperationsTest::cherryPickFromBranch()
{
    git(m_repo, {QStringLiteral("switch"), QStringLiteral("-q"), QStringLiteral("-c"), QStringLiteral("side")});
    commitFile(m_repo, QStringLiteral("s1.txt"), "1\n", QStringLiteral("Side 1"));
    commitFile(m_repo, QStringLiteral("s2.txt"), "2\n", QStringLiteral("Side 2"));
    git(m_repo, {QStringLiteral("switch"), QStringLiteral("-q"), QStringLiteral("main")});
    m_w->refresh();
    QVERIFY(waitIdle());
    expect(QStringLiteral("branch to take commits from"), chooseInInput(QStringLiteral("side")));
    expect(QStringLiteral("commit picker"), [](QWidget *w) {
        auto *list = w->findChild<QListWidget *>();
        QVERIFY(list && list->count() == 2);
        for (int i = 0; i < list->count(); ++i)
            list->item(i)->setCheckState(Qt::Checked);
        qobject_cast<QDialog *>(w)->accept();
    });
    m_w->cherryPickFromBranch();
    QVERIFY(waitIdle());
    QCOMPARE(git(m_repo, {QStringLiteral("log"), QStringLiteral("-2"), QStringLiteral("--format=%s")}), QStringLiteral("Side 2\nSide 1"));
}

void OperationsTest::rebaseOntoBranch()
{
    commitFile(m_repo, QStringLiteral("m.txt"), "m\n", QStringLiteral("Main moves on"));
    git(m_repo, {QStringLiteral("switch"), QStringLiteral("-q"), QStringLiteral("-c"), QStringLiteral("topic"), QStringLiteral("HEAD~1")});
    commitFile(m_repo, QStringLiteral("t.txt"), "t\n", QStringLiteral("Topic work"));
    m_w->refresh();
    QVERIFY(waitIdle());
    QTRY_COMPARE_WITH_TIMEOUT(m_w->m_branch, QStringLiteral("topic"), 5000);
    expect(QStringLiteral("rebase onto"), chooseInInput(QStringLiteral("main")));
    expect(QStringLiteral("rebase confirmation"), clickMessageBox(QMessageBox::Yes));
    m_w->rebaseOnto();
    QVERIFY(waitIdle());
    QProcess p;
    p.setWorkingDirectory(m_repo);
    p.start(QStringLiteral("git"), {QStringLiteral("merge-base"), QStringLiteral("--is-ancestor"), QStringLiteral("main"), QStringLiteral("topic")});
    p.waitForFinished();
    QCOMPARE(p.exitCode(), 0);
    QCOMPARE(git(m_repo, {QStringLiteral("log"), QStringLiteral("-1"), QStringLiteral("--format=%s")}), QStringLiteral("Topic work"));
}

void OperationsTest::revertFromHistoryMenu()
{
    commitFile(m_repo, QStringLiteral("r.txt"), "r\n", QStringLiteral("To be reverted"));
    m_w->refresh();
    QVERIFY(waitIdle());
    m_w->m_tabs->setCurrentIndex(1);
    QTRY_VERIFY_WITH_TIMEOUT(m_w->m_historyList->count() >= 2, 10000);
    QTRY_COMPARE_WITH_TIMEOUT(m_w->m_historyList->item(0)->data(Qt::UserRole).toString(),
                              git(m_repo, {QStringLiteral("rev-parse"), QStringLiteral("HEAD")}), 10000);
    const QRect r = m_w->m_historyList->visualItemRect(m_w->m_historyList->item(0));
    expect(QStringLiteral("history menu"), triggerMenu(QStringLiteral("Revert this commit")));
    expect(QStringLiteral("revert confirmation"), clickMessageBox(QMessageBox::Yes));
    m_w->historyContextMenu(r.center());
    QVERIFY(waitIdle());
    QVERIFY(!QFile::exists(m_repo + QStringLiteral("/r.txt")));
    QVERIFY(git(m_repo, {QStringLiteral("log"), QStringLiteral("-1"), QStringLiteral("--format=%s")}).startsWith(QStringLiteral("Revert")));
}

void OperationsTest::stashAndRestore()
{
    write(m_repo, QStringLiteral("a.txt"), "changed\n");
    write(m_repo, QStringLiteral("new.txt"), "untracked\n");
    QVERIFY(waitChanges(2));
    m_w->stash();
    QVERIFY(waitIdle());
    QVERIFY(git(m_repo, {QStringLiteral("status"), QStringLiteral("--porcelain")}).isEmpty());
    QVERIFY(waitChanges(0));
    m_w->stashPop();
    QVERIFY(waitIdle());
    QCOMPARE(read(m_repo, QStringLiteral("a.txt")), QByteArray("changed\n"));
    QVERIFY(QFile::exists(m_repo + QStringLiteral("/new.txt")));
    QVERIFY(waitChanges(2));
}

void OperationsTest::discardTrackedChanges()
{
    write(m_repo, QStringLiteral("a.txt"), "garbage\n");
    QVERIFY(waitChanges(1));
    expect(QStringLiteral("discard confirmation"), clickMessageBox(QMessageBox::Yes));
    m_w->discardChanges({changeIndex(QStringLiteral("a.txt"))});
    QVERIFY(waitIdle());
    QCOMPARE(read(m_repo, QStringLiteral("a.txt")), QByteArray("one\ntwo\nthree\nfour\nfive\n"));
    QVERIFY(waitChanges(0));
}

void OperationsTest::forcePushAfterUndo()
{
    commitFile(m_repo, QStringLiteral("w.txt"), "wrong\n", QStringLiteral("Wrong"));
    m_w->refresh();
    QVERIFY(waitIdle());
    m_w->push();
    QVERIFY(waitIdle());
    expect(QStringLiteral("undo pushed commit"), clickMessageBox(QMessageBox::Yes));
    m_w->undoLastCommit();
    QVERIFY(waitIdle());
    git(m_repo, {QStringLiteral("reset"), QStringLiteral("-q"), QStringLiteral("--hard")});
    commitFile(m_repo, QStringLiteral("w.txt"), "right\n", QStringLiteral("Right"));
    m_w->refresh();
    QVERIFY(waitIdle());
    expect(QStringLiteral("force push confirmation"), clickMessageBox(QMessageBox::Yes));
    m_w->forcePush();
    QVERIFY(waitIdle());
    QCOMPARE(git(m_remote, {QStringLiteral("rev-parse"), QStringLiteral("main")}), git(m_repo, {QStringLiteral("rev-parse"), QStringLiteral("HEAD")}));
}

void OperationsTest::dialogsAndWindowLayout()
{
    // Open the remaining dialogs once, so they are measured and photographed, then close them.
    commitFile(m_repo, QStringLiteral("x.txt"), "x\n", QStringLiteral("A commit with a fairly long subject line to see how it fits"));
    write(m_repo, QStringLiteral("deep/folder/structure/file.txt"), "y\n");
    git(m_repo, {QStringLiteral("tag"), QStringLiteral("v9.9.9")});
    QVERIFY(waitChanges(1));

    const QString head = git(m_repo, {QStringLiteral("rev-parse"), QStringLiteral("HEAD")});
    expect(QStringLiteral("create tag"), rejectDialog());
    m_w->createTag(head);
    expect(QStringLiteral("delete tag"), rejectDialog());
    m_w->deleteTag(QStringLiteral("v9.9.9"));
    expect(QStringLiteral("new branch"), rejectDialog());
    m_w->newBranch();
    expect(QStringLiteral("repository git settings"), rejectDialog());
    m_w->editGitConfig(false);
    expect(QStringLiteral("global git settings"), rejectDialog());
    m_w->editGitConfig(true);
    expect(QStringLiteral("accounts"), rejectDialog());
    m_w->m_actAccounts->trigger();
    expect(QStringLiteral("clone"), rejectDialog());
    m_w->cloneRepository();
    expect(QStringLiteral("add remote"), rejectDialog());
    m_w->m_remotes.clear(); // pretend there is none
    m_w->addRemote();
    m_w->refresh();
    expect(QStringLiteral("abort question"), clickMessageBox(QMessageBox::No));
    m_w->m_operation = MainWindow::Operation::Rebase;
    m_w->abortOperation();
    m_w->m_operation = MainWindow::Operation::None;
    expect(QStringLiteral("publish to hosting"), [](QWidget *w) {
        if (auto *mb = qobject_cast<QMessageBox *>(w)) { // e.g. "connect an account first?": say no
            for (auto b : {QMessageBox::No, QMessageBox::Cancel, QMessageBox::Close, QMessageBox::Ok})
                if (QAbstractButton *button = mb->button(b)) {
                    button->click();
                    return;
                }
            mb->reject();
            return;
        }
        qobject_cast<QDialog *>(w)->reject();
    });
    m_w->publishToHosting();
    QTRY_VERIFY_WITH_TIMEOUT(m_expected.isEmpty(), 30000); // git's saved sign-ins are looked up first
    QVERIFY(waitIdle());

    // Main window: both tabs, light and dark.
    for (int theme : {1, 2}) {
        m_w->setTheme(static_cast<Theme::Mode>(theme));
        for (int tab : {0, 1}) {
            m_w->m_tabs->setCurrentIndex(tab);
            QVERIFY(waitIdle());
            QTest::qWait(200);
            checkClipping(m_w, QStringLiteral("main window (tab %1, theme %2)").arg(tab).arg(theme));
            shot(m_w, QStringLiteral("main-tab%1-theme%2").arg(tab).arg(theme));
        }
    }
    m_w->setTheme(Theme::Mode::Light);

    if (!m_clipped.isEmpty())
        qWarning().noquote() << "clipped text:\n  " + m_clipped.join(QStringLiteral("\n  "));
    QVERIFY2(m_clipped.isEmpty(), "some text is clipped, see the warnings above");
}

// The old Delete tag message box: custom buttons with long labels came out clipped on Windows.
// Make sure the check used above notices that kind of problem on this platform.
void OperationsTest::clippingCheckWorks()
{
    QMessageBox box(QMessageBox::Question, QStringLiteral("Delete tag"), QStringLiteral("Delete tag \"v1\"?"), QMessageBox::NoButton, m_w);
    box.addButton(QStringLiteral("Delete locally"), QMessageBox::AcceptRole);
    box.addButton(QStringLiteral("Delete here and on origin"), QMessageBox::AcceptRole);
    box.addButton(QMessageBox::Cancel);
    const QStringList before = m_clipped;
    expect(QStringLiteral("old delete tag box"), rejectDialog());
    box.exec();
    QVERIFY(waitIdle());
    const QStringList found = m_clipped.mid(before.size());
    m_clipped = before;
    QVERIFY2(found.size() == 2, qPrintable(QStringLiteral("the clipping check missed the clipped buttons: ") + found.join(QStringLiteral("; "))));
}

void OperationsTest::switchingRepositoryClearsTheOldOne()
{
    // Repository A (the case's repo): a changed file, selected, with a message being written.
    write(m_repo, QStringLiteral("a.txt"), "changed in A\n");
    QVERIFY(waitChanges(1));
    m_w->m_tabs->setCurrentIndex(0);
    m_w->m_changesList->setCurrentItem(changeItem(QStringLiteral("a.txt")));
    QTRY_COMPARE_WITH_TIMEOUT(m_w->m_diffPath, QStringLiteral("a.txt"), 10000);
    setSummary(QStringLiteral("Message for A"));

    // Repository B: clean, and one with its own change.
    const QString b = m_tmp.path() + QStringLiteral("/case%1/b").arg(m_caseNo);
    git(m_tmp.path(), {QStringLiteral("init"), QStringLiteral("-q"), b});
    commitFile(b, QStringLiteral("readme.txt"), "b\n", QStringLiteral("B start"));

    m_w->openRepository(b);
    QVERIFY(waitIdle());
    QTRY_COMPARE_WITH_TIMEOUT(m_w->m_branch, QStringLiteral("main"), 5000);
    QVERIFY(m_w->m_changes.isEmpty());
    QCOMPARE(m_w->m_changesList->count(), 0);
    QVERIFY(m_w->m_diffPath.isEmpty());
    QCOMPARE(m_w->m_tabs->tabText(0), QStringLiteral("Changes"));
    QCOMPARE(m_w->m_selectAll->text(), QStringLiteral("0 changed files"));
    QVERIFY(!m_w->m_commitButton->isEnabled());
    QVERIFY(m_w->m_opBanner->isHidden());
    QVERIFY2(m_w->m_summary->text().isEmpty(), qPrintable(QStringLiteral("summary still: ") + m_w->m_summary->text()));
    shot(m_w, QStringLiteral("switched-to-clean-B"));

    write(b, QStringLiteral("readme.txt"), "b changed\n");
    QVERIFY(waitChanges(1));
    QCOMPARE(m_w->m_changes.first().path, QStringLiteral("readme.txt"));
    QCOMPARE(m_w->m_selectAll->text(), QStringLiteral("1 changed file"));

    // Back to A: its files and its unfinished message come back.
    m_w->openRepository(m_repo);
    QVERIFY(waitIdle());
    QVERIFY(waitChanges(1));
    QCOMPARE(m_w->m_changes.first().path, QStringLiteral("a.txt"));
    QCOMPARE(m_w->m_summary->text(), QStringLiteral("Message for A"));

    // A repository with several changes, then a clean one: the count must follow (it stayed at "N").
    write(m_repo, QStringLiteral("x1.txt"), "1\n");
    write(m_repo, QStringLiteral("x2.txt"), "2\n");
    QVERIFY(waitChanges(3));
    QCOMPARE(m_w->m_selectAll->text(), QStringLiteral("3 changed files"));
    git(b, {QStringLiteral("checkout"), QStringLiteral("--"), QStringLiteral("readme.txt")});
    m_w->openRepository(b);
    QVERIFY(waitIdle());
    QVERIFY(m_w->m_changes.isEmpty());
    QCOMPARE(m_w->m_selectAll->text(), QStringLiteral("0 changed files"));
    QCOMPARE(m_w->m_tabs->tabText(0), QStringLiteral("Changes"));
}


// ───────────────────────────── GitHub Desktop parity ─────────────────────────────

namespace {
QStringList lines(const QString &s)
{
    return s.split(QLatin1Char('\n'));
}
} // namespace

void OperationsTest::switchBranchLeavesChanges()
{
    git(m_repo, {QStringLiteral("branch"), QStringLiteral("other")});
    write(m_repo, QStringLiteral("a.txt"), "work in progress\n");
    write(m_repo, QStringLiteral("wip.txt"), "new\n");
    QVERIFY(waitChanges(2));
    expect(QStringLiteral("switch branch question"), [](QWidget *w) {
        const auto radios = w->findChildren<QRadioButton *>();
        QCOMPARE(radios.size(), 2);
        QVERIFY(radios[0]->isChecked()); // "leave my changes" is the default
        QVERIFY(radios[0]->text().contains(QStringLiteral("main")));
        qobject_cast<QDialog *>(w)->accept();
    });
    m_w->switchBranch(QStringLiteral("other"));
    QVERIFY(waitIdle());
    QTRY_COMPARE_WITH_TIMEOUT(m_w->m_branch, QStringLiteral("other"), 5000);
    QVERIFY(git(m_repo, {QStringLiteral("status"), QStringLiteral("--porcelain")}).isEmpty());
    QVERIFY(git(m_repo, {QStringLiteral("stash"), QStringLiteral("list")}).contains(QStringLiteral("changes left on main")));

    // Back on main: offered back.
    expect(QStringLiteral("restore left changes"), clickMessageBox(QMessageBox::Yes));
    m_w->switchBranch(QStringLiteral("main"));
    QVERIFY(waitIdle());
    QTRY_VERIFY_WITH_TIMEOUT(git(m_repo, {QStringLiteral("stash"), QStringLiteral("list")}).isEmpty(), 10000);
    QVERIFY(waitIdle());
    QCOMPARE(read(m_repo, QStringLiteral("a.txt")), QByteArray("work in progress\n"));
    QVERIFY(QFile::exists(m_repo + QStringLiteral("/wip.txt")));
}

void OperationsTest::switchBranchBringsChanges()
{
    git(m_repo, {QStringLiteral("branch"), QStringLiteral("other")});
    write(m_repo, QStringLiteral("a.txt"), "carried\n");
    QVERIFY(waitChanges(1));
    expect(QStringLiteral("switch branch question"), [](QWidget *w) {
        w->findChildren<QRadioButton *>().at(1)->setChecked(true);
        qobject_cast<QDialog *>(w)->accept();
    });
    m_w->switchBranch(QStringLiteral("other"));
    QVERIFY(waitIdle());
    QTRY_COMPARE_WITH_TIMEOUT(m_w->m_branch, QStringLiteral("other"), 5000);
    QCOMPARE(read(m_repo, QStringLiteral("a.txt")), QByteArray("carried\n"));
    QVERIFY(git(m_repo, {QStringLiteral("stash"), QStringLiteral("list")}).isEmpty());

    // Cancel leaves everything as it was.
    expect(QStringLiteral("switch branch question"), rejectDialog());
    m_w->switchBranch(QStringLiteral("main"));
    QVERIFY(waitIdle());
    QCOMPARE(m_w->m_branch, QStringLiteral("other"));
}

void OperationsTest::stashManager()
{
    write(m_repo, QStringLiteral("a.txt"), "first stash\n");
    git(m_repo, {QStringLiteral("stash"), QStringLiteral("push"), QStringLiteral("-q"), QStringLiteral("-m"), QStringLiteral("older")});
    write(m_repo, QStringLiteral("a.txt"), "second stash\n");
    git(m_repo, {QStringLiteral("stash"), QStringLiteral("push"), QStringLiteral("-q"), QStringLiteral("-m"), QStringLiteral("newer")});
    m_w->refresh();
    QVERIFY(waitIdle());

    // Restore the older one: applied and removed, the newer one stays.
    expect(QStringLiteral("stashes dialog"), [this](QWidget *w) {
        auto *list = w->findChild<QListWidget *>(QStringLiteral("stashList"));
        QVERIFY(list);
        QTRY_COMPARE_WITH_TIMEOUT(list->count(), 2, 10000);
        QVERIFY(list->item(0)->text().contains(QStringLiteral("newer")));
        auto *view = w->findChild<QPlainTextEdit *>();
        QTRY_VERIFY_WITH_TIMEOUT(view && view->toPlainText().contains(QStringLiteral("second stash")), 10000);
        shot(w, QStringLiteral("stashes"));
        list->setCurrentRow(1);
        for (QPushButton *b : w->findChildren<QPushButton *>())
            if (b->text() == QStringLiteral("Restore"))
                b->click();
        QTRY_COMPARE_WITH_TIMEOUT(list->count(), 1, 10000);
        qobject_cast<QDialog *>(w)->reject();
    });
    m_w->showStashes();
    QVERIFY(waitIdle());
    QCOMPARE(read(m_repo, QStringLiteral("a.txt")), QByteArray("first stash\n"));
    QCOMPARE(lines(git(m_repo, {QStringLiteral("stash"), QStringLiteral("list")})).size(), 1);

    // Drop the other one, after confirming.
    expect(QStringLiteral("stashes dialog"), [](QWidget *w) {
        auto *list = w->findChild<QListWidget *>(QStringLiteral("stashList"));
        QTRY_COMPARE_WITH_TIMEOUT(list->count(), 1, 10000);
        for (QPushButton *b : w->findChildren<QPushButton *>())
            if (b->text() == QStringLiteral("Drop…"))
                b->click();
        QTRY_COMPARE_WITH_TIMEOUT(list->count(), 0, 10000);
        qobject_cast<QDialog *>(w)->reject();
    });
    expect(QStringLiteral("drop confirmation"), clickMessageBox(QMessageBox::Yes));
    m_w->showStashes();
    QVERIFY(waitIdle());
    QVERIFY(git(m_repo, {QStringLiteral("stash"), QStringLiteral("list")}).isEmpty());
}

void OperationsTest::renameBranchOnRemote()
{
    git(m_repo, {QStringLiteral("switch"), QStringLiteral("-q"), QStringLiteral("-c"), QStringLiteral("feat")});
    git(m_repo, {QStringLiteral("push"), QStringLiteral("-q"), QStringLiteral("-u"), QStringLiteral("origin"), QStringLiteral("feat")});
    m_w->refresh();
    QVERIFY(waitIdle());
    QTRY_VERIFY_WITH_TIMEOUT(m_w->m_branch == QStringLiteral("feat") && m_w->m_hasUpstream, 5000);
    expect(QStringLiteral("rename dialog"), [](QWidget *w) {
        w->findChild<QLineEdit *>()->setText(QStringLiteral("feat-renamed"));
        QCheckBox *remote = w->findChild<QCheckBox *>();
        QVERIFY(remote && remote->isVisible() && remote->isChecked());
        qobject_cast<QDialog *>(w)->accept();
    });
    m_w->renameBranch();
    QTRY_VERIFY_WITH_TIMEOUT(!git(m_remote, {QStringLiteral("branch"), QStringLiteral("--list"), QStringLiteral("feat")}).contains(QStringLiteral("feat")), 15000);
    QVERIFY(waitIdle());
    QCOMPARE(m_w->m_branch, QStringLiteral("feat-renamed"));
    QVERIFY(git(m_remote, {QStringLiteral("branch"), QStringLiteral("--list"), QStringLiteral("feat-renamed")}).contains(QStringLiteral("feat-renamed")));
    QCOMPARE(git(m_repo, {QStringLiteral("rev-parse"), QStringLiteral("--abbrev-ref"), QStringLiteral("@{u}")}), QStringLiteral("origin/feat-renamed"));
}

void OperationsTest::deleteBranchFromPicker()
{
    for (const char *b : {"aaa", "old-work", "zzz"})
        git(m_repo, {QStringLiteral("branch"), QString::fromLatin1(b)});
    m_w->refresh();
    QVERIFY(waitIdle());
    QTRY_VERIFY_WITH_TIMEOUT(m_w->m_localBranches.contains(QStringLiteral("old-work")), 5000);

    // Right-clicks a row of the open picker.
    auto rightClick = [](const QString &branch) {
        return [branch](QWidget *w) {
            auto *list = w->findChild<QListWidget *>();
            QVERIFY(list);
            const QList<QListWidgetItem *> rows = list->findItems(branch, Qt::MatchExactly);
            QCOMPARE(rows.size(), 1);
            emit list->customContextMenuRequested(list->visualItemRect(rows.first()).center());
        };
    };

    // The branch in use cannot be deleted.
    expect(QStringLiteral("branch picker"), rightClick(QStringLiteral("main")));
    expect(QStringLiteral("menu of the current branch"), [this](QWidget *w) {
        auto *menu = qobject_cast<QMenu *>(w);
        QVERIFY(menu);
        QVERIFY(!menu->actions().last()->isEnabled());
        menu->close();
        m_w->m_branchPopup->hide();
    });
    m_w->showBranchPopup();
    QTRY_VERIFY_WITH_TIMEOUT(m_expected.isEmpty(), 10000);
    QVERIFY(waitIdle());

    // Any other one: the dialog starts on the branch that was clicked.
    m_w->m_branchPopup->setProperty("tst_seen", false); // the same popup is shown again
    expect(QStringLiteral("branch picker"), rightClick(QStringLiteral("old-work")));
    expect(QStringLiteral("branch menu"), triggerMenu(QStringLiteral("Delete branch…")));
    expect(QStringLiteral("delete branch dialog"), [](QWidget *w) {
        auto *combo = w->findChild<QComboBox *>();
        QVERIFY(combo);
        QCOMPARE(combo->currentText(), QStringLiteral("old-work"));
        qobject_cast<QDialog *>(w)->accept();
    });
    m_w->showBranchPopup();
    QTRY_VERIFY_WITH_TIMEOUT(m_expected.isEmpty(), 10000);
    QVERIFY(waitIdle());
    QCOMPARE(git(m_repo, {QStringLiteral("branch"), QStringLiteral("--format=%(refname:short)")}).split(QLatin1Char('\n')),
             QStringList({QStringLiteral("aaa"), QStringLiteral("main"), QStringLiteral("zzz")}));
}

void OperationsTest::pickerShowsLocalAndRemoteBranches()
{
    // On the remote only (one with a slash in its name), on this computer only, and tracking a deleted branch.
    git(m_peer, {QStringLiteral("push"), QStringLiteral("-q"), QStringLiteral("origin"), QStringLiteral("HEAD:refs/heads/feature/login"),
                 QStringLiteral("HEAD:refs/heads/gone")});
    git(m_repo, {QStringLiteral("fetch"), QStringLiteral("-q")});
    git(m_repo, {QStringLiteral("branch"), QStringLiteral("draft")});
    git(m_repo, {QStringLiteral("branch"), QStringLiteral("--track"), QStringLiteral("gone"), QStringLiteral("origin/gone")});
    git(m_repo, {QStringLiteral("update-ref"), QStringLiteral("-d"), QStringLiteral("refs/remotes/origin/gone")});
    m_w->refresh();
    QVERIFY(waitIdle());
    QTRY_VERIFY_WITH_TIMEOUT(m_w->m_localBranches.contains(QStringLiteral("draft")), 5000);

    auto rows = [](QWidget *popup) { // visible rows as "text|note"
        QStringList out;
        auto *list = popup->findChild<QListWidget *>();
        for (int i = 0; i < list->count(); ++i)
            if (!list->item(i)->isHidden())
                out << list->item(i)->text() + QLatin1Char('|') + list->item(i)->data(Qt::UserRole + 1).toString();
        return out;
    };
    expect(QStringLiteral("branch picker"), [this, rows](QWidget *w) {
        QCOMPARE(rows(w), QStringList({QStringLiteral("Local branches|"), QStringLiteral("draft|local only"), QStringLiteral("gone|not on origin"),
                                       QStringLiteral("main|origin/main"), QStringLiteral("Remote branches|"),
                                       QStringLiteral("origin/feature/login|")}));
        auto *list = w->findChild<QListWidget *>();
        QCOMPARE(list->currentItem()->text(), QStringLiteral("main"));
        QCOMPARE(list->verticalScrollBar()->maximum(), 0); // a short list fits: its first group title stays in view
        auto *filter = w->findChild<QLineEdit *>();
        QTest::keyClick(filter, Qt::Key_Down); // over the group title
        QCOMPARE(list->currentItem()->text(), QStringLiteral("origin/feature/login"));
        filter->setText(QStringLiteral("login")); // a group without matches goes away with its title
        QCOMPARE(rows(w), QStringList({QStringLiteral("Remote branches|"), QStringLiteral("origin/feature/login|")}));
        QTest::keyClick(filter, Qt::Key_Return);
    });
    m_w->showBranchPopup();
    QTRY_VERIFY_WITH_TIMEOUT(m_expected.isEmpty(), 10000);
    QVERIFY(waitIdle());
    // Picking a remote branch makes a local one that tracks it.
    QTRY_COMPARE_WITH_TIMEOUT(m_w->m_branch, QStringLiteral("feature/login"), 10000);
    QCOMPARE(git(m_repo, {QStringLiteral("rev-parse"), QStringLiteral("--abbrev-ref"), QStringLiteral("@{upstream}")}),
             QStringLiteral("origin/feature/login"));
    QVERIFY(waitIdle());
}

void OperationsTest::deleteBranchOnRemote()
{
    git(m_repo, {QStringLiteral("branch"), QStringLiteral("gone")});
    git(m_repo, {QStringLiteral("push"), QStringLiteral("-q"), QStringLiteral("-u"), QStringLiteral("origin"), QStringLiteral("gone")});
    m_w->refresh();
    QVERIFY(waitIdle());
    QTRY_VERIFY_WITH_TIMEOUT(m_w->m_localBranches.contains(QStringLiteral("gone")), 5000);
    expect(QStringLiteral("delete branch dialog"), [](QWidget *w) {
        auto *combo = w->findChild<QComboBox *>();
        combo->setCurrentText(QStringLiteral("gone"));
        QCheckBox *remote = w->findChild<QCheckBox *>();
        QVERIFY(remote && remote->isVisible() && !remote->isChecked());
        QVERIFY(remote->text().contains(QStringLiteral("origin")));
        remote->setChecked(true);
        qobject_cast<QDialog *>(w)->accept();
    });
    m_w->deleteBranch();
    QTRY_VERIFY_WITH_TIMEOUT(git(m_remote, {QStringLiteral("branch"), QStringLiteral("--list"), QStringLiteral("gone")}).isEmpty(), 15000);
    QVERIFY(waitIdle());
    QVERIFY(git(m_repo, {QStringLiteral("branch"), QStringLiteral("--list"), QStringLiteral("gone")}).isEmpty());
}

void OperationsTest::discardSelectedLines()
{
    write(m_repo, QStringLiteral("a.txt"), "one\nTWO\nthree\nfour\nfive\nsix\n");
    QVERIFY(waitChanges(1));
    m_w->m_tabs->setCurrentIndex(0);
    m_w->m_changesList->setCurrentItem(changeItem(QStringLiteral("a.txt")));
    auto indexesOf = [this](const QStringList &wanted) {
        QSet<int> s;
        const QStringList l = lines(m_w->m_diffRaw);
        for (int i = 0; i < l.size(); ++i)
            if (wanted.contains(l[i]))
                s.insert(i);
        return s;
    };
    QTRY_VERIFY_WITH_TIMEOUT(m_w->m_diffRaw.contains(QStringLiteral("+six")), 10000);

    // An added line only.
    expect(QStringLiteral("discard lines confirmation"), clickMessageBox(QMessageBox::Yes));
    m_w->discardLines(indexesOf({QStringLiteral("+six")}));
    QVERIFY(waitIdle());
    QCOMPARE(read(m_repo, QStringLiteral("a.txt")), QByteArray("one\nTWO\nthree\nfour\nfive\n"));

    // A changed line; another change stays.
    write(m_repo, QStringLiteral("a.txt"), "one\nTWO\nthree\nfour\nFIVE\n");
    m_w->refresh();
    QTRY_VERIFY_WITH_TIMEOUT(m_w->m_diffRaw.contains(QStringLiteral("+FIVE")), 10000);
    expect(QStringLiteral("discard lines confirmation"), clickMessageBox(QMessageBox::Yes));
    m_w->discardLines(indexesOf({QStringLiteral("-two"), QStringLiteral("+TWO")}));
    QVERIFY(waitIdle());
    QCOMPARE(read(m_repo, QStringLiteral("a.txt")), QByteArray("one\ntwo\nthree\nfour\nFIVE\n"));

    // Removed lines come back.
    write(m_repo, QStringLiteral("a.txt"), "one\nfive\n");
    m_w->refresh();
    QTRY_VERIFY_WITH_TIMEOUT(m_w->m_diffRaw.contains(QStringLiteral("-three")), 10000);
    expect(QStringLiteral("discard lines confirmation"), clickMessageBox(QMessageBox::Yes));
    m_w->discardLines(indexesOf({QStringLiteral("-three")}));
    QVERIFY(waitIdle());
    QCOMPARE(read(m_repo, QStringLiteral("a.txt")), QByteArray("one\nthree\nfive\n"));

    // Answering No changes nothing.
    QTRY_VERIFY_WITH_TIMEOUT(m_w->m_diffRaw.contains(QStringLiteral("-two")), 10000);
    expect(QStringLiteral("discard lines confirmation"), clickMessageBox(QMessageBox::No));
    m_w->discardLines(indexesOf({QStringLiteral("-two")}));
    QVERIFY(waitIdle());
    QCOMPARE(read(m_repo, QStringLiteral("a.txt")), QByteArray("one\nthree\nfive\n"));
}

void OperationsTest::diffOptions()
{
    QByteArray big;
    for (int i = 1; i <= 40; ++i)
        big += "line" + QByteArray::number(i) + "\n";
    commitFile(m_repo, QStringLiteral("big.txt"), big, QStringLiteral("Big file"));
    QByteArray changed = big;
    changed.replace("line20\n", "LINE20\n");
    changed.replace("line1\n", "line1  \n"); // whitespace only
    write(m_repo, QStringLiteral("big.txt"), changed);
    QVERIFY(waitChanges(1));
    m_w->m_tabs->setCurrentIndex(0);
    m_w->m_changesList->setCurrentItem(changeItem(QStringLiteral("big.txt")));
    auto *view = m_w->m_diff->findChild<QPlainTextEdit *>();
    QVERIFY(view);
    QTRY_VERIFY_WITH_TIMEOUT(view->toPlainText().contains(QStringLiteral("LINE20")), 10000);
    QVERIFY(view->toPlainText().contains(QStringLiteral("line1  ")));
    QVERIFY(!view->toPlainText().contains(QStringLiteral("line40")));

    // Whitespace hidden: the change on line 1 is gone, so it is no longer shown at all.
    QSettings().setValue(QStringLiteral("diffIgnoreWhitespace"), true);
    emit m_w->m_diff->optionsChanged();
    QTRY_VERIFY_WITH_TIMEOUT(!view->toPlainText().contains(QStringLiteral("line1  ")), 10000);
    QVERIFY(view->toPlainText().contains(QStringLiteral("LINE20")));
    QVERIFY(m_w->m_diffRaw.isEmpty()); // so lines cannot be picked against a different text

    // The whole file as context.
    QSettings().setValue(QStringLiteral("diffContext"), 0);
    emit m_w->m_diff->optionsChanged();
    QTRY_VERIFY_WITH_TIMEOUT(view->toPlainText().contains(QStringLiteral("line40")), 10000);

    QSettings().setValue(QStringLiteral("diffIgnoreWhitespace"), false);
    QSettings().setValue(QStringLiteral("diffContext"), 3);
    emit m_w->m_diff->optionsChanged();
    QTRY_VERIFY_WITH_TIMEOUT(!view->toPlainText().contains(QStringLiteral("line40")), 10000);
    QTRY_VERIFY_WITH_TIMEOUT(!m_w->m_diffRaw.isEmpty(), 10000);
}

void OperationsTest::wrapLongLines()
{
    // Line 2 is long with spaces, line 3 has none, line 4 is short; all three change.
    const QByteArray words = QByteArray("some words to wrap ").repeated(40);
    const QByteArray solid = QByteArray("x").repeated(700);
    commitFile(m_repo, QStringLiteral("long.txt"), "first\n" + words + "old\n" + solid + "\nshort\nlast\n", QStringLiteral("Long lines"));
    write(m_repo, QStringLiteral("long.txt"), "first\n" + words + "new\n" + solid + "y\nSHORT\nlast\n");
    QVERIFY(waitChanges(1));
    m_w->m_tabs->setCurrentIndex(0);
    m_w->m_changesList->setCurrentItem(changeItem(QStringLiteral("long.txt")));
    auto *unified = m_w->m_diff->findChild<UnifiedDiffView *>();
    auto *split = m_w->m_diff->findChild<SplitDiffView *>();
    QTRY_VERIFY_WITH_TIMEOUT(unified->toPlainText().contains(QStringLiteral("SHORT")), 10000);
    const QString text = unified->toPlainText();
    QVERIFY(unified->horizontalScrollBar()->maximum() > 0);

    m_w->m_actWrapDiff->trigger();
    QVERIFY(DiffView::wrapLines());
    QTest::qWait(50);
    QCOMPARE(unified->horizontalScrollBar()->maximum(), 0);
    QCOMPARE(unified->toPlainText(), text); // only the display changes
    shot(m_w, QStringLiteral("wrap-unified"));

    m_w->m_diff->setSplit(true);
    QTest::qWait(50);
    QCOMPARE(split->horizontalScrollBar()->maximum(), 0);
    shot(m_w, QStringLiteral("wrap-split"));

    // Rows of a line join up to the line again, and none is wider than its column.
    for (const QByteArray &raw : {words, solid, QByteArray("a b  c"), QByteArray(), QByteArray("một dòng tiếng Việt 漢字 😀 ").repeated(20)}) {
        const QString line = QString::fromUtf8(raw);
        const int width = split->textWidth(false);
        const QVector<int> starts = split->wrapStarts(line, width);
        QCOMPARE(starts.first(), 0);
        for (int i = 0; i < starts.size(); ++i) {
            const int to = i + 1 < starts.size() ? starts[i + 1] : int(line.size());
            QVERIFY(i == 0 || starts[i] > starts[i - 1]);
            QString part = line.mid(starts[i], to - starts[i]);
            while (part.endsWith(QLatin1Char(' ')))
                part.chop(1);
            QVERIFY(QFontMetrics(split->font()).horizontalAdvance(part) <= width + 8);
        }
    }

    // A click on the number of the line below the wrapped ones still picks that line.
    int row = -1;
    for (int i = 0; i < split->m_rows.size(); ++i)
        if (split->m_rows[i].r.text == QLatin1String("SHORT"))
            row = i;
    QVERIFY(row > 0);
    QVERIFY(split->rowTop(row) > row);
    const int y = (split->rowTop(row) - split->verticalScrollBar()->value()) * split->rowHeight() + 3;
    QCOMPARE(split->rowAt(y), row);
    QCOMPARE(split->rowAt(y - split->rowHeight()), row - 1);
    QVERIFY(m_w->m_diff->excludedLines().isEmpty());
    QTest::mouseClick(split->viewport(), Qt::LeftButton, {}, QPoint(split->viewport()->width() / 2 + 6, y));
    QCOMPARE(m_w->m_diff->excludedLines(), QSet<int>{split->m_rows[row].r.src});

    m_w->resize(900, 800);
    QTest::qWait(50);
    QCOMPARE(split->horizontalScrollBar()->maximum(), 0);
    m_w->m_actWrapDiff->trigger();
    QVERIFY(!DiffView::wrapLines());
    QVERIFY(split->horizontalScrollBar()->maximum() > 0);
    QCOMPARE(split->rowTop(row), row);
    m_w->m_diff->setSplit(false);
}

void OperationsTest::wrapLargeDiffIsFast()
{
    QString diff = QStringLiteral("diff --git a/x b/x\n--- a/x\n+++ b/x\n@@ -1,13000 +1,13000 @@\n");
    const QString body(300, QLatin1Char('w'));
    for (int i = 0; i < 6500; ++i)
        diff += QStringLiteral("-%1 %2\n+%1 %2!\n").arg(i).arg(body);
    DiffView view;
    view.resize(1200, 800);
    view.show();
    DiffView::setWrapLines(true);
    for (bool split : {false, true}) {
        view.setSplit(split);
        QElapsedTimer t;
        t.start();
        view.setDiff(diff);
        view.grab();
        const qint64 shown = t.restart();
        view.resize(split ? 1100 : 1150, 800);
        view.grab();
        qInfo() << (split ? "split" : "unified") << "chars" << diff.size() << "show ms" << shown << "resize ms" << t.elapsed();
        QVERIFY(shown < 5000);
        view.setMessage(QString());
    }
    DiffView::setWrapLines(false);
}

void OperationsTest::externalEditor()
{
#ifdef Q_OS_WIN
    const QString out = m_tmp.path() + QStringLiteral("/case%1/editor-args.txt").arg(m_caseNo);
    const QString script = m_tmp.path() + QStringLiteral("/case%1/fake editor.cmd").arg(m_caseNo);
    QFile f(script);
    QVERIFY(f.open(QIODevice::WriteOnly));
    f.write("@echo %~1> \"" + QDir::toNativeSeparators(out).toLocal8Bit() + "\"\r\n");
    f.close();
    QSettings().setValue(QStringLiteral("externalEditor"), script);
    m_w->openInEditor();
    auto args = [out] {
        QFile r(out);
        return r.open(QIODevice::ReadOnly) ? QString::fromLocal8Bit(r.readAll()).trimmed() : QString();
    };
    QTRY_VERIFY_WITH_TIMEOUT(!args().isEmpty(), 10000);
    QCOMPARE(QDir(args()), QDir(m_repo));
#endif
    // Without a usable editor it asks which one to use.
    QSettings().setValue(QStringLiteral("externalEditor"), QStringLiteral("C:/no/such/editor.exe"));
    expect(QStringLiteral("choose editor"), rejectDialog());
    m_w->openInEditor();
    QVERIFY(waitIdle());
    QSettings().remove(QStringLiteral("externalEditor"));
}

void OperationsTest::squashCommits()
{
    commitFile(m_repo, QStringLiteral("c1.txt"), "1\n", QStringLiteral("C1"));
    commitFile(m_repo, QStringLiteral("c2.txt"), "2\n", QStringLiteral("C2"));
    commitFile(m_repo, QStringLiteral("c3.txt"), "3\n", QStringLiteral("C3\n\nBody of three"));
    m_w->refresh();
    QVERIFY(waitIdle());
    QTRY_COMPARE_WITH_TIMEOUT(m_w->m_commits.size(), 4, 10000);
    QTRY_COMPARE_WITH_TIMEOUT(m_w->m_ahead, 3, 10000);
    write(m_repo, QStringLiteral("dirty.txt"), "kept aside\n"); // --autostash keeps it

    // C1 and C3 (not next to each other) become one commit; C2 stays after it.
    m_w->m_tabs->setCurrentIndex(1);
    QVERIFY(waitChanges(1));
    QVERIFY(waitIdle());
    m_w->m_historyList->clearSelection();
    m_w->m_historyList->item(0)->setSelected(true);
    m_w->m_historyList->item(2)->setSelected(true);
    QCOMPARE(m_w->m_historyList->selectedItems().size(), 2);
    const QRect r = m_w->m_historyList->visualItemRect(m_w->m_historyList->item(0));
    expect(QStringLiteral("history menu"), triggerMenu(QStringLiteral("Squash 2 commits…")));
    expect(QStringLiteral("squash message"), [](QWidget *w) {
        auto *sum = w->findChild<QLineEdit *>(QStringLiteral("squashSummary"));
        auto *desc = w->findChild<QPlainTextEdit *>(QStringLiteral("squashDescription"));
        QVERIFY(sum && desc);
        QCOMPARE(sum->text(), QStringLiteral("C1"));
        QVERIFY(desc->toPlainText().contains(QStringLiteral("Body of three")));
        sum->setText(QStringLiteral("C1 and C3"));
        qobject_cast<QDialog *>(w)->accept();
    });
    m_w->historyContextMenu(r.center());
    QTRY_COMPARE_WITH_TIMEOUT(git(m_repo, {QStringLiteral("log"), QStringLiteral("--format=%s")}),
                              QStringLiteral("C2\nC1 and C3\nInitial commit"), 15000);
    QVERIFY(waitIdle());
    QCOMPARE(git(m_repo, {QStringLiteral("show"), QStringLiteral("--name-only"), QStringLiteral("--format="), QStringLiteral("HEAD~1")}),
             QStringLiteral("c1.txt\nc3.txt"));
    QVERIFY(git(m_repo, {QStringLiteral("log"), QStringLiteral("-1"), QStringLiteral("--format=%b"), QStringLiteral("HEAD~1")}).contains(QStringLiteral("Body of three")));
    QCOMPARE(read(m_repo, QStringLiteral("dirty.txt")), QByteArray("kept aside\n"));
    QTRY_COMPARE_WITH_TIMEOUT(m_w->m_commits.size(), 3, 10000);
    QCOMPARE(m_w->m_historyList->count(), 3);
}

void OperationsTest::reorderCommitsByDragging()
{
    commitFile(m_repo, QStringLiteral("r1.txt"), "1\n", QStringLiteral("R1"));
    commitFile(m_repo, QStringLiteral("r2.txt"), "2\n", QStringLiteral("R2"));
    m_w->refresh();
    QVERIFY(waitIdle());
    m_w->m_tabs->setCurrentIndex(1);
    QTRY_COMPARE_WITH_TIMEOUT(m_w->m_historyList->count(), 3, 10000);
    QTRY_COMPARE_WITH_TIMEOUT(m_w->m_ahead, 2, 10000);
    // What a drop does: R1 moved above R2.
    QVERIFY(m_w->m_historyList->model()->moveRow(QModelIndex(), 1, QModelIndex(), 0));
    QTRY_COMPARE_WITH_TIMEOUT(git(m_repo, {QStringLiteral("log"), QStringLiteral("--format=%s")}), QStringLiteral("R1\nR2\nInitial commit"), 15000);
    QVERIFY(waitIdle());
    QTRY_COMPARE_WITH_TIMEOUT(m_w->m_historyList->item(0)->text(), QStringLiteral("R1"), 10000);

    // Pushed commits: warned, and "No" puts the list back.
    m_w->push();
    QVERIFY(waitIdle());
    QTRY_COMPARE_WITH_TIMEOUT(m_w->m_ahead, 0, 10000);
    const QString head = git(m_repo, {QStringLiteral("rev-parse"), QStringLiteral("HEAD")});
    expect(QStringLiteral("already pushed warning"), clickMessageBox(QMessageBox::No));
    QVERIFY(m_w->m_historyList->model()->moveRow(QModelIndex(), 1, QModelIndex(), 0));
    QVERIFY(waitIdle());
    QTRY_COMPARE_WITH_TIMEOUT(m_w->m_historyList->item(0)->text(), QStringLiteral("R1"), 10000);
    QCOMPARE(git(m_repo, {QStringLiteral("rev-parse"), QStringLiteral("HEAD")}), head);
}

void OperationsTest::squashMerge()
{
    git(m_repo, {QStringLiteral("switch"), QStringLiteral("-q"), QStringLiteral("-c"), QStringLiteral("sq")});
    commitFile(m_repo, QStringLiteral("q1.txt"), "1\n", QStringLiteral("Q1"));
    commitFile(m_repo, QStringLiteral("q2.txt"), "2\n", QStringLiteral("Q2"));
    git(m_repo, {QStringLiteral("switch"), QStringLiteral("-q"), QStringLiteral("main")});
    m_w->refresh();
    QVERIFY(waitIdle());
    const QString head = git(m_repo, {QStringLiteral("rev-parse"), QStringLiteral("HEAD")});
    expect(QStringLiteral("branch to squash"), chooseInInput(QStringLiteral("sq")));
    m_w->m_actSquashMerge->trigger();
    QVERIFY(waitIdle());
    QVERIFY(waitChanges(2));
    QCOMPARE(git(m_repo, {QStringLiteral("rev-parse"), QStringLiteral("HEAD")}), head); // nothing committed yet
    QCOMPARE(m_w->m_tabs->currentIndex(), 0);
    QCOMPARE(m_w->m_summary->text(), QStringLiteral("Squash merge of sq"));
    m_w->commit();
    QVERIFY(waitIdle());
    QCOMPARE(git(m_repo, {QStringLiteral("rev-list"), QStringLiteral("--parents"), QStringLiteral("-n1"), QStringLiteral("HEAD")}).split(QLatin1Char(' ')).size(), 2);
    QCOMPARE(git(m_repo, {QStringLiteral("log"), QStringLiteral("-1"), QStringLiteral("--format=%s")}), QStringLiteral("Squash merge of sq"));
}

void OperationsTest::historyFilter()
{
    commitFile(m_repo, QStringLiteral("h1.txt"), "1\n", QStringLiteral("Fix the alpha parser"));
    commitFile(m_repo, QStringLiteral("h2.txt"), "2\n", QStringLiteral("Add beta feature"));
    m_w->refresh();
    QVERIFY(waitIdle());
    m_w->m_tabs->setCurrentIndex(1);
    QTRY_COMPARE_WITH_TIMEOUT(m_w->m_historyList->count(), 3, 10000);
    auto visible = [this] {
        QStringList v;
        for (int i = 0; i < m_w->m_historyList->count(); ++i)
            if (!m_w->m_historyList->item(i)->isHidden())
                v << m_w->m_historyList->item(i)->text();
        return v;
    };
    m_w->m_historySearch->setText(QStringLiteral("BETA"));
    QCOMPARE(visible(), QStringList{QStringLiteral("Add beta feature")});
    QVERIFY(!m_w->m_historyList->dragEnabled());
    m_w->m_historySearch->setText(git(m_repo, {QStringLiteral("rev-parse"), QStringLiteral("--short"), QStringLiteral("HEAD~1")}));
    QCOMPARE(visible(), QStringList{QStringLiteral("Fix the alpha parser")});
    m_w->m_historySearch->setText(QStringLiteral("Test User"));
    QCOMPARE(visible().size(), 3);
    m_w->m_historySearch->setText(QStringLiteral("no such thing"));
    QVERIFY(visible().isEmpty());
    // The filter survives a refresh of the list.
    commitFile(m_repo, QStringLiteral("h3.txt"), "3\n", QStringLiteral("Beta follow-up"));
    m_w->m_historySearch->setText(QStringLiteral("beta"));
    m_w->refresh();
    QVERIFY(waitIdle());
    QTRY_COMPARE_WITH_TIMEOUT(m_w->m_historyList->count(), 4, 10000);
    QCOMPARE(visible(), (QStringList{QStringLiteral("Beta follow-up"), QStringLiteral("Add beta feature")}));
    m_w->m_historySearch->clear();
    QCOMPARE(visible().size(), 4);
    QVERIFY(m_w->m_historyList->dragEnabled());
}

void OperationsTest::commitTimesStayCurrent()
{
    commitFile(m_repo, QStringLiteral("t1.txt"), "1\n", QStringLiteral("Timed commit"));
    git(m_repo, {QStringLiteral("tag"), QStringLiteral("v1")});
    git(m_repo, {QStringLiteral("branch"), QStringLiteral("feature/a-rather-long-branch-name")});
    m_w->refresh();
    QVERIFY(waitIdle());
    m_w->m_tabs->setCurrentIndex(1);
    QTRY_COMPARE_WITH_TIMEOUT(m_w->m_historyList->count(), 2, 10000);
    QVERIFY(waitIdle());
    m_w->m_historyList->setCurrentRow(0);
    QTRY_COMPARE_WITH_TIMEOUT(m_w->m_commitHeader->sha(), git(m_repo, {QStringLiteral("rev-parse"), QStringLiteral("HEAD")}).trimmed(), 10000);
    QVERIFY(waitIdle());
    auto *meta = m_w->findChild<QLabel *>(QStringLiteral("commitMeta"));
    QVERIFY(meta);

    // The exact local date and time, in the list and in the commit header.
    const QDateTime when = QDateTime::fromString(git(m_repo, {QStringLiteral("log"), QStringLiteral("-1"), QStringLiteral("--format=%aI")}).trimmed(),
                                                 Qt::ISODate).toLocalTime();
    QVERIFY(when.isValid());
    QCOMPARE(m_w->m_historyList->item(0)->data(CommitDelegate::TimeRole).toString(), when.toString(QStringLiteral("yyyy-MM-dd HH:mm")));
    QVERIFY2(meta->text().contains(when.toString(QStringLiteral("yyyy-MM-dd HH:mm"))), qPrintable(meta->text()));
    shot(m_w, QStringLiteral("history-dates"));

    // Plays the passing of time: "5 min ago" in the header is out of date, the commit is the same.
    const QString stale = QStringLiteral("stale");
    m_w->m_tabs->setCurrentIndex(0);
    meta->setText(stale);
    m_w->m_tabs->setCurrentIndex(1);
    QVERIFY(meta->text() != stale); // at once, without waiting for git
    QVERIFY(waitIdle());

    // While the window just stays open.
    auto *clock = m_w->findChild<QTimer *>(QStringLiteral("relativeTimeTimer"));
    QVERIFY(clock && clock->isActive());
    meta->setText(stale);
    clock->setInterval(10);
    QTRY_VERIFY_WITH_TIMEOUT(meta->text() != stale, 5000);
}

void OperationsTest::chooseDateFormat()
{
    // Whatever happens below, the other tests get the default back.
    const auto restore = qScopeGuard([] { GitParse::setDateFormat(GitParse::kDefaultDateFormat); });
    m_w->m_tabs->setCurrentIndex(1);
    QTRY_COMPARE_WITH_TIMEOUT(m_w->m_historyList->count(), 1, 10000);
    m_w->m_historyList->setCurrentRow(0);
    const QString head = git(m_repo, {QStringLiteral("rev-parse"), QStringLiteral("HEAD")});
    QTRY_COMPARE_WITH_TIMEOUT(m_w->m_commitHeader->sha(), head, 10000);
    QVERIFY(waitIdle());
    const QDateTime when = QDateTime::fromString(git(m_repo, {QStringLiteral("log"), QStringLiteral("-1"), QStringLiteral("--format=%aI")}),
                                                 Qt::ISODate).toLocalTime();
    auto *meta = m_w->findChild<QLabel *>(QStringLiteral("commitMeta"));
    auto listTime = [this] { return m_w->m_historyList->item(0)->data(CommitDelegate::TimeRole).toString(); };
    auto checkedFormat = [this] {
        QStringList l;
        for (QAction *a : std::as_const(m_w->m_dateFormatActions))
            if (a->isChecked())
                l << (a->data().toString().isEmpty() ? QStringLiteral("custom") : a->data().toString());
        return l.join(QLatin1Char('|'));
    };
    QCOMPARE(checkedFormat(), GitParse::kDefaultDateFormat);

    // Every ready-made format: shown at once in the list and the header, ticked, remembered.
    for (QAction *a : m_w->m_dateFormatActions.mid(0, m_w->m_dateFormatActions.size() - 1)) {
        const QString f = a->data().toString();
        a->trigger();
        const QString expected = f == GitParse::kSystemDateFormat ? QLocale().toString(when, QLocale::ShortFormat) : QLocale().toString(when, f);
        QCOMPARE(listTime(), expected);
        QVERIFY2(meta->text().contains(expected.toHtmlEscaped()), qPrintable(meta->text()));
        QCOMPARE(checkedFormat(), f);
        QCOMPARE(QSettings().value(QStringLiteral("dateFormat")).toString(), f);
    }

    // Custom: formats without a date cannot be accepted, cancelling changes nothing.
    QAction *custom = m_w->m_dateFormatActions.last();
    m_w->m_dateFormatActions[1]->trigger();
    const QString before = listTime();
    expect(QStringLiteral("date format, cancelled"), [](QWidget *w) {
        auto *ok = w->findChild<QDialogButtonBox *>()->button(QDialogButtonBox::Ok);
        auto *edit = w->findChild<QLineEdit *>();
        QVERIFY(ok->isEnabled());
        for (const QString &bad : {QString(), QStringLiteral("'words'"), QStringLiteral("--"), QStringLiteral("yyyy").repeated(30)}) {
            edit->setText(bad);
            QVERIFY2(!ok->isEnabled(), qPrintable(bad));
        }
        qobject_cast<QDialog *>(w)->reject();
    });
    custom->trigger();
    QCOMPARE(listTime(), before);
    QCOMPARE(checkedFormat(), QStringLiteral("dd/MM/yyyy HH:mm"));

    expect(QStringLiteral("date format"), [](QWidget *w) {
        w->findChild<QLineEdit *>()->setText(QStringLiteral("HH:mm 'on' dd-MM-yy"));
        w->findChild<QDialogButtonBox *>()->button(QDialogButtonBox::Ok)->click();
    });
    custom->trigger();
    QCOMPARE(listTime(), when.toString(QStringLiteral("HH:mm 'on' dd-MM-yy")));
    QCOMPARE(checkedFormat(), QStringLiteral("custom"));
    shot(m_w, QStringLiteral("history-custom-date"));

    // Older commits, whose header shows no "… ago", follow the format too.
    const QString old = QStringLiteral("2020-03-04T05:06:07Z");
    QCOMPARE(GitParse::relativeTime(old), GitParse::dateTime(old));

    // A rebuilt list uses the chosen format; a damaged setting falls back to the default.
    commitFile(m_repo, QStringLiteral("d.txt"), "1\n", QStringLiteral("Another"));
    m_w->refresh();
    QTRY_COMPARE_WITH_TIMEOUT(m_w->m_historyList->count(), 2, 10000);
    QVERIFY(listTime().contains(QLatin1String(" on ")));
    QVERIFY(waitIdle());
    GitParse::setDateFormat(QStringLiteral("''"));
    QCOMPARE(GitParse::dateFormat(), GitParse::kDefaultDateFormat);
}

void OperationsTest::popupsHaveCleanCorners()
{
    m_pump.stop(); // the popups are closed here
    const auto restart = qScopeGuard([this] { m_pump.start(25); });
    // Something bright behind the popups: it must show through outside their rounded corners.
    const QColor behind(255, 0, 255);
    QWidget back;
    back.setStyleSheet(QStringLiteral("background: #ff00ff"));
    back.setGeometry(m_w->screen()->geometry());
    back.show();
    QVERIFY(QTest::qWaitForWindowExposed(&back));

    auto check = [&](QWidget *w, const QString &name) {
        QTest::qWait(50);
        const QRect g = w->geometry();
        const QImage img = w->screen()->grabWindow(0, g.x(), g.y(), g.width(), g.height()).toImage();
        shot(w, name);
        for (const QPoint &p : {QPoint(0, 0), QPoint(img.width() - 1, 0), QPoint(0, img.height() - 1), QPoint(img.width() - 1, img.height() - 1)})
            QVERIFY2(img.pixelColor(p) == behind, qPrintable(QStringLiteral("%1 (%2,%3): %4").arg(name).arg(p.x()).arg(p.y()).arg(img.pixelColor(p).name())));
        QVERIFY2(img.pixelColor(img.width() / 2, 4) != behind, qPrintable(name)); // the popup itself is opaque
#ifdef Q_OS_WIN
        QVERIFY2(w->windowFlags().testFlag(Qt::NoDropShadowWindowHint), qPrintable(name));
        // The offscreen platform does not need it, but real windows get black corners without it.
        QVERIFY2(w->windowFlags().testFlag(Qt::FramelessWindowHint), qPrintable(name));
#endif
    };
    int menus = 0;
    for (QMenu *menu : m_w->findChildren<QMenu *>()) {
        if (menu->actions().isEmpty())
            continue;
        menu->popup(QPoint(50, 20)); // the window behind does not reach the very top of the screen
        check(menu, QStringLiteral("menu ") + menu->title());
        menu->hide();
        if (QTest::currentTestFailed())
            return;
        ++menus;
    }
    QVERIFY(menus >= 7);
    for (QAbstractButton *b : {static_cast<QAbstractButton *>(m_w->m_repoButton), static_cast<QAbstractButton *>(m_w->m_branchButton)}) {
        b->click();
        QTRY_VERIFY_WITH_TIMEOUT(QApplication::activePopupWidget(), 5000);
        QWidget *popup = QApplication::activePopupWidget();
        check(popup, QStringLiteral("popup"));
        popup->hide();
        if (QTest::currentTestFailed())
            return;
    }
}

void OperationsTest::aboutDialog()
{
    for (const Theme::Mode mode : {Theme::Mode::Light, Theme::Mode::Dark}) {
        m_w->setTheme(mode);
        expect(QStringLiteral("about"), [this](QWidget *w) {
            const auto close = qScopeGuard([w] { qobject_cast<QDialog *>(w)->reject(); }); // also when a check fails
            QCOMPARE(w->objectName(), QStringLiteral("about"));
            QVERIFY(!w->findChild<QLabel *>(QStringLiteral("aboutIcon"))->pixmap().isNull());
            QVERIFY(w->findChild<QLabel *>(QStringLiteral("aboutVersion"))->text().contains(QStringLiteral(GITDESK_VERSION)));
            auto *details = w->findChild<QLabel *>(QStringLiteral("aboutDetails"));
            QTRY_VERIFY_WITH_TIMEOUT(details->text().contains(QLatin1String("Git ")), 10000);
            QTest::qWait(50);
            checkClipping(w, QStringLiteral("about"));
            shot(w, QStringLiteral("about with git"));
            w->findChild<QPushButton *>(QStringLiteral("primary"))->click();
        });
        m_w->showAbout();
    }
    // Closed before git answers.
    expect(QStringLiteral("about, closed"), [](QWidget *w) { qobject_cast<QDialog *>(w)->reject(); });
    m_w->showAbout();
    QVERIFY(waitIdle());
    m_w->setTheme(Theme::Mode::Light);
}

void OperationsTest::checkoutCommit()
{
    const auto restore = qScopeGuard([] { QSettings().remove(QStringLiteral("confirmCheckoutCommit")); });
    const QString first = git(m_repo, {QStringLiteral("rev-parse"), QStringLiteral("HEAD")});
    commitFile(m_repo, QStringLiteral("a.txt"), "second\n", QStringLiteral("Second"));
    const QString second = git(m_repo, {QStringLiteral("rev-parse"), QStringLiteral("HEAD")});
    m_w->refresh();
    QVERIFY(waitIdle());
    m_w->m_tabs->setCurrentIndex(1);
    QTRY_COMPARE_WITH_TIMEOUT(m_w->m_historyList->count(), 2, 10000);
    auto head = [this] { return git(m_repo, {QStringLiteral("rev-parse"), QStringLiteral("HEAD")}); };
    auto branch = [this] { return git(m_repo, {QStringLiteral("branch"), QStringLiteral("--show-current")}); };
    auto clickText = [](const QString &text) -> Handler {
        return [text](QWidget *w) {
            for (QAbstractButton *b : w->findChildren<QAbstractButton *>())
                if (b->text() == text) {
                    b->click();
                    return;
                }
            qobject_cast<QDialog *>(w)->reject();
            QFAIL(qPrintable(QStringLiteral("no button ") + text));
        };
    };
    const QString checkOut = QStringLiteral("Check out this commit…");

    // Cancelled: nothing moves.
    expect(QStringLiteral("confirmation, cancelled"), clickMessageBox(QMessageBox::Cancel));
    m_w->checkoutCommit(first, QStringLiteral("Initial commit"));
    QVERIFY(waitIdle());
    QCOMPARE(branch(), QStringLiteral("main"));

    // From the menu, with a changed file left on the branch.
    write(m_repo, QStringLiteral("new.txt"), "wip\n");
    m_w->refresh();
    QVERIFY(waitChanges(1));
    expect(QStringLiteral("history menu"), triggerMenu(checkOut));
    expect(QStringLiteral("confirmation"), clickMessageBox(QMessageBox::Ok));
    expect(QStringLiteral("leave or bring changes"), clickText(QStringLiteral("Check out")));
    m_w->historyContextMenu(m_w->m_historyList->visualItemRect(m_w->m_historyList->item(1)).center());
    QTRY_COMPARE_WITH_TIMEOUT(head(), first, 15000);
    QVERIFY(waitIdle());
    QCOMPARE(branch(), QString());
    QCOMPARE(read(m_repo, QStringLiteral("a.txt")), QByteArray("one\ntwo\nthree\nfour\nfive\n"));
    QVERIFY(!QFile::exists(m_repo + QStringLiteral("/new.txt")));
    QCOMPARE(git(m_repo, {QStringLiteral("rev-parse"), QStringLiteral("main")}), second); // the branch did not move
    QTRY_COMPARE_WITH_TIMEOUT(m_w->m_historyList->count(), 1, 10000);
    QTRY_VERIFY_WITH_TIMEOUT(m_w->m_branchButton->title().contains(m_w->m_commits.first().shortSha), 10000);
    shot(m_w, QStringLiteral("commit checked out"));

    // Back to the branch: no warning (nothing was committed), the changes are offered back.
    expect(QStringLiteral("restore left changes"), clickMessageBox(QMessageBox::Yes));
    m_w->switchBranch(QStringLiteral("main"));
    QTRY_VERIFY_WITH_TIMEOUT(QFile::exists(m_repo + QStringLiteral("/new.txt")), 15000);
    QVERIFY(waitIdle());
    QCOMPARE(branch(), QStringLiteral("main"));
    QTRY_COMPARE_WITH_TIMEOUT(m_w->m_branchButton->title(), QStringLiteral("main"), 10000);
    git(m_repo, {QStringLiteral("clean"), QStringLiteral("-fdq")});
    m_w->refresh();
    QVERIFY(waitChanges(0));

    // "Don't ask again".
    expect(QStringLiteral("confirmation, not again"), [](QWidget *w) {
        auto *box = qobject_cast<QMessageBox *>(w);
        box->checkBox()->setChecked(true);
        box->button(QMessageBox::Ok)->click();
    });
    m_w->checkoutCommit(first, QStringLiteral("Initial commit"));
    QTRY_COMPARE_WITH_TIMEOUT(branch(), QString(), 15000);
    QVERIFY(waitIdle());

    // A commit made here is on no branch: leaving asks, cancelling stays.
    commitFile(m_repo, QStringLiteral("d.txt"), "d\n", QStringLiteral("Detached work"));
    const QString work = head();
    m_w->refresh();
    QVERIFY(waitIdle());
    expect(QStringLiteral("commits without a branch, cancelled"), clickMessageBox(QMessageBox::Cancel));
    m_w->switchBranch(QStringLiteral("main"));
    QTRY_VERIFY_WITH_TIMEOUT(m_expected.isEmpty(), 10000);
    QVERIFY(waitIdle());
    QCOMPARE(head(), work);

    // Create a branch for it, then switching needs no question.
    expect(QStringLiteral("commits without a branch"), clickText(QStringLiteral("Create branch…")));
    expect(QStringLiteral("branch name"), chooseInInput(QStringLiteral("kept")));
    m_w->switchBranch(QStringLiteral("main"));
    QTRY_COMPARE_WITH_TIMEOUT(branch(), QStringLiteral("kept"), 15000);
    QVERIFY(waitIdle());
    QCOMPARE(head(), work);
    m_w->switchBranch(QStringLiteral("main"));
    QTRY_COMPARE_WITH_TIMEOUT(branch(), QStringLiteral("main"), 15000);
    QVERIFY(waitIdle());

    // Or leave it behind on purpose.
    m_w->checkoutCommit(first, QStringLiteral("Initial commit"));
    QTRY_COMPARE_WITH_TIMEOUT(branch(), QString(), 15000);
    QVERIFY(waitIdle());
    commitFile(m_repo, QStringLiteral("e.txt"), "e\n", QStringLiteral("Throw-away"));
    m_w->refresh();
    QVERIFY(waitIdle());
    expect(QStringLiteral("commits without a branch, left"), clickText(QStringLiteral("Leave them")));
    m_w->switchBranch(QStringLiteral("main"));
    QTRY_COMPARE_WITH_TIMEOUT(branch(), QStringLiteral("main"), 15000);
    QVERIFY(waitIdle());
    QCOMPARE(head(), second);
}

// ───────────────────────────── the log and its commits ─────────────────────────────

void OperationsTest::branchGraphAndScope()
{
    git(m_repo, {QStringLiteral("switch"), QStringLiteral("-q"), QStringLiteral("-c"), QStringLiteral("side")});
    commitFile(m_repo, QStringLiteral("s.txt"), "s\n", QStringLiteral("Side work"));
    const QString side = git(m_repo, {QStringLiteral("rev-parse"), QStringLiteral("HEAD")});
    git(m_repo, {QStringLiteral("switch"), QStringLiteral("-q"), QStringLiteral("main")});
    commitFile(m_repo, QStringLiteral("m.txt"), "m\n", QStringLiteral("Main work"));
    write(m_repo, QStringLiteral("a.txt"), "stashed\n");
    git(m_repo, {QStringLiteral("stash"), QStringLiteral("-q")});
    m_w->refresh();
    QVERIFY(waitIdle());
    QTRY_COMPARE_WITH_TIMEOUT(m_w->m_historyList->count(), 2, 10000);
    QVERIFY(!m_w->m_historyList->item(0)->data(CommitDelegate::GraphRole).isValid()); // a straight line needs no graph
    QVERIFY(m_w->m_historyList->dragEnabled());

    m_w->showScopePopup();
    QTRY_VERIFY_WITH_TIMEOUT(m_w->m_scopePopup->isVisible(), 10000);
    shot(m_w->m_scopePopup, QStringLiteral("branches to show"));
    m_w->m_scopePopup->hide();
    m_w->setLogScope(QStringLiteral("*"));
    QTRY_COMPARE_WITH_TIMEOUT(m_w->m_historyList->count(), 3, 10000); // without the stash's own commits
    QVERIFY(m_w->m_historyList->item(0)->data(CommitDelegate::GraphRole).isValid());
    QVERIFY(!m_w->m_historyList->dragEnabled()); // the order is not that of one branch
    shot(m_w, QStringLiteral("history graph"));
    m_w->m_actGraph->setChecked(false);
    QVERIFY(!m_w->m_historyList->item(0)->data(CommitDelegate::GraphRole).isValid());
    m_w->m_actGraph->setChecked(true);

    m_w->setLogScope(QStringLiteral("refs/heads/side"));
    QTRY_COMPARE_WITH_TIMEOUT(m_w->m_historyList->item(0)->text(), QStringLiteral("Side work"), 10000);
    // The branch disappears: back to the current one.
    git(m_repo, {QStringLiteral("branch"), QStringLiteral("-D"), QStringLiteral("side")});
    m_w->refresh();
    QTRY_VERIFY_WITH_TIMEOUT(m_w->m_logScope.isEmpty(), 10000);
    QTRY_COMPARE_WITH_TIMEOUT(m_w->m_historyList->item(0)->text(), QStringLiteral("Main work"), 10000);
    QVERIFY(waitIdle());

    // A merge gives two lanes in the current branch as well.
    git(m_repo, {QStringLiteral("merge"), QStringLiteral("-q"), QStringLiteral("--no-ff"), QStringLiteral("-m"), QStringLiteral("Merge side"), side});
    m_w->refresh();
    QTRY_COMPARE_WITH_TIMEOUT(m_w->m_historyList->count(), 4, 10000);
    const auto merge = m_w->m_historyList->item(0)->data(CommitDelegate::GraphRole).value<GraphRow>();
    QVERIFY(merge.merge);
    QCOMPARE(merge.width, 2);

    // A commit that is not listed: the list widens to show it.
    git(m_repo, {QStringLiteral("switch"), QStringLiteral("-q"), QStringLiteral("-c"), QStringLiteral("other"), QStringLiteral("HEAD~1")});
    commitFile(m_repo, QStringLiteral("o.txt"), "o\n", QStringLiteral("Other work"));
    const QString other = git(m_repo, {QStringLiteral("rev-parse"), QStringLiteral("HEAD")});
    git(m_repo, {QStringLiteral("switch"), QStringLiteral("-q"), QStringLiteral("main")});
    m_w->refresh();
    QVERIFY(waitIdle());
    m_w->showCommit(other);
    QTRY_COMPARE_WITH_TIMEOUT(m_w->m_selectedCommit, other, 10000);
    QCOMPARE(m_w->m_logScope, QStringLiteral("*"));
    QVERIFY(waitIdle());
    // Another repository starts plain.
    m_w->openRepository(m_peer);
    QTRY_VERIFY_WITH_TIMEOUT(QDir(m_w->m_repo) == QDir(m_peer), 10000);
    QVERIFY(m_w->plainLog());
}

void OperationsTest::refreshLoadsOnlyWhatChanged()
{
    QTRY_COMPARE_WITH_TIMEOUT(m_w->m_historyList->count(), 1, 10000);
    QVERIFY(waitIdle());
    const quint64 loads = m_w->m_historyToken;
    m_w->refresh();
    QVERIFY(waitIdle());
    QCOMPARE(m_w->m_historyToken, loads); // nothing moved: the log is not read again
    m_w->refreshAll();
    QVERIFY(waitIdle());
    QCOMPARE(m_w->m_historyToken, loads + 1); // F5 always does
    QCOMPARE(m_w->m_historyList->count(), 1);

    // Changes made outside the app.
    git(m_repo, {QStringLiteral("tag"), QStringLiteral("v9")});
    m_w->refresh();
    QTRY_VERIFY_WITH_TIMEOUT(m_w->m_commits.value(0).refs.join(QLatin1Char(' ')).contains(QStringLiteral("v9")), 10000);
    commitFile(m_repo, QStringLiteral("n.txt"), "n\n", QStringLiteral("Outside"));
    m_w->refresh();
    QTRY_COMPARE_WITH_TIMEOUT(m_w->m_historyList->count(), 2, 10000);
    QTRY_COMPARE_WITH_TIMEOUT(m_w->m_ahead, 1, 10000);
    git(m_repo, {QStringLiteral("branch"), QStringLiteral("--unset-upstream")});
    m_w->refresh();
    QTRY_VERIFY_WITH_TIMEOUT(!m_w->m_hasUpstream, 10000);
    git(m_repo, {QStringLiteral("branch"), QStringLiteral("-u"), QStringLiteral("origin/main")});
    m_w->refresh();
    QTRY_VERIFY_WITH_TIMEOUT(m_w->m_hasUpstream && m_w->m_ahead == 1, 10000);
    QVERIFY(waitIdle());

    // A refresh that overtakes another one must not lose the log.
    git(m_repo, {QStringLiteral("commit"), QStringLiteral("-q"), QStringLiteral("--allow-empty"), QStringLiteral("-m"), QStringLiteral("Third")});
    const quint64 before = m_w->m_historyToken;
    m_w->refresh();
    QTRY_VERIFY_WITH_TIMEOUT(m_w->m_historyToken != before, 10000); // the log is being read
    m_w->refresh();
    QTRY_COMPARE_WITH_TIMEOUT(m_w->m_historyList->count(), 3, 10000);

    // A repository without commits still shows its branch.
    const QString empty = m_tmp.path() + QStringLiteral("/empty%1").arg(m_caseNo);
    git(m_tmp.path(), {QStringLiteral("init"), QStringLiteral("-q"), QStringLiteral("-b"), QStringLiteral("trunk"), empty});
    m_w->openRepository(empty);
    QTRY_COMPARE_WITH_TIMEOUT(m_w->m_branch, QStringLiteral("trunk"), 10000);
    QVERIFY(waitIdle());
    QVERIFY(!m_w->m_hasHead);
    QCOMPARE(m_w->m_historyList->count(), 0);
}

void OperationsTest::logFilters()
{
    qputenv("GIT_AUTHOR_NAME", "Another Person");
    qputenv("GIT_COMMITTER_DATE", "2020-05-05T12:00:00");
    qputenv("GIT_AUTHOR_DATE", "2020-05-05T12:00:00");
    commitFile(m_repo, QStringLiteral("dir/x.txt"), "x\n", QStringLiteral("Old one"));
    qunsetenv("GIT_AUTHOR_NAME");
    qunsetenv("GIT_COMMITTER_DATE");
    qunsetenv("GIT_AUTHOR_DATE");
    commitFile(m_repo, QStringLiteral("dir/y.txt"), "y\n", QStringLiteral("New one"));
    m_w->refresh();
    QTRY_COMPARE_WITH_TIMEOUT(m_w->m_historyList->count(), 3, 10000);
    auto only = [this](const MainWindow::LogFilter &f, const QStringList &want) {
        m_w->setLogFilter(f);
        QStringList got;
        waitIdle();
        for (int i = 0; i < m_w->m_historyList->count(); ++i)
            got << m_w->m_historyList->item(i)->text();
        if (got != want)
            qWarning() << got << "instead of" << want;
        return got == want;
    };
    MainWindow::LogFilter f;
    f.path = QStringLiteral("dir");
    QVERIFY(only(f, {QStringLiteral("New one"), QStringLiteral("Old one")}));
    QVERIFY(!m_w->m_historyList->dragEnabled());
    f.author = QStringLiteral("another p");
    QVERIFY(only(f, {QStringLiteral("Old one")}));
    f = {};
    f.since = f.until = QDate(2020, 5, 5);
    f.author = QStringLiteral("another");
    QVERIFY(only(f, {QStringLiteral("Old one")}));
    f.author = QStringLiteral("nobody");
    QVERIFY(only(f, {})); // no match empties the list
    QVERIFY(m_w->m_filterClear->isVisible());
    m_w->m_filterClear->click();
    QTRY_COMPARE_WITH_TIMEOUT(m_w->m_historyList->count(), 3, 10000);
    QVERIFY(waitIdle());

    // The dialog.
    expect(QStringLiteral("filter dialog"), [](QWidget *w) {
        w->findChild<QLineEdit *>(QStringLiteral("filterAuthor"))->setText(QStringLiteral("test user"));
        w->findChild<QCheckBox *>(QStringLiteral("filterSinceOn"))->setChecked(true);
        w->findChild<QLineEdit *>(QStringLiteral("filterPath"))->setText(QStringLiteral("dir\\"));
        qobject_cast<QDialog *>(w)->accept();
    });
    m_w->m_filterButton->click();
    QTRY_COMPARE_WITH_TIMEOUT(m_w->m_historyList->count(), 1, 10000);
    QCOMPARE(m_w->m_logFilter.path, QStringLiteral("dir"));
    QVERIFY(waitIdle());
    shot(m_w, QStringLiteral("history filtered"));
}

void OperationsTest::resetBranch()
{
    commitFile(m_repo, QStringLiteral("a.txt"), "second\n", QStringLiteral("Second"));
    const QString second = git(m_repo, {QStringLiteral("rev-parse"), QStringLiteral("HEAD")});
    const QString first = git(m_repo, {QStringLiteral("rev-parse"), QStringLiteral("HEAD~1")});
    auto head = [this] { return git(m_repo, {QStringLiteral("rev-parse"), QStringLiteral("HEAD")}); };
    auto pick = [](const QString &name, bool ok = true) -> Handler {
        return [name, ok](QWidget *w) {
            w->findChild<QRadioButton *>(name)->setChecked(true);
            ok ? qobject_cast<QDialog *>(w)->accept() : qobject_cast<QDialog *>(w)->reject();
        };
    };
    m_w->refresh();
    QTRY_COMPARE_WITH_TIMEOUT(m_w->m_historyList->count(), 2, 10000);
    QVERIFY(waitIdle());

    expect(QStringLiteral("reset, cancelled"), pick(QStringLiteral("resetHard"), false));
    m_w->resetToCommit(first, QStringLiteral("Initial commit"));
    QTRY_VERIFY_WITH_TIMEOUT(m_expected.isEmpty(), 10000);
    QVERIFY(waitIdle());
    QCOMPARE(head(), second);

    expect(QStringLiteral("history menu"), triggerMenu(QStringLiteral("Reset main to this commit…")));
    expect(QStringLiteral("soft reset"), pick(QStringLiteral("resetSoft")));
    m_w->historyContextMenu(m_w->m_historyList->visualItemRect(m_w->m_historyList->item(1)).center());
    QTRY_COMPARE_WITH_TIMEOUT(head(), first, 15000);
    QVERIFY(waitIdle());
    QCOMPARE(git(m_repo, {QStringLiteral("diff"), QStringLiteral("--cached"), QStringLiteral("--name-only")}), QStringLiteral("a.txt"));

    git(m_repo, {QStringLiteral("reset"), QStringLiteral("-q"), QStringLiteral("--hard"), second});
    m_w->refresh();
    QVERIFY(waitChanges(0));
    expect(QStringLiteral("mixed reset"), pick(QStringLiteral("resetMixed")));
    m_w->resetToCommit(first, QStringLiteral("Initial commit"));
    QTRY_COMPARE_WITH_TIMEOUT(head(), first, 15000);
    QVERIFY(waitIdle());
    QCOMPARE(git(m_repo, {QStringLiteral("diff"), QStringLiteral("--cached"), QStringLiteral("--name-only")}), QString());
    QCOMPARE(read(m_repo, QStringLiteral("a.txt")), QByteArray("second\n"));

    // Hard, with work that is not committed: it goes to a stash.
    git(m_repo, {QStringLiteral("reset"), QStringLiteral("-q"), QStringLiteral("--hard"), second});
    write(m_repo, QStringLiteral("a.txt"), "wip\n");
    write(m_repo, QStringLiteral("new.txt"), "new\n");
    m_w->refresh();
    QVERIFY(waitChanges(2));
    expect(QStringLiteral("hard reset"), pick(QStringLiteral("resetHard")));
    m_w->resetToCommit(first, QStringLiteral("Initial commit"));
    QTRY_COMPARE_WITH_TIMEOUT(head(), first, 15000);
    QVERIFY(waitIdle());
    QCOMPARE(read(m_repo, QStringLiteral("a.txt")), QByteArray("one\ntwo\nthree\nfour\nfive\n"));
    QCOMPARE(git(m_repo, {QStringLiteral("show"), QStringLiteral("stash@{0}:a.txt")}), QStringLiteral("wip"));
    QCOMPARE(git(m_repo, {QStringLiteral("show"), QStringLiteral("stash@{0}^3:new.txt")}), QStringLiteral("new"));
}

void OperationsTest::rewordAndDropCommits()
{
    commitFile(m_repo, QStringLiteral("b.txt"), "b\n", QStringLiteral("Add b"));
    git(m_repo, {QStringLiteral("commit"), QStringLiteral("-q"), QStringLiteral("--allow-empty"), QStringLiteral("-m"), QStringLiteral("Emtpy")});
    commitFile(m_repo, QStringLiteral("c.txt"), "c\n", QStringLiteral("Add c"));
    commitFile(m_repo, QStringLiteral("d.txt"), "d\n", QStringLiteral("Add d"));
    write(m_repo, QStringLiteral("a.txt"), "wip\n"); // uncommitted work stays
    m_w->refresh();
    QTRY_COMPARE_WITH_TIMEOUT(m_w->m_historyList->count(), 5, 10000);
    QVERIFY(waitChanges(1));
    auto subjects = [this] { return git(m_repo, {QStringLiteral("log"), QStringLiteral("--format=%s")}).split(QLatin1Char('\n')); };

    auto reword = [](const QString &summary, const QString &body) -> Handler {
        return [=](QWidget *w) {
            w->findChild<QLineEdit *>(QStringLiteral("rewordSummary"))->setText(summary);
            w->findChild<QPlainTextEdit *>(QStringLiteral("rewordDescription"))->setPlainText(body);
            qobject_cast<QDialog *>(w)->accept();
        };
    };
    expect(QStringLiteral("history menu"), triggerMenu(QStringLiteral("Edit message…")));
    expect(QStringLiteral("message"), reword(QStringLiteral("Add b, it's \"new\" ✓"), QStringLiteral("Why\n\n# not a comment")));
    m_w->historyContextMenu(m_w->m_historyList->visualItemRect(m_w->m_historyList->item(3)).center());
    QTRY_VERIFY_WITH_TIMEOUT(subjects().contains(QStringLiteral("Add b, it's \"new\" ✓")), 20000);
    QVERIFY(waitIdle());
    QCOMPARE(git(m_repo, {QStringLiteral("show"), QStringLiteral("-s"), QStringLiteral("--format=%b"), QStringLiteral("HEAD~3")}),
             QStringLiteral("Why\n\n# not a comment"));
    QTRY_COMPARE_WITH_TIMEOUT(m_w->m_historyList->item(3)->text(), QStringLiteral("Add b, it's \"new\" ✓"), 10000);
    expect(QStringLiteral("message of an empty commit"), reword(QStringLiteral("Empty"), QString()));
    m_w->rewordCommit(m_w->m_commits[2].sha);
    QTRY_VERIFY_WITH_TIMEOUT(subjects().contains(QStringLiteral("Empty")), 20000);
    QVERIFY(waitIdle());
    QCOMPARE(subjects().size(), 5);
    QCOMPARE(read(m_repo, QStringLiteral("a.txt")), QByteArray("wip\n"));

    // Drop two, one of them the newest.
    auto drop = [](QWidget *w) {
        for (QAbstractButton *b : w->findChildren<QAbstractButton *>())
            if (b->text() == QLatin1String("Drop"))
                return b->click();
        qobject_cast<QDialog *>(w)->reject();
    };
    expect(QStringLiteral("drop"), drop);
    m_w->dropCommits({m_w->m_commits[0].sha, m_w->m_commits[2].sha});
    QTRY_COMPARE_WITH_TIMEOUT(subjects().size(), 3, 20000);
    QVERIFY(waitIdle());
    QCOMPARE(subjects().first(), QStringLiteral("Add c"));
    QVERIFY(!QFile::exists(m_repo + QStringLiteral("/d.txt")));
    // Everything above the first commit.
    expect(QStringLiteral("drop all"), drop);
    m_w->dropCommits({m_w->m_commits[0].sha, m_w->m_commits[1].sha});
    QTRY_COMPARE_WITH_TIMEOUT(subjects(), QStringList{QStringLiteral("Initial commit")}, 20000);
    QVERIFY(waitIdle());
    QCOMPARE(read(m_repo, QStringLiteral("a.txt")), QByteArray("wip\n"));

    // A published commit: asks first; "No" changes nothing.
    expect(QStringLiteral("message of a pushed commit"), reword(QStringLiteral("Changed"), QString()));
    expect(QStringLiteral("already pushed"), clickMessageBox(QMessageBox::No));
    m_w->rewordCommit(m_w->m_commits[0].sha);
    QTRY_VERIFY_WITH_TIMEOUT(m_expected.isEmpty(), 10000);
    QVERIFY(waitIdle());
    QCOMPARE(subjects(), QStringList{QStringLiteral("Initial commit")});
}

void OperationsTest::cherryPickFromHistory()
{
    git(m_repo, {QStringLiteral("switch"), QStringLiteral("-q"), QStringLiteral("-c"), QStringLiteral("side")});
    commitFile(m_repo, QStringLiteral("s1.txt"), "1\n", QStringLiteral("Side 1"));
    commitFile(m_repo, QStringLiteral("s1.txt"), "2\n", QStringLiteral("Side 2"));
    git(m_repo, {QStringLiteral("switch"), QStringLiteral("-q"), QStringLiteral("main")});
    m_w->refresh();
    QVERIFY(waitIdle());
    m_w->setLogScope(QStringLiteral("refs/heads/side"));
    QTRY_COMPARE_WITH_TIMEOUT(m_w->m_historyList->count(), 3, 10000);
    QVERIFY(waitIdle());
    // Already in the branch.
    expect(QStringLiteral("already there"), clickMessageBox(QMessageBox::Ok));
    m_w->cherryPickCommits({m_w->m_commits[2].sha});
    QTRY_VERIFY_WITH_TIMEOUT(m_expected.isEmpty(), 10000);
    QVERIFY(waitIdle());

    m_w->m_historyList->clearSelection();
    m_w->m_historyList->item(0)->setSelected(true);
    m_w->m_historyList->item(1)->setSelected(true);
    expect(QStringLiteral("history menu"), triggerMenu(QStringLiteral("Cherry-pick 2 commits…")));
    expect(QStringLiteral("cherry-pick?"), clickMessageBox(QMessageBox::Yes));
    m_w->historyContextMenu(m_w->m_historyList->visualItemRect(m_w->m_historyList->item(0)).center());
    QTRY_COMPARE_WITH_TIMEOUT(git(m_repo, {QStringLiteral("log"), QStringLiteral("--format=%s"), QStringLiteral("main")}),
                              QStringLiteral("Side 2\nSide 1\nInitial commit"), 20000);
    QVERIFY(waitIdle());
}

// ───────────────────────────── file history, annotate, restore ─────────────────────────────

void OperationsTest::fileHistoryAndRestore()
{
    commitFile(m_repo, QStringLiteral("a.txt"), "ONE\ntwo\nthree\nfour\nfive\n", QStringLiteral("Edit a"));
    const QString edit = git(m_repo, {QStringLiteral("rev-parse"), QStringLiteral("HEAD")});
    commitFile(m_repo, QStringLiteral("z.txt"), "z\n", QStringLiteral("Unrelated"));
    git(m_repo, {QStringLiteral("mv"), QStringLiteral("a.txt"), QStringLiteral("tên [mới].txt")});
    git(m_repo, {QStringLiteral("commit"), QStringLiteral("-q"), QStringLiteral("-m"), QStringLiteral("Rename a")});
    const QString path = QStringLiteral("tên [mới].txt");
    m_w->refresh();
    QTRY_COMPARE_WITH_TIMEOUT(m_w->m_historyList->count(), 4, 10000);
    QVERIFY(waitIdle());

    m_w->showFileHistory(path);
    auto *dlg = m_w->findChild<FileHistoryDialog *>();
    QVERIFY(dlg);
    QListWidget *list = dlg->browser()->list();
    QTRY_COMPARE_WITH_TIMEOUT(list->count(), 3, 10000); // across the rename, without the unrelated commit
    QCOMPARE(list->item(1)->text(), QStringLiteral("Edit a"));
    list->setCurrentRow(1);
    QCOMPARE(dlg->browser()->currentFile().path, QStringLiteral("a.txt"));
    QTRY_VERIFY_WITH_TIMEOUT(shownText(dlg->browser()->diff()).contains(QStringLiteral("ONE")), 10000);
    QVERIFY(!shownText(dlg->browser()->diff()).contains(QStringLiteral("Unrelated")));
    shot(dlg, QStringLiteral("file history"));
    dlg->close();

    // From the files of a commit: as it was before.
    m_w->m_tabs->setCurrentIndex(1);
    m_w->showCommit(edit);
    QTRY_COMPARE_WITH_TIMEOUT(m_w->m_selectedCommit, edit, 10000);
    QTRY_COMPARE_WITH_TIMEOUT(m_w->m_commitFiles->count(), 1, 10000);
    QVERIFY(waitIdle());
    expect(QStringLiteral("commit file menu"), triggerMenu(QStringLiteral("Restore the file as before this commit…")));
    expect(QStringLiteral("restore?"), clickMessageBox(QMessageBox::Yes));
    m_w->commitFilesContextMenu(m_w->m_commitFiles->visualItemRect(m_w->m_commitFiles->item(0)).center());
    QTRY_COMPARE_WITH_TIMEOUT(read(m_repo, QStringLiteral("a.txt")), QByteArray("one\ntwo\nthree\nfour\nfive\n"), 15000);
    QVERIFY(waitChanges(1));
    // Over uncommitted changes: warns, and "No" keeps them.
    write(m_repo, path, "mine\n");
    m_w->refresh();
    QVERIFY(waitChanges(2));
    expect(QStringLiteral("restore over changes"), clickMessageBox(QMessageBox::No));
    m_w->restoreFile(path, QStringLiteral("HEAD"));
    QVERIFY(waitIdle());
    QCOMPARE(read(m_repo, path), QByteArray("mine\n"));
    expect(QStringLiteral("restore over changes, yes"), clickMessageBox(QMessageBox::Yes));
    m_w->restoreFile(path, QStringLiteral("HEAD"));
    QTRY_VERIFY_WITH_TIMEOUT(read(m_repo, path).startsWith("ONE\n"), 15000);
}

void OperationsTest::annotate()
{
    commitFile(m_repo, QStringLiteral("a.txt"), "one\nTWO\nthree\nfour\nfive\n", QStringLiteral("Edit two"));
    const QString edit = git(m_repo, {QStringLiteral("rev-parse"), QStringLiteral("HEAD")});
    write(m_repo, QStringLiteral("a.txt"), "one\nTWO\nthree\nfour\nfive\nsix\n");
    m_w->refresh();
    QVERIFY(waitChanges(1));
    m_w->annotateFile(QStringLiteral("a.txt"));
    auto *dlg = m_w->findChild<BlameDialog *>();
    QVERIFY(dlg);
    QTRY_COMPARE_WITH_TIMEOUT(dlg->blame().lines.size(), 6, 10000);
    const Blame &b = dlg->blame();
    QCOMPARE(b.commits[b.lineCommit[0]].summary, QStringLiteral("Initial commit"));
    QCOMPARE(b.commits[b.lineCommit[1]].sha, edit);
    QVERIFY(b.commits[b.lineCommit[5]].uncommitted());
    dlg->selectLine(1);
    auto *diff = dlg->findChild<DiffView *>();
    QTRY_VERIFY_WITH_TIMEOUT(shownText(diff).contains(QStringLiteral("TWO")), 10000);
    shot(dlg, QStringLiteral("annotate"));
    Theme::apply(Theme::Mode::Dark);
    QTest::qWait(100);
    shot(dlg, QStringLiteral("annotate dark"));
    Theme::apply(Theme::Mode::Light);
    dlg->annotateBefore();
    QTRY_COMPARE_WITH_TIMEOUT(dlg->blame().lines.value(1), QStringLiteral("two"), 10000);
    QCOMPARE(dlg->blame().lines.size(), 5);
    dlg->goBack();
    QTRY_COMPARE_WITH_TIMEOUT(dlg->blame().lines.size(), 6, 10000);
    dlg->close();
    // A binary file says so.
    commitFile(m_repo, QStringLiteral("bin.dat"), QByteArray("a\0b\n", 4), QStringLiteral("Binary"));
    QTRY_VERIFY_WITH_TIMEOUT(!m_w->findChild<BlameDialog *>(), 5000);
    m_w->annotateFile(QStringLiteral("bin.dat"));
    dlg = m_w->findChild<BlameDialog *>();
    QTRY_VERIFY_WITH_TIMEOUT(shownText(dlg->findChild<DiffView *>()).contains(QStringLiteral("binary")), 10000);
    dlg->close();
}

// ───────────────────────────── push preview ─────────────────────────────

void OperationsTest::previewPush()
{
    const auto off = qScopeGuard([] { QSettings().setValue(QStringLiteral("reviewPush"), false); });
    commitFile(m_repo, QStringLiteral("b.txt"), "b\n", QStringLiteral("Add b"));
    commitFile(m_repo, QStringLiteral("c.txt"), "c\n", QStringLiteral("Add c"));
    m_w->refresh();
    QTRY_COMPARE_WITH_TIMEOUT(m_w->m_ahead, 2, 10000);
    QVERIFY(waitIdle());
    m_w->m_actReviewPush->setChecked(true);
    auto remoteCount = [this](const QString &branch) { return git(m_remote, {QStringLiteral("rev-list"), QStringLiteral("--count"), branch}, false); };
    int listed = 0;
    expect(QStringLiteral("push preview, cancelled"), [&listed](QWidget *w) {
        listed = w->findChild<CommitBrowser *>()->list()->count();
        qobject_cast<QDialog *>(w)->reject();
    });
    m_w->push();
    QTRY_VERIFY_WITH_TIMEOUT(m_expected.isEmpty(), 10000);
    QVERIFY(waitIdle());
    QCOMPARE(listed, 2);
    QCOMPARE(remoteCount(QStringLiteral("main")), QStringLiteral("1"));
    expect(QStringLiteral("push preview"), [](QWidget *w) { qobject_cast<QDialog *>(w)->accept(); });
    m_w->push();
    QTRY_COMPARE_WITH_TIMEOUT(remoteCount(QStringLiteral("main")), QStringLiteral("3"), 15000);
    QVERIFY(waitIdle());

    // A new branch; turned off from the dialog.
    git(m_repo, {QStringLiteral("switch"), QStringLiteral("-q"), QStringLiteral("-c"), QStringLiteral("topic")});
    commitFile(m_repo, QStringLiteral("d.txt"), "d\n", QStringLiteral("Add d"));
    m_w->refresh();
    QTRY_COMPARE_WITH_TIMEOUT(m_w->m_branch, QStringLiteral("topic"), 10000);
    QVERIFY(waitIdle());
    expect(QStringLiteral("publish preview"), [&listed](QWidget *w) {
        listed = w->findChild<CommitBrowser *>()->list()->count();
        w->findChild<QCheckBox *>()->setChecked(false);
        qobject_cast<QDialog *>(w)->accept();
    });
    m_w->push();
    QTRY_COMPARE_WITH_TIMEOUT(remoteCount(QStringLiteral("topic")), QStringLiteral("4"), 15000);
    QVERIFY(waitIdle());
    QCOMPARE(listed, 1);
    QVERIFY(!m_w->m_actReviewPush->isChecked());
    QVERIFY(!QSettings().value(QStringLiteral("reviewPush")).toBool());
}

// ───────────────────────────── merge editor ─────────────────────────────

void OperationsTest::mergeText()
{
    using namespace Merge;
    Text t;
    QString why;
    QVERIFY(decode("\xEF\xBB\xBFone\r\ntwo\r\n", &t, &why));
    QVERIFY(t.bom && t.crlf && t.finalNewline);
    QCOMPARE(t.text, QStringLiteral("one\ntwo\n"));
    QCOMPARE(encode({QStringLiteral("one"), QStringLiteral("two")}, t, true), QByteArray("\xEF\xBB\xBFone\r\ntwo\r\n"));
    QVERIFY(decode("no end", &t, &why));
    QCOMPARE(encode({QStringLiteral("no end")}, t, false), QByteArray("no end"));
    for (const QByteArray &bad : {QByteArray("a\0b", 3), QByteArray("caf\xE9\n"), QByteArray("a\r\nb\n"), QByteArray("a\rb\n"),
                                  QByteArray("a\xE2\x80\xA8" "b\n")}) {
        why.clear();
        QVERIFY(!decode(bad, &t, &why));
        QVERIFY(!why.isEmpty());
    }
    QVERIFY(markerSize({QString(50, QLatin1Char('='))}) > 50);

    // Result lines: a removed conflict leaves no line, one blank line stays.
    const MergeChunk same{false, {QStringLiteral("top")}, {}, {}, {}};
    const MergeChunk c1{true, {}, {QStringLiteral("m")}, {}, {}};             // I added a line, they did not
    const MergeChunk c2{true, {}, {QString()}, {QStringLiteral("b")}, {QStringLiteral("t")}};
    MergeEditor e(QStringLiteral("f"), QStringLiteral("l"), QStringLiteral("r"), {c1, same, c2});
    QCOMPARE(e.conflictCount(), 2);
    QCOMPARE(e.unresolvedCount(), 2);
    e.choose(0, MergeEditor::Theirs); // nothing
    QCOMPARE(e.unresolvedCount(), 1);
    QCOMPARE(e.current(), 1); // on to the next one
    e.choose(1, MergeEditor::Mine); // one blank line
    QCOMPARE(e.unresolvedCount(), 0);
    QCOMPARE(e.resultLines(), (QStringList{QStringLiteral("top"), QString()}));
    e.choose(0, MergeEditor::Both);
    e.choose(1, MergeEditor::Both);
    QCOMPARE(e.resultLines(), (QStringList{QStringLiteral("m"), QStringLiteral("top"), QString(), QStringLiteral("t")}));
    e.choose(1, MergeEditor::Base);
    QCOMPARE(e.unresolvedCount(), 0); // on purpose
    QCOMPARE(e.resultLines(), (QStringList{QStringLiteral("m"), QStringLiteral("top"), QStringLiteral("b")}));
    // Typing settles a conflict; undo takes a choice back.
    MergeEditor typed(QStringLiteral("f"), QStringLiteral("l"), QStringLiteral("r"), {same, c2});
    typed.choose(0, MergeEditor::Theirs);
    typed.resultPane()->undo();
    QCOMPARE(typed.unresolvedCount(), 1);
    QTextCursor cur(typed.resultPane()->document()->findBlockByNumber(1));
    cur.insertText(QStringLiteral("typed "));
    QCOMPARE(typed.unresolvedCount(), 0);
    QCOMPARE(typed.resultLines(), (QStringList{QStringLiteral("top"), QStringLiteral("typed b")}));
}

void OperationsTest::mergeEditor()
{
    // Two conflicts, one change on each side that does not conflict, CRLF line ends.
    auto text = [](const QByteArray &a, const QByteArray &b, const QByteArray &c, const QByteArray &d) {
        QByteArray t = "first " + a + "\n1\n2\n3\n4\nsecond " + b + "\n5\n6\n7\n8\nthird " + c + "\n9\n10\n11\n12\nfourth " + d + "\n";
        return t.replace("\n", "\r\n");
    };
    commitFile(m_repo, QStringLiteral("m.txt"), text("base", "base", "base", "base"), QStringLiteral("Add m"));
    git(m_repo, {QStringLiteral("switch"), QStringLiteral("-q"), QStringLiteral("-c"), QStringLiteral("side")});
    commitFile(m_repo, QStringLiteral("m.txt"), text("theirs", "theirs", "theirs", "base"), QStringLiteral("Their edit"));
    git(m_repo, {QStringLiteral("switch"), QStringLiteral("-q"), QStringLiteral("main")});
    commitFile(m_repo, QStringLiteral("m.txt"), text("mine", "base", "mine", "mine"), QStringLiteral("My edit"));
    git(m_repo, {QStringLiteral("merge"), QStringLiteral("side")}, false);
    m_w->refresh();
    QVERIFY(waitChanges(1));
    m_w->m_tabs->setCurrentIndex(0);
    QVERIFY(m_w->m_changes[0].isConflicted());

    // Closed without saving: still a conflict.
    expect(QStringLiteral("merge editor, cancelled"), [this](QWidget *w) {
        qobject_cast<MergeEditor *>(w)->choose(0, MergeEditor::Mine);
        expect(QStringLiteral("discard the merge?"), clickMessageBox(QMessageBox::Yes));
        qobject_cast<QDialog *>(w)->reject();
    });
    m_w->openMergeEditor(QStringLiteral("m.txt"));
    QTRY_VERIFY_WITH_TIMEOUT(m_expected.isEmpty(), 15000);
    QVERIFY(waitIdle());
    QVERIFY(!git(m_repo, {QStringLiteral("ls-files"), QStringLiteral("-u")}).isEmpty());

    int conflicts = 0;
    bool savedTooEarly = true;
    expect(QStringLiteral("conflict menu"), triggerMenu(QStringLiteral("Merge…")));
    expect(QStringLiteral("merge editor"), [&](QWidget *w) {
        auto *e = qobject_cast<MergeEditor *>(w);
        const auto close = qScopeGuard([e] { if (e->isVisible()) e->done(QDialog::Rejected); });
        conflicts = e->conflictCount();
        e->choose(0, MergeEditor::Mine);
        auto *save = e->findChild<QPushButton *>(QStringLiteral("primary"));
        savedTooEarly = save->isEnabled();
        shot(e, QStringLiteral("merge editor"));
        Theme::apply(Theme::Mode::Dark);
        QTest::qWait(100);
        shot(e, QStringLiteral("merge editor dark"));
        Theme::apply(Theme::Mode::Light);
        e->choose(1, MergeEditor::Both);
        save->click();
    });
    m_w->changesContextMenu(m_w->m_changesList->visualItemRect(changeItem(QStringLiteral("m.txt"))).center());
    QTRY_VERIFY_WITH_TIMEOUT(m_expected.isEmpty(), 15000);
    QTRY_VERIFY_WITH_TIMEOUT(git(m_repo, {QStringLiteral("ls-files"), QStringLiteral("-u")}).isEmpty(), 15000);
    QVERIFY(waitIdle());
    QCOMPARE(conflicts, 2);
    QVERIFY(!savedTooEarly);
    QCOMPARE(read(m_repo, QStringLiteral("m.txt")), text("mine", "theirs", "mine\nthird theirs", "mine"));
}

void OperationsTest::lfsAndSubmoduleDiffs()
{
    const QString lfs = QStringLiteral(
        "diff --git a/big.bin b/big.bin\nindex 1..2 100644\n--- a/big.bin\n+++ b/big.bin\n@@ -1,3 +1,3 @@\n"
        " version https://git-lfs.github.com/spec/v1\n-oid sha256:%1\n-size 1024\n+oid sha256:%2\n+size 2097152\n")
                              .arg(QString(64, QLatin1Char('a')), QString(64, QLatin1Char('b')));
    const QString text = MainWindow::describeSpecialDiff(lfs);
    QVERIFY2(text.contains(QStringLiteral("Git LFS")), qPrintable(text));
    QVERIFY2(text.contains(QStringLiteral("KiB")) && text.contains(QStringLiteral("MiB")), qPrintable(text));
    QVERIFY(MainWindow::describeSpecialDiff(QStringLiteral("diff --git a/x b/x\n@@ -1 +1 @@\n-a\n+b\n")).isEmpty());

    // A real submodule that moved.
    const QString lib = m_tmp.path() + QStringLiteral("/case%1/lib").arg(m_caseNo);
    git(m_tmp.path(), {QStringLiteral("init"), QStringLiteral("-q"), lib});
    commitFile(lib, QStringLiteral("lib.txt"), "1\n", QStringLiteral("Lib 1"));
    git(m_repo, {QStringLiteral("-c"), QStringLiteral("protocol.file.allow=always"), QStringLiteral("submodule"), QStringLiteral("add"),
                 QStringLiteral("-q"), lib, QStringLiteral("lib")});
    git(m_repo, {QStringLiteral("commit"), QStringLiteral("-q"), QStringLiteral("-m"), QStringLiteral("Add lib")});
    commitFile(m_repo + QStringLiteral("/lib"), QStringLiteral("lib.txt"), "2\n", QStringLiteral("Lib moves on"));
    QVERIFY(waitChanges(1));
    m_w->m_tabs->setCurrentIndex(0);
    m_w->m_changesList->setCurrentItem(changeItem(QStringLiteral("lib")));
    auto *msg = m_w->m_diff->findChild<QLabel *>(QStringLiteral("diffMessage"));
    QVERIFY(msg);
    QTRY_VERIFY_WITH_TIMEOUT(msg->isVisible() && msg->text().contains(QStringLiteral("Lib moves on")), 10000);
}

// Text that comes from git must never widen the window: past the screen edge the minimize and close
// buttons cannot be reached any more.
void OperationsTest::longTextKeepsWindowOnScreen_data()
{
    QTest::addColumn<QString>("where");
    for (const char *w : {"status", "diffMessage", "branch", "banner"})
        QTest::newRow(w) << QString::fromLatin1(w);
}

void OperationsTest::longTextKeepsWindowOnScreen()
{
    QFETCH(QString, where);
    m_w->m_tabs->setCurrentIndex(0);
    QVERIFY(waitIdle());
    const int minimum = m_w->minimumSizeHint().width();
    const int width = m_w->width();
    const QString longText(600, QLatin1Char('W')); // no spaces: word wrap alone cannot break it
    if (where == QLatin1String("status")) {
        emit m_w->m_git->progress(longText);
        QCOMPARE(m_w->m_statusLabel->text(), longText);
    } else if (where == QLatin1String("diffMessage")) {
        m_w->m_diff->setMessage(longText);
    } else if (where == QLatin1String("branch")) {
        m_w->m_branch = longText;
        m_w->updateCommitButton();
    } else {
        m_w->m_operation = MainWindow::Operation::Rebase;
        m_w->m_operationBranch = longText;
        m_w->updateOperationBanner();
    }
    QTest::qWait(100);
    const int newMinimum = m_w->minimumSizeHint().width();
    const int newWidth = m_w->width();
    m_w->m_operation = MainWindow::Operation::None;
    m_w->updateOperationBanner();
    qInfo() << "minimum width" << minimum << "->" << newMinimum << ", width" << width << "->" << newWidth;
    QCOMPARE(newWidth, width);
    QVERIFY2(newMinimum <= 1000, "long text raises the window's minimum width");
}

// The box is modal: when its OK button is below the screen edge, the whole app looks frozen.
void OperationsTest::longErrorFitsOnScreen()
{
    QString text = QString(2000, QLatin1Char('W')) + QLatin1Char('\n');
    for (int i = 0; i < 400; ++i)
        text += QStringLiteral("hook output line %1: src/some/folder/file%1.ts has a problem\n").arg(i);
    QSize box;
    QString details;
    const QSize screen = m_w->screen()->availableSize();
    expect(QStringLiteral("long error"), [&](QWidget *w) {
        box = w->frameSize();
        details = qobject_cast<QMessageBox *>(w)->detailedText();
        clickMessageBox(QMessageBox::Ok)(w);
    });
    m_w->showError(QStringLiteral("Commit failed"), text);
    qInfo() << "box" << box << "screen" << screen;
    QVERIFY(box.height() <= screen.height());
    QVERIFY(box.width() <= screen.width());
    QCOMPARE(details, text); // nothing is lost
}

// git replies after the dialog is gone; the reply used to be written into the destroyed dialog.
void OperationsTest::closeGitSettingsWhileLoading()
{
    for (int i = 0; i < 5; ++i) {
        auto *dlg = new GitConfigDialog(m_w->m_git, GitConfigDialog::Scope::Local, m_repo, m_w);
        QVERIFY(m_w->m_git->runningCount() > 0);
        delete dlg;
    }
    QVERIFY(waitIdle());
}

// ───────────────────────────── syntax colours, search, patches ─────────────────────────────

// Commits must appear without F5, whoever made them.
void OperationsTest::newCommitsShowUp()
{
    auto newest = [this] { return m_w->m_historyList->count() ? m_w->m_historyList->item(0)->text() : QString(); };
    // Made in the app.
    m_w->m_tabs->setCurrentIndex(0);
    write(m_repo, QStringLiteral("a.txt"), "in the app\n");
    QVERIFY(waitChanges(1));
    setSummary(QStringLiteral("In the app"));
    m_w->commit();
    QVERIFY(waitIdle());
    m_w->m_tabs->setCurrentIndex(1);
    QTRY_COMPARE_WITH_TIMEOUT(newest(), QStringLiteral("In the app"), 5000);

    // Made by another program while this window stays the active one: changing tabs is enough.
    QVERIFY(waitIdle());
    QTest::qWait(1700);
    commitFile(m_repo, QStringLiteral("b.txt"), "b\n", QStringLiteral("Elsewhere"));
    m_w->m_tabs->setCurrentIndex(0);
    m_w->m_tabs->setCurrentIndex(1);
    QTRY_COMPARE_WITH_TIMEOUT(newest(), QStringLiteral("Elsewhere"), 5000);

    // Coming back to the window just after a refresh: later, but not never.
    QVERIFY(waitIdle());
    m_w->refresh();
    QVERIFY(waitIdle());
    m_w->m_lastRefresh.restart();
    commitFile(m_repo, QStringLiteral("b.txt"), "c\n", QStringLiteral("Right after"));
    m_w->activateWindow();
    QVERIFY(QTest::qWaitForWindowActive(m_w));
    m_w->m_lastRefresh.restart();
    QEvent back(QEvent::ActivationChange);
    QCoreApplication::sendEvent(m_w, &back);
    QTRY_COMPARE_WITH_TIMEOUT(newest(), QStringLiteral("Right after"), 5000);
}

void OperationsTest::syntaxScanner()
{
    using Syntax::Kind;
    // The scanned parts of a line as "kind:text".
    auto parts = [](const char *file, const QString &line, int state = 0, int *next = nullptr) {
        QVector<Syntax::Span> spans;
        const int end = Syntax::scan(Syntax::languageFor(QString::fromLatin1(file)), line, state, &spans);
        if (next)
            *next = end;
        QStringList out;
        int last = 0;
        for (const Syntax::Span &s : spans) {
            if (s.start < last || s.length <= 0 || s.start + s.length > line.size())
                out << QStringLiteral("BAD SPAN");
            last = s.start + s.length;
            out << QString(QLatin1Char("KSCNM"[int(s.kind)])) + QLatin1Char(':') + line.mid(s.start, s.length);
        }
        return out.join(QLatin1Char('|'));
    };
    QCOMPARE(parts("a.cpp", QStringLiteral("  return f(\"a // b\", 1'000, 'x'); // end")), QStringLiteral("K:return|S:\"a // b\"|N:1'000|S:'x'|C:// end"));
    QCOMPARE(parts("a.h", QStringLiteral("#include <x>")), QStringLiteral("M:#include"));
    QCOMPARE(parts("a.cpp", QStringLiteral("returned = x.default; s = \"a\\\"b\";")), QStringLiteral("S:\"a\\\"b\""));
    int state = 0;
    QCOMPARE(parts("a.cpp", QStringLiteral("int a; /* open"), 0, &state), QStringLiteral("K:int|C:/* open"));
    QVERIFY(state != 0);
    QCOMPARE(parts("a.cpp", QStringLiteral("close */ int b;"), state, &state), QStringLiteral("C:close */|K:int"));
    QCOMPARE(state, 0);
    QCOMPARE(parts("a.py", QStringLiteral("x = \"\"\"doc"), 0, &state), QStringLiteral("S:\"\"\"doc"));
    QCOMPARE(parts("a.py", QStringLiteral("end\"\"\" # done"), state, &state), QStringLiteral("S:end\"\"\"|C:# done"));
    QCOMPARE(parts("run.sh", QStringLiteral("if [ $# -gt 1 ]; then echo don't # no")), QStringLiteral("K:if|N:$#|N:1|K:then|C:# no"));
    QCOMPARE(parts("a.rs", QStringLiteral("fn f<'a>(c: char) { 'x' }")), QStringLiteral("K:fn|K:char|S:'x'"));
    QCOMPARE(parts("a.json", QStringLiteral("\"k\": \"v\", 12, true")), QStringLiteral("M:\"k\"|S:\"v\"|N:12|K:true"));
    QCOMPARE(parts("a.yml", QStringLiteral("  - name: it's # c")), QStringLiteral("M:name|C:# c"));
    QCOMPARE(parts("a.html", QStringLiteral("<a href=\"x\">if</a>")), QStringLiteral("M:<a|N:href|S:\"x\"|M:>|M:</a|M:>"));
    QCOMPARE(parts("q.sql", QStringLiteral("SELECT 'it''s' -- c")), QStringLiteral("K:SELECT|S:'it'|S:'s'|C:-- c"));
    QCOMPARE(parts("dir/CMakeLists.txt", QStringLiteral("SET(x ${y}) # c")), QStringLiteral("K:SET|N:${y}|C:# c"));
    QCOMPARE(parts("notes.txt", QStringLiteral("return 1")), QString());
    QCOMPARE(Syntax::languageFor(QStringLiteral("dir.cpp/file")), -1);

    // No line may produce a bad span or hang, whatever the language and state.
    const QStringList odd{QString(), QStringLiteral("\""), QStringLiteral("'"), QStringLiteral("\\"), QStringLiteral("\"\\"), QStringLiteral("$"),
                          QStringLiteral("${"), QStringLiteral("@"), QStringLiteral("#"), QStringLiteral("<"), QStringLiteral("</"), QStringLiteral("1."),
                          QStringLiteral("1..2"), QStringLiteral(":"), QStringLiteral("="), QStringLiteral("[a"), QStringLiteral("- "), QStringLiteral("- - x:"),
                          QStringLiteral("漢字 = 'ế' 😀 /* \" */ `"), QStringLiteral("*/ --> ]] \"\"\" ''' `")};
    for (const char *f : {"a.cpp", "a.cs", "a.java", "a.kt", "a.ts", "a.go", "a.rs", "a.swift", "a.dart", "a.php", "a.py", "a.rb", "a.sh", "a.ps1",
                          "a.bat", "a.sql", "a.lua", "a.css", "a.xml", "a.json", "a.yml", "a.ini", "a.cmake", "Dockerfile", "Makefile", "a.proto"}) {
        QVERIFY2(Syntax::languageFor(QString::fromLatin1(f)) >= 0, f);
        for (const QString &line : odd)
            for (int s : {0, 1, 2, 3, 9, 64})
                QVERIFY2(!parts(f, line, s).contains(QStringLiteral("BAD")), f);
    }

    // A hunk that starts inside a comment.
    const int cpp = Syntax::languageFor(QStringLiteral("a.cpp"));
    const QString text = QStringLiteral("still a comment"), close = QStringLiteral(" done */"), glob = QStringLiteral("add(\"src/**/*\")"), star = QStringLiteral(" * doc");
    QVERIFY(Syntax::initialState(cpp, {text, close}) != 0);
    QVERIFY(Syntax::initialState(cpp, {star}) != 0);
    QCOMPARE(Syntax::initialState(cpp, {text, glob, close}), 0);
    QCOMPARE(Syntax::initialState(cpp, {text}), 0);
}

void OperationsTest::syntaxColours()
{
    const QString diff = QStringLiteral(
        "diff --git a/a.cpp b/a.cpp\n--- a/a.cpp\n+++ b/a.cpp\n@@ -1,4 +1,5 @@\n int x;\n-return 1; /* old\n+return 2;\n+\treturn \"s\"; // new\n"
        " int y;\n-still */\n"
        "diff --git a/b.txt b/b.txt\n--- a/b.txt\n+++ b/b.txt\n@@ -1 +1 @@\n-return 1;\n+return 2;\n");
    DiffView view;
    view.resize(900, 500);
    view.show();
    view.setDiff(diff);
    view.grab();
    auto *u = view.findChild<UnifiedDiffView *>();
    auto formats = [u](int block) { return u->document()->findBlockByNumber(block).layout()->formats(); };
    QCOMPARE(formats(6).size(), 2); // return, 2
    QCOMPARE(formats(6).first().start, 1);
    QCOMPARE(formats(6).first().length, 6);
    QVERIFY(formats(6).first().format.foreground().color() != formats(6).last().format.foreground().color());
    QCOMPARE(formats(8).size(), 1); // the comment is only open in the old version
    QVERIFY(formats(15).isEmpty()); // a text file
    QCOMPARE(u->document()->blockCount(), int(diff.count(QLatin1Char('\n')))); // line indexes stay
    shot(&view, QStringLiteral("syntax unified"));

    // The other theme has its own colours.
    const QColor light = formats(6).first().format.foreground().color();
    Theme::apply(Theme::Mode::Dark);
    QTest::qWait(50);
    view.grab();
    QVERIFY(formats(6).first().format.foreground().color() != light);
    shot(&view, QStringLiteral("syntax unified dark"));
    { // The file names must stay readable: they used to keep the text colour of the theme before.
        const QTextBlock title = u->document()->findBlockByNumber(0);
        const QImage image = u->viewport()->grab(QRect(0, u->cursorRect(QTextCursor(title)).top(), 100, u->cursorRect(QTextCursor(title)).height())).toImage();
        int lightest = 0;
        for (int y = 3; y < image.height() - 3; ++y)
            for (int x = 8; x < qMin(60, image.width()); ++x)
                lightest = qMax(lightest, image.pixelColor(x, y).lightness());
        QVERIFY2(lightest > 150, qPrintable(QString::number(lightest)));
    }

    view.setSplit(true);
    view.grab();
    shot(&view, QStringLiteral("syntax split dark"));
    Theme::apply(Theme::Mode::Light);
    QTest::qWait(50);
    shot(&view, QStringLiteral("syntax split"));
    auto *s = view.findChild<SplitDiffView *>();
    int context = -1;
    for (int i = 0; i < s->m_rows.size(); ++i)
        if (s->m_rows[i].l.text == QLatin1String("int y;"))
            context = i;
    QVERIFY(context > 0);
    QVERIFY(s->m_rows[context].l.state != 0); // in the comment on the left only
    QCOMPARE(int(s->m_rows[context].r.state), 0);

    view.setSplit(false);
    DiffView::setSyntaxColours(false);
    view.grab();
    QVERIFY(formats(6).isEmpty());
    DiffView::setSyntaxColours(true);
    view.grab();
    QCOMPARE(formats(6).size(), 2);
}

void OperationsTest::syntaxLargeDiffIsFast()
{
    QString diff = QStringLiteral("diff --git a/x.cpp b/x.cpp\n--- a/x.cpp\n+++ b/x.cpp\n@@ -1,40000 +1,40000 @@\n");
    for (int i = 0; i < 20000; ++i)
        diff += QStringLiteral("-    if (value_%1 == 0) return call(\"text %1\", 42); // old\n+    if (value_%1 != 0) return call(\"text %1\", 43); // new\n").arg(i);
    DiffView view;
    view.resize(1200, 800);
    view.show();
    for (bool split : {false, true}) {
        view.setSplit(split);
        qint64 ms[2];
        for (bool on : {false, true}) {
            DiffView::setSyntaxColours(on);
            view.setMessage(QString());
            QElapsedTimer t;
            t.start();
            view.setDiff(diff);
            view.grab();
            ms[on] = t.elapsed();
        }
        QElapsedTimer t;
        t.start();
        view.openFind();
        view.m_findEdit->setText(QStringLiteral("value_19999"));
        view.grab();
        const qint64 search = t.elapsed();
        QCOMPARE(view.m_findCount->text(), QStringLiteral("1 of 2"));
        view.closeFind();
        qInfo() << (split ? "split" : "unified") << "chars" << diff.size() << "plain ms" << ms[0] << "coloured ms" << ms[1] << "search ms" << search;
        QVERIFY(ms[1] < 5000);
        QVERIFY(search < 2000);
    }
}

void OperationsTest::findInDiff()
{
    QByteArray before, after;
    for (int i = 0; i < 300; ++i) {
        before += "line " + QByteArray::number(i) + "\n";
        after += (i == 5 || i == 290 ? "Needle " : "line ") + QByteArray::number(i) + (i == 290 ? QByteArray(300, ' ') + "needle" : QByteArray()) + "\n";
    }
    commitFile(m_repo, QStringLiteral("f.txt"), before, QStringLiteral("Add f"));
    write(m_repo, QStringLiteral("f.txt"), after);
    QSettings().setValue(QStringLiteral("diffContext"), 0); // the whole file
    const auto restore = qScopeGuard([] { QSettings().remove(QStringLiteral("diffContext")); });
    QVERIFY(waitChanges(1));
    m_w->m_tabs->setCurrentIndex(0);
    m_w->m_changesList->setCurrentItem(changeItem(QStringLiteral("f.txt")));
    DiffView *d = m_w->m_diff;
    auto *u = d->findChild<UnifiedDiffView *>();
    auto *s = d->findChild<SplitDiffView *>();
    QTRY_VERIFY_WITH_TIMEOUT(u->toPlainText().contains(QStringLiteral("Needle 5")), 10000);
    QVERIFY(waitIdle());
    m_w->activateWindow();
    QVERIFY(QTest::qWaitForWindowActive(m_w));

    // Ctrl+F belongs to the diff only while the focus is in it.
    u->setFocus();
    QTest::keyClick(u, Qt::Key_F, Qt::ControlModifier);
    QVERIFY(d->m_findBar->isVisible());
    QVERIFY(d->m_findEdit->hasFocus());
    QCOMPARE(m_w->m_tabs->currentIndex(), 0);
    QTest::keyClicks(d->m_findEdit, QStringLiteral("needle"));
    QCOMPARE(d->m_findCount->text(), QStringLiteral("1 of 3"));
    QCOMPARE(u->verticalScrollBar()->value(), 0);
    QTest::qWait(50);
    QVERIFY(d->m_findCount->width() >= d->m_findCount->sizeHint().width());
    // The match is marked exactly where its text is.
    {
        const QTextCursor at = u->textCursor();
        const QRect r = u->cursorRect(at);
        const QImage image = u->viewport()->grab().toImage();
        const qreal dpr = image.devicePixelRatio();
        auto marked = [&](int x) { return image.pixelColor(int(x * dpr), int((r.top() + 1) * dpr)) == QColor(0xff, 0xb7, 0x4d); };
        const int width = u->fontMetrics().horizontalAdvance(QStringLiteral("Needle"));
        QVERIFY(marked(r.left() + 2) && marked(r.left() + width - 2));
        QVERIFY(!marked(r.left() - 2) && !marked(r.left() + width + 2));
    }
    shot(m_w, QStringLiteral("find in diff"));
    QTest::keyClick(d->m_findEdit, Qt::Key_Return);
    QCOMPARE(d->m_findCount->text(), QStringLiteral("2 of 3"));
    QVERIFY(u->verticalScrollBar()->value() > 0);
    QTest::keyClick(d->m_findEdit, Qt::Key_Return);
    QVERIFY(u->horizontalScrollBar()->value() > 0); // far to the right
    QVERIFY(!u->textCursor().hasSelection());       // "Discard …" must not act on the match
    QTest::keyClick(d->m_findEdit, Qt::Key_Return);
    QCOMPARE(d->m_findCount->text(), QStringLiteral("1 of 3")); // around
    QTest::keyClick(d->m_findEdit, Qt::Key_Return, Qt::ShiftModifier);
    QCOMPARE(d->m_findCount->text(), QStringLiteral("3 of 3"));
    d->m_findCase->setChecked(true);
    QVERIFY(d->m_findCount->text().endsWith(QStringLiteral("of 1")));
    d->m_findCase->setChecked(false);

    // The hidden header of the file is not searched.
    d->m_findEdit->setText(QStringLiteral("index "));
    QCOMPARE(d->m_findCount->text(), QStringLiteral("No matches"));
    d->m_findEdit->setText(QStringLiteral("line 7"));
    QCOMPARE(d->m_findCount->text(), QStringLiteral("1 of 11")); // 7, 70-79: unchanged lines count once

    d->setSplit(true);
    QCOMPARE(s->search().matches.size(), 11);
    d->m_findEdit->setText(QStringLiteral("NEEDLE"));
    d->findStep(true);
    QVERIFY(s->verticalScrollBar()->value() > 0);
    d->findStep(true);
    QVERIFY(s->horizontalScrollBar()->value() > 0);
    QTest::qWait(50);
    shot(m_w, QStringLiteral("find in split diff"));
    DiffView::setWrapLines(true);
    d->findStep(true);
    d->findStep(false);
    const DiffSearch::Match m = s->search().matches[s->search().current];
    QVERIFY(s->rowTop(m.row) + 1 >= s->verticalScrollBar()->value());
    QTest::qWait(50);
    shot(m_w, QStringLiteral("find in wrapped split diff"));
    DiffView::setWrapLines(false);

    // Esc closes the bar; the highlights go with it.
    QTest::keyClick(d->m_findEdit, Qt::Key_Escape);
    QVERIFY(!d->m_findBar->isVisible());
    QVERIFY(s->search().text.isEmpty());
    d->setSplit(false);
    m_w->m_changesList->setFocus();
    QTest::keyClick(m_w->m_changesList, Qt::Key_F3);
    QVERIFY(d->m_findBar->isVisible());
    d->closeFind();
    m_w->m_changesList->setFocus();
    QTest::keyClick(m_w->m_changesList, Qt::Key_F, Qt::ControlModifier);
    QCOMPARE(m_w->m_tabs->currentIndex(), 1); // elsewhere it still finds commits
}

void OperationsTest::filterByCode()
{
    commitFile(m_repo, QStringLiteral("c.txt"), "alpha\n", QStringLiteral("Adds alpha"));
    commitFile(m_repo, QStringLiteral("c.txt"), "alpha\nbeta\n", QStringLiteral("Mentions alpha only here"));
    commitFile(m_repo, QStringLiteral("c.txt"), "beta\n", QStringLiteral("Removes it"));
    m_w->refresh();
    QTRY_COMPARE_WITH_TIMEOUT(m_w->m_historyList->count(), 4, 10000);
    QVERIFY(waitIdle());
    auto listed = [this] {
        QStringList l;
        for (int i = 0; i < m_w->m_historyList->count(); ++i)
            l << m_w->m_historyList->item(i)->text();
        return l;
    };
    expect(QStringLiteral("filter dialog"), [](QWidget *w) {
        w->findChild<QLineEdit *>(QStringLiteral("filterCode"))->setText(QStringLiteral("ALPHA"));
        qobject_cast<QDialog *>(w)->accept();
    });
    m_w->m_filterButton->click();
    QVERIFY(waitIdle());
    QCOMPARE(listed(), (QStringList{QStringLiteral("Removes it"), QStringLiteral("Adds alpha")}));
    QVERIFY(m_w->m_filterButton->text().contains(QStringLiteral("ALPHA")));
    QVERIFY(m_w->m_statusLabel->text().isEmpty());

    // Refreshes while a search runs neither restart it nor throw its answer away.
    MainWindow::LogFilter f;
    f.code = QStringLiteral("beta");
    m_w->setLogFilter(f);
    const QPointer<QProcess> first = m_w->m_logProcess;
    const quint64 token = m_w->m_historyToken;
    QVERIFY(first);
    m_w->refresh();
    m_w->loadHistory();
    QCOMPARE(m_w->m_logProcess.data(), first.data());
    QCOMPARE(m_w->m_historyToken, token);
    QVERIFY(waitIdle());
    QCOMPARE(listed(), QStringList{QStringLiteral("Mentions alpha only here")});

    // Another filter ends the search that is running.
    f.code = QStringLiteral("alpha");
    m_w->setLogFilter(f);
    const QPointer<QProcess> old = m_w->m_logProcess;
    QVERIFY(!m_w->m_statusLabel->text().isEmpty());
    m_w->setLogFilter({});
    QVERIFY(m_w->m_statusLabel->text().isEmpty());
    QVERIFY(m_w->m_logProcess != old);
    QVERIFY(waitIdle());
    QVERIFY(!old);
    QCOMPARE(listed().size(), 4);
}

// On Windows the git on the PATH may be a launcher: the git behind it must end as well.
void OperationsTest::cancelEndsGit()
{
#ifndef Q_OS_WIN
    QSKIP("only Git for Windows has a launcher");
#else
    const QString launcher = QStringLiteral("C:/Program Files/Git/cmd/git.exe");
    if (!QFile::exists(launcher))
        QSKIP("no Git for Windows launcher");
    QProcess p;
    p.setWorkingDirectory(m_repo);
    p.start(launcher, {QStringLiteral("cat-file"), QStringLiteral("--batch")}); // waits for input
    QVERIFY(p.waitForStarted());
    const DWORD pid = DWORD(p.processId());
    auto children = [pid] {
        int n = 0;
        const HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
        PROCESSENTRY32W e{};
        e.dwSize = sizeof e;
        for (BOOL more = Process32FirstW(snapshot, &e); more; more = Process32NextW(snapshot, &e))
            n += e.th32ParentProcessID == pid && _wcsicmp(e.szExeFile, L"git.exe") == 0;
        CloseHandle(snapshot);
        return n;
    };
    QTRY_COMPARE_WITH_TIMEOUT(children(), 1, 10000);
    GitRunner::cancel(&p);
    QTRY_COMPARE_WITH_TIMEOUT(p.state(), QProcess::NotRunning, 5000);
    QTRY_COMPARE_WITH_TIMEOUT(children(), 0, 2000);
#endif
}

void OperationsTest::patchOfChanges()
{
    git(m_repo, {QStringLiteral("config"), QStringLiteral("diff.noprefix"), QStringLiteral("true")});
    commitFile(m_repo, QStringLiteral("crlf.txt"), "a\r\nb\r\n", QStringLiteral("CRLF"));
    commitFile(m_repo, QStringLiteral("gone.txt"), "gone\n", QStringLiteral("Gone"));
    commitFile(m_repo, QStringLiteral("other.txt"), "o\n", QStringLiteral("Other"));
    git(m_repo, {QStringLiteral("push"), QStringLiteral("-q")});
    git(m_peer, {QStringLiteral("pull"), QStringLiteral("-q")});
    const QByteArray binary("\0\1\2\xff", 4);
    const QString unicode = QStringLiteral("thư mục/mới [1].txt");
    write(m_repo, QStringLiteral("a.txt"), "one\nTWO\nthree\nfour\nfive\n");
    write(m_repo, QStringLiteral("crlf.txt"), "a\r\nB\r\n");
    write(m_repo, QStringLiteral("bin.dat"), binary);
    write(m_repo, unicode, "new\n");
    write(m_repo, QStringLiteral("other.txt"), "not in the patch\n");
    QVERIFY(QFile::remove(m_repo + QStringLiteral("/gone.txt")));
    QVERIFY(waitChanges(6));
    const QString file = m_tmp.path() + QStringLiteral("/case%1/changes.patch").arg(m_caseNo);
    const QStringList paths{QStringLiteral("a.txt"), QStringLiteral("crlf.txt"), QStringLiteral("bin.dat"), unicode, QStringLiteral("gone.txt")};
    const QString status = git(m_repo, {QStringLiteral("status"), QStringLiteral("--porcelain")});
    m_w->saveChangesPatch(paths, file);
    QVERIFY(waitIdle());
    QVERIFY(QFile::exists(file));
    QCOMPARE(git(m_repo, {QStringLiteral("status"), QStringLiteral("--porcelain")}), status); // the index is untouched

    // Applied in the other clone, through the dialog.
    m_w->openRepository(m_peer);
    QVERIFY(waitIdle());
    expect(QStringLiteral("apply patch"), [this](QWidget *w) {
        QVERIFY(!w->findChild<QCheckBox *>(QStringLiteral("patchCommits"))->isVisible());
        shot(w, QStringLiteral("apply patch"));
        w->findChild<QPushButton *>(QStringLiteral("primary"))->click();
    });
    m_w->applyPatch(file);
    QVERIFY(waitIdle());
    for (const QString &p : {QStringLiteral("a.txt"), QStringLiteral("crlf.txt"), QStringLiteral("bin.dat"), unicode})
        QCOMPARE(read(m_peer, p), read(m_repo, p));
    QVERIFY(!QFile::exists(m_peer + QStringLiteral("/gone.txt")));
    QCOMPARE(read(m_peer, QStringLiteral("other.txt")), QByteArray("o\n"));

    // A second time it does not fit, and nothing changes.
    const QString applied = git(m_peer, {QStringLiteral("status"), QStringLiteral("--porcelain")});
    expect(QStringLiteral("apply patch again"), [](QWidget *w) { qobject_cast<QDialog *>(w)->accept(); });
    expect(QStringLiteral("does not apply"), clickMessageBox(QMessageBox::Ok));
    m_w->applyPatch(file);
    QVERIFY(waitIdle());
    QCOMPARE(git(m_peer, {QStringLiteral("status"), QStringLiteral("--porcelain")}), applied);

    write(m_peer, QStringLiteral("not.patch"), "hello\n");
    expect(QStringLiteral("not a patch"), clickMessageBox(QMessageBox::Ok));
    m_w->applyPatch(m_peer + QStringLiteral("/not.patch"));
    QVERIFY(waitIdle());
}

void OperationsTest::patchOfCommits()
{
    const QString subject = QStringLiteral("[ui] Sửa tiếng Việt với một tiêu đề dài đến mức phải xuống dòng trong thư");
    commitFile(m_repo, QStringLiteral("crlf.txt"), "a\r\nb\r\n", QStringLiteral("CRLF"));
    git(m_repo, {QStringLiteral("push"), QStringLiteral("-q")});
    git(m_peer, {QStringLiteral("pull"), QStringLiteral("-q")});
    commitFile(m_repo, QStringLiteral("crlf.txt"), "a\r\nB\r\n", subject);
    commitFile(m_repo, QStringLiteral("a.txt"), "one\nTWO\nthree\nfour\nfive\n", QStringLiteral("Second"));
    m_w->refresh();
    QTRY_COMPARE_WITH_TIMEOUT(m_w->m_historyList->count(), 4, 10000);
    const QString file = m_tmp.path() + QStringLiteral("/case%1/commits.patch").arg(m_caseNo);
    m_w->saveCommitsPatch({m_w->m_commits[1].sha, m_w->m_commits[0].sha}, file);
    QVERIFY(waitIdle());
    QFile f(file);
    QVERIFY(f.open(QIODevice::ReadOnly));
    const PatchInfo info = PatchInfo::parse(f.readAll());
    QCOMPARE(info.subjects, (QStringList{subject, QStringLiteral("Second")})); // oldest first
    QCOMPARE(info.files, 2);
    QVERIFY(!info.diff.contains(QStringLiteral("\n-- ")));

    // One commit that is not the last one: that commit only.
    const QString single = m_tmp.path() + QStringLiteral("/case%1/single.patch").arg(m_caseNo);
    m_w->saveCommitsPatch({m_w->m_commits[1].sha}, single);
    QVERIFY(waitIdle());
    QFile sf(single);
    QVERIFY(sf.open(QIODevice::ReadOnly));
    QCOMPARE(PatchInfo::parse(sf.readAll()).subjects, QStringList{subject});

    m_w->openRepository(m_peer);
    QVERIFY(waitIdle());
    const QString head = git(m_peer, {QStringLiteral("rev-parse"), QStringLiteral("HEAD")});
    auto accept = [this](QWidget *w) {
        QVERIFY(w->findChild<QCheckBox *>(QStringLiteral("patchCommits"))->isChecked());
        shot(w, QStringLiteral("apply commits"));
        qobject_cast<QDialog *>(w)->accept();
    };
    // The second commit does not fit: the first one is taken back, other work stays.
    write(m_peer, QStringLiteral("a.txt"), "my own work\n");
    expect(QStringLiteral("apply commits"), accept);
    expect(QStringLiteral("does not apply"), clickMessageBox(QMessageBox::Ok));
    m_w->applyPatch(file);
    QVERIFY(waitIdle());
    QCOMPARE(git(m_peer, {QStringLiteral("rev-parse"), QStringLiteral("HEAD")}), head);
    QCOMPARE(read(m_peer, QStringLiteral("a.txt")), QByteArray("my own work\n"));
    QVERIFY(!QDir(m_peer + QStringLiteral("/.git/rebase-apply")).exists());
    QCOMPARE(int(m_w->m_operation), int(MainWindow::Operation::None));

    git(m_peer, {QStringLiteral("checkout"), QStringLiteral("-q"), QStringLiteral("--"), QStringLiteral("a.txt")});
    expect(QStringLiteral("apply commits"), accept);
    m_w->applyPatch(file);
    QVERIFY(waitIdle());
    QCOMPARE(git(m_peer, {QStringLiteral("log"), QStringLiteral("-2"), QStringLiteral("--format=%s")}), QStringLiteral("Second\n") + subject);
    QCOMPARE(read(m_peer, QStringLiteral("crlf.txt")), QByteArray("a\r\nB\r\n"));
    QCOMPARE(git(m_peer, {QStringLiteral("status"), QStringLiteral("--porcelain")}), QString());
}

void OperationsTest::patchParsing()
{
    // Written by plain `diff -u`: no git header, time stamps.
    PatchInfo p = PatchInfo::parse("--- a/x.txt\t2020-01-01\n+++ b/x.txt\t2020-01-02\n@@ -1,2 +1 @@\n one\n--- two\n");
    QCOMPARE(p.files, 1);
    QVERIFY(p.subjects.isEmpty());
    QVERIFY(p.diff.contains(QStringLiteral("+++ b/x.txt\n")));
    QVERIFY(p.diff.endsWith(QStringLiteral("--- two\n"))); // a removed line that looks like a header
    QCOMPARE(PatchInfo::parse("just text\n").files, 0);
    QCOMPARE(PatchInfo::parse(QByteArray()).files, 0);
    QCOMPARE(PatchInfo::decodeHeader(QStringLiteral("a =?UTF-8?q?b=20=E1=BA=BF?= =?utf-8?B?Yw==?= d")), QStringLiteral("a b ếc d"));
    QCOMPARE(PatchInfo::fileName(QStringLiteral("Fix: a/b \"c\"…")), QStringLiteral("Fix-a-b-c.patch"));
    QCOMPARE(PatchInfo::fileName(QStringLiteral("///")), QStringLiteral("changes.patch"));
}

// Sends every API call to a local server, which answers /user for one token only.
class FakeHosting : public QNetworkAccessManager
{
public:
    FakeHosting()
    {
        m_server.listen(QHostAddress::LocalHost);
        connect(&m_server, &QTcpServer::newConnection, this, [this] {
            QTcpSocket *s = m_server.nextPendingConnection();
            connect(s, &QTcpSocket::disconnected, s, &QObject::deleteLater);
            connect(s, &QTcpSocket::readyRead, s, [s] {
                const QByteArray request = s->property("request").toByteArray() + s->readAll();
                s->setProperty("request", request);
                if (!request.contains("\r\n\r\n"))
                    return;
                const bool ok = request.toLower().contains("authorization: bearer fake-1\r\n");
                const QByteArray body = ok ? "{\"username\":\"tester\",\"name\":\"Test\",\"commit_email\":\"tester@example.test\"}" : "{}";
                s->write((ok ? "HTTP/1.1 200 OK" : "HTTP/1.1 401 Unauthorized") + QByteArray("\r\nConnection: close\r\nContent-Length: ")
                         + QByteArray::number(body.size()) + "\r\n\r\n" + body);
                s->disconnectFromHost();
            });
        });
    }
    QStringList urls;

protected:
    QNetworkReply *createRequest(Operation op, const QNetworkRequest &request, QIODevice *data) override
    {
        urls << request.url().toString();
        QNetworkRequest local(request);
        local.setUrl(QUrl(QStringLiteral("http://127.0.0.1:%1/").arg(m_server.serverPort())));
        return QNetworkAccessManager::createRequest(op, local, data);
    }

private:
    QTcpServer m_server;
};

void OperationsTest::signInSavedByGit()
{
    // A credential helper that knows a GitLab server (used by the open repository), one with a revoked
    // token and one that is neither GitHub nor GitLab.
    const QString config = m_tmp.path() + QStringLiteral("/gitconfig");
    QFile f(config);
    QVERIFY(f.open(QIODevice::ReadOnly));
    const QByteArray before = f.readAll();
    f.close();
    auto writeConfig = [&](const QByteArray &data) {
        QFile out(config);
        return out.open(QIODevice::WriteOnly) && out.write(data) == data.size();
    };
    auto helper = [](const QByteArray &host, const QByteArray &token) {
        return "[credential \"https://" + host + "\"]\n\thelper = \"!f() { echo username=oauth2; echo password=" + token + "; }; f\"\n";
    };
    FakeHosting net;
    HostingApi::instance().setNetwork(&net);
    AccountStore &store = AccountStore::instance();
    const auto restore = qScopeGuard([&] {
        for (const Account &a : store.accounts())
            store.remove(a);
        HostingApi::instance().setNetwork(new QNetworkAccessManager(&HostingApi::instance()));
        writeConfig(before);
    });
    QVERIFY(writeConfig(before + helper("gitlab.example.test", "fake-1") + helper("gitlab-old.example.test", "fake-2")
                        + helper("dev.example.test", "fake-1")));
    for (const char *host : {"gitlab.example.test", "gitlab-old.example.test", "dev.example.test"})
        git(m_repo, {QStringLiteral("remote"), QStringLiteral("add"), QString::fromLatin1(host).section(QLatin1Char('.'), 0, 0),
                     QStringLiteral("https://%1/a/b.git").arg(QLatin1String(host))});
    QSettings().setValue(QStringLiteral("repositories"), QStringList{m_repo});
    QVERIFY(store.accounts().isEmpty());

    // Publishing finds the sign-in and does not ask to connect an account.
    QString title;
    int choices = 0;
    expect(QStringLiteral("publish dialog"), [&](QWidget *w) {
        title = QString::fromLatin1(w->metaObject()->className());
        if (const auto *c = w->findChild<QComboBox *>())
            choices = c->count();
        qobject_cast<QDialog *>(w)->reject();
    });
    m_w->m_remotes.clear();
    m_w->publishToHosting();
    QTRY_VERIFY_WITH_TIMEOUT(m_expected.isEmpty(), 30000);
    QCOMPARE(title, QStringLiteral("PublishDialog"));
    QCOMPARE(choices, 1);
    QCOMPARE(store.accounts().size(), 1);
    const Account account = store.accounts().first();
    QCOMPARE(account.displayName(), QStringLiteral("tester @ gitlab.example.test"));
    QVERIFY(account.fromGit);
    QVERIFY(store.tokenHosts().isEmpty()); // git keeps using its own helper
    QVERIFY(!net.urls.join(QLatin1Char(' ')).contains(QStringLiteral("dev.example.test")));

    // The token is read from git each time and is not in the settings.
    QString token;
    store.token(account, [&](const QString &t, const QString &) { token = t; });
    QTRY_COMPARE_WITH_TIMEOUT(token, QStringLiteral("fake-1"), 30000);
    QSettings().sync();
    QFile settings(QSettings().fileName());
    QVERIFY(settings.open(QIODevice::ReadOnly));
    QVERIFY(!settings.readAll().contains("fake-1"));

    // The Accounts window lists it and names the sign-in that did not work.
    expect(QStringLiteral("accounts"), rejectDialog());
    m_w->m_actAccounts->trigger();
    QString problems;
    bool done = false;
    store.discover([&](const QString &p) { problems = p; done = true; });
    QTRY_VERIFY_WITH_TIMEOUT(done, 30000);
    QVERIFY2(problems.startsWith(QStringLiteral("gitlab-old.example.test: ")), qPrintable(problems));

    // A removed account stays removed until it is added by hand, with an empty token.
    store.remove(account);
    done = false;
    store.discover([&](const QString &) { done = true; });
    QTRY_VERIFY_WITH_TIMEOUT(done, 30000);
    QVERIFY(store.accounts().isEmpty());
    AddAccountDialog dlg(Account::GitLab);
    dlg.findChildren<QLineEdit *>().first()->setText(QStringLiteral("gitlab.example.test"));
    dlg.accept();
    QTRY_COMPARE_WITH_TIMEOUT(dlg.result(), int(QDialog::Accepted), 30000);
    QCOMPARE(store.accounts().size(), 1);
}

// Committing without user.name / user.email: known ones are offered and the commit goes on.
void OperationsTest::missingNameAndEmail()
{
    const QString config = m_tmp.path() + QStringLiteral("/gitconfig");
    const QByteArray before = read(m_tmp.path(), QStringLiteral("gitconfig"));
    const QByteArray noIdentity = "[user]\n\tuseConfigOnly = true\n[core]\n\tautocrlf = false\n"
                                  "[credential \"https://gitlab.example.test\"]\n"
                                  "\thelper = \"!f() { echo username=oauth2; echo password=fake-1; }; f\"\n";
    FakeHosting net;
    HostingApi::instance().setNetwork(&net);
    AccountStore &store = AccountStore::instance();
    const auto restore = qScopeGuard([&] {
        for (const Account &a : store.accounts())
            store.remove(a);
        QSettings().remove(QStringLiteral("accountsRemovedHosts"));
        HostingApi::instance().setNetwork(new QNetworkAccessManager(&HostingApi::instance()));
        write(m_tmp.path(), QStringLiteral("gitconfig"), before);
    });
    QSettings().remove(QStringLiteral("accountsRemovedHosts"));
    write(m_tmp.path(), QStringLiteral("gitconfig"), noIdentity);
    const QString url = QStringLiteral("https://gitlab.example.test/a/b.git");
    for (const QString &dir : {m_repo, m_peer})
        git(dir, {QStringLiteral("remote"), QStringLiteral("set-url"), QStringLiteral("origin"), url});
    git(m_peer, {QStringLiteral("config"), QStringLiteral("user.name"), QStringLiteral("Peer Name")});
    git(m_peer, {QStringLiteral("config"), QStringLiteral("user.email"), QStringLiteral("peer@example.test")});
    m_w->m_repos = {m_repo, m_peer};
    QSettings().setValue(QStringLiteral("repositories"), m_w->m_repos);

    auto author = [this] { return git(m_repo, {QStringLiteral("log"), QStringLiteral("-1"), QStringLiteral("--format=%s|%an|%ae")}); };
    auto commitNow = [this](const QByteArray &text, const QString &subject) {
        m_w->m_tabs->setCurrentIndex(0);
        write(m_repo, QStringLiteral("a.txt"), text);
        QVERIFY(waitChanges(1));
        setSummary(subject);
        m_w->commit();
    };

    // 1. Another repository on the same server has them.
    expect(QStringLiteral("identity of the other repository"), clickMessageBox(QMessageBox::Yes));
    commitNow("first\n", QStringLiteral("First"));
    QTRY_COMPARE_WITH_TIMEOUT(author(), QStringLiteral("First|Peer Name|peer@example.test"), 30000);
    QVERIFY(waitIdle());
    QVERIFY(net.urls.isEmpty()); // no need to ask the server
    QCOMPARE(git(m_repo, {QStringLiteral("config"), QStringLiteral("--local"), QStringLiteral("user.email")}), QStringLiteral("peer@example.test"));
    QCOMPARE(read(m_tmp.path(), QStringLiteral("gitconfig")), noIdentity); // the computer-wide settings are untouched

    // 2. Only the account knows them.
    for (const QString &dir : {m_repo, m_peer})
        git(dir, {QStringLiteral("config"), QStringLiteral("--remove-section"), QStringLiteral("user")});
    expect(QStringLiteral("identity of the account"), clickMessageBox(QMessageBox::Yes));
    commitNow("second\n", QStringLiteral("Second"));
    QTRY_COMPARE_WITH_TIMEOUT(author(), QStringLiteral("Second|Test|tester@example.test"), 30000);
    QVERIFY(waitIdle());

    // 3. Cancelling commits nothing and keeps the message.
    git(m_repo, {QStringLiteral("config"), QStringLiteral("--remove-section"), QStringLiteral("user")});
    expect(QStringLiteral("cancelled"), clickMessageBox(QMessageBox::Cancel));
    commitNow("third\n", QStringLiteral("Third"));
    QTRY_VERIFY_WITH_TIMEOUT(m_expected.isEmpty(), 30000);
    QVERIFY(waitIdle());
    QVERIFY(author().startsWith(QStringLiteral("Second|")));
    QCOMPARE(m_w->m_summary->text(), QStringLiteral("Third"));

    // GitHub: the public address, else the private one meant for commits.
    Account gh;
    gh.host = QStringLiteral("github.com");
    gh.login = QStringLiteral("tester");
    QCOMPARE(Hosting::commitEmail(gh, QJsonObject{{QStringLiteral("id"), 42}}), QStringLiteral("42+tester@users.noreply.github.com"));
    QCOMPARE(Hosting::commitEmail(gh, QJsonObject{{QStringLiteral("id"), 42}, {QStringLiteral("email"), QStringLiteral("t@example.test")}}),
             QStringLiteral("t@example.test"));
}

#ifdef Q_OS_WIN
// Answers "no frame" when Windows asks for the size of the window's frame.
class NoFrame : public QAbstractNativeEventFilter
{
public:
    bool nativeEventFilter(const QByteArray &, void *message, qintptr *result) override
    {
        const MSG *msg = static_cast<MSG *>(message);
        if (msg->message != WM_NCCALCSIZE || !msg->wParam)
            return false;
        *result = 0;
        return true;
    }
};
#endif

// The title bar with the close button disappeared and stayed away.
void OperationsTest::lostWindowFrameComesBack()
{
#ifdef Q_OS_WIN
    if (QGuiApplication::platformName() != QLatin1String("windows"))
        QSKIP("needs real windows (QT_QPA_PLATFORM=windows)");
    const HWND hwnd = reinterpret_cast<HWND>(m_w->winId());
    auto frameHeight = [hwnd] {
        RECT window, client;
        GetWindowRect(hwnd, &window);
        GetClientRect(hwnd, &client);
        return int(window.bottom - window.top - client.bottom);
    };
    QTest::qWait(400); // the check that follows showing the window is over
    const int before = frameHeight();
    QVERIFY(before > 0);
    NoFrame filter;
    qApp->installNativeEventFilter(&filter);
    SetWindowPos(hwnd, nullptr, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED);
    qApp->removeNativeEventFilter(&filter);
    QCOMPARE(frameHeight(), 0);
    QTRY_COMPARE_WITH_TIMEOUT(frameHeight(), before, 5000);
#else
    QSKIP("Windows only");
#endif
}

void OperationsTest::noClippedTextInDialogs()
{
    if (!m_clipped.isEmpty())
        qWarning().noquote() << "clipped text:\n  " + m_clipped.join(QStringLiteral("\n  "));
    QVERIFY2(m_clipped.isEmpty(), "some text is clipped, see the warnings above");
}

QTEST_MAIN(OperationsTest)
#include "tst_operations.moc"
