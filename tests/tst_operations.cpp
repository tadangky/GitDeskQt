// End-to-end tests for GitDesk Qt.
//
// Each test drives the real MainWindow against throw-away repositories: a bare "remote", a working
// clone opened in the window and a second clone that plays "someone else". Actions are invoked the
// way the buttons and menus invoke them, dialogs are answered by a watcher, and the result is checked
// with git itself. Nothing outside a temporary folder is touched (settings, git config, HOME).
//
// The watcher also checks every dialog it sees for clipped text (a button or label narrower than its
// text) and saves a screenshot of it in the folder printed at start-up.

#include "GitRunner.h"
#include "MainWindow.h"
#include "Theme.h"

#include <QAbstractButton>
#include <QApplication>
#include <QCheckBox>
#include <QComboBox>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QInputDialog>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMenu>
#include <QMessageBox>
#include <QPlainTextEdit>
#include <QProcess>
#include <QPushButton>
#include <QSettings>
#include <QStyleFactory>
#include <QTabWidget>
#include <QTemporaryDir>
#include <QTimer>
#include <QtTest>

#include <functional>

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
    QSettings().setValue(QStringLiteral("theme"), 1); // light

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
    expect(QStringLiteral("branch to delete"), chooseInInput(QStringLiteral("scratch")));
    expect(QStringLiteral("delete confirmation"), clickMessageBox(QMessageBox::Yes));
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

QTEST_MAIN(OperationsTest)
#include "tst_operations.moc"
