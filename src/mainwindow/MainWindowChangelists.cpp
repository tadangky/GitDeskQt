// Changelists: named groups of changed files.

#include "mainwindow/MainWindow.h"

#include <QAction>
#include <QCryptographicHash>
#include <QDir>
#include <QInputDialog>
#include <QLineEdit>
#include <QListWidget>
#include <QMenu>
#include <QSettings>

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
    menu.addAction(tr("Save as patch…"), this, [this, paths] { saveChangesPatch(paths); })->setEnabled(!paths.isEmpty());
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
