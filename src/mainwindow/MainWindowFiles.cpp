// One file across commits: history, annotate, restore; opening files and folders in other programs.

#include "mainwindow/MainWindow.h"

#include "dialogs/BlameDialog.h"
#include "dialogs/CommitBrowser.h"
#include "git/GitRunner.h"
#include "ui/Widgets.h"

#include <QAction>
#include <QClipboard>
#include <QDesktopServices>
#include <QDir>
#include <QFileDialog>
#include <QFileInfo>
#include <QGuiApplication>
#include <QInputDialog>
#include <QListWidget>
#include <QMenu>
#include <QMessageBox>
#include <QProcess>
#include <QSettings>
#include <QStandardPaths>
#include <QUrl>
#include <algorithm>

FileWindowActions MainWindow::fileActions()
{
    const QString repo = m_repo;
    auto guard = [this, repo](auto what) { // the window may outlive the choice of repository
        if (repo == m_repo)
            what();
        else
            QMessageBox::information(this, tr("Another repository is open"), tr("Open %1 again first.").arg(QDir::toNativeSeparators(repo)));
    };
    FileWindowActions a;
    a.showInHistory = [this, guard](const QString &sha) { guard([&] { showCommit(sha); }); };
    a.annotate = [this, guard](const QString &sha, const QString &path) { guard([&] { annotateFile(path, sha); }); };
    a.restore = [this, guard](const QString &rev, const QString &path) { guard([&] { restoreFile(path, rev); }); };
    return a;
}

void MainWindow::showFileHistory(const QString &path, const QString &rev)
{
    (new FileHistoryDialog(m_git, m_repo, path, rev, fileActions(), this))->show();
}

void MainWindow::annotateFile(const QString &path, const QString &rev)
{
    (new BlameDialog(m_git, m_repo, path, rev, fileActions(), this))->show();
}

// Puts one file back as it was at `rev`; the result shows up as an uncommitted change.
void MainWindow::restoreFile(const QString &path, const QString &rev)
{
    if (m_repo.isEmpty())
        return;
    const bool changed = std::any_of(m_changes.cbegin(), m_changes.cend(), [&](const FileChange &c) { return c.path == path; });
    const bool parent = rev.endsWith(QLatin1Char('^'));
    const QString at = rev.left(8);
    QMessageBox box(changed ? QMessageBox::Warning : QMessageBox::Question, tr("Restore file"),
                    (parent ? tr("Restore %1 as it was before commit %2?") : tr("Restore %1 as it was at commit %2?")).arg(path, at)
                        + QStringLiteral("\n\n")
                        + (changed ? tr("This file has changes that are not committed. They will be lost.")
                                   : tr("The restored version shows up in Changes; commit it to keep it.")),
                    QMessageBox::Yes | QMessageBox::No, this);
    box.setTextFormat(Qt::PlainText);
    box.setDefaultButton(changed ? QMessageBox::No : QMessageBox::Yes);
    const QString repo = m_repo;
    if (box.exec() != QMessageBox::Yes || repo != m_repo)
        return;
    runOp(tr("Restoring %1").arg(path), repo,
          {QStringLiteral("--literal-pathspecs"), QStringLiteral("restore"), QStringLiteral("--source=") + rev, QStringLiteral("--worktree"),
           QStringLiteral("--"), path});
}

void MainWindow::commitFilesContextMenu(const QPoint &pos)
{
    QListWidgetItem *item = m_commitFiles->itemAt(pos);
    if (!item || m_selectedCommit.isEmpty() || !item->data(ChangeDelegate::FolderRole).toString().isEmpty())
        return;
    const QString path = item->data(Qt::UserRole).toString();
    const QString orig = item->data(Qt::UserRole + 1).toString();
    const QChar status = item->data(Qt::UserRole + 2).toChar();
    const QString sha = m_selectedCommit;
    const bool deleted = status == QLatin1Char('D');
    QMenu menu(this);
    menu.addAction(tr("File history"), this, [this, path, sha] { showFileHistory(path, sha); });
    menu.addAction(tr("Annotate (who changed each line)"), this, [this, path, sha] { annotateFile(path, sha); })->setEnabled(!deleted);
    menu.addSeparator();
    menu.addAction(tr("Restore the file as of this commit…"), this, [this, path, sha] { restoreFile(path, sha); })->setEnabled(!deleted);
    menu.addAction(tr("Restore the file as before this commit…"), this,
                   [this, path, orig, sha] { restoreFile(orig.isEmpty() ? path : orig, sha + QLatin1Char('^')); })
        ->setEnabled(status != QLatin1Char('A'));
    menu.addSeparator();
    menu.addAction(tr("Copy path"), this, [path] { QGuiApplication::clipboard()->setText(path); });
    menu.exec(m_commitFiles->viewport()->mapToGlobal(pos));
}

#ifdef Q_OS_WIN
#  ifndef NOMINMAX
#    define NOMINMAX
#  endif
#  include <windows.h>
#endif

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
