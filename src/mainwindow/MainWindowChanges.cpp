// The Changes tab: the list of changed files and their diffs.

#include "mainwindow/MainWindow.h"

#include "diff/DiffView.h"
#include "diff/ImageDiffView.h"
#include "git/GitRunner.h"
#include "mainwindow/MainWindowShared.h"
#include "ui/Icons.h"
#include "ui/Widgets.h"

#include <QAction>
#include <QCheckBox>
#include <QClipboard>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QGuiApplication>
#include <QLabel>
#include <QListWidget>
#include <QLocale>
#include <QMenu>
#include <QMessageBox>
#include <QRegularExpression>
#include <QSet>
#include <QSettings>
#include <QTabWidget>
#include <algorithm>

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
        if (first.x == first.y && !first.isDeleted()) { // UU or AA: both sides have the file
            menu.addAction(tr("Merge…"), this, [this, path] { openMergeEditor(path); });
            menu.addSeparator();
        }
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
    menu.addAction(tr("Save as patch…"), this, [this, selPaths] { saveChangesPatch(selPaths); });
    menu.addSeparator();
    if (indexes.size() == 1) {
        menu.addAction(tr("Open file"), this, [this, first] { openFile(absPath(first.path)); });
        menu.addAction(tr("Open in external editor"), this, [this, first] { openInEditor(absPath(first.path)); });
        menu.addAction(fileManagerName(), this, [this, first] { openInFileManager(absPath(first.path)); });
        if (!first.isNew()) {
            menu.addSeparator();
            menu.addAction(tr("File history"), this, [this, first] { showFileHistory(first.origPath.isEmpty() ? first.path : first.origPath); });
            menu.addAction(tr("Annotate (who changed each line)"), this, [this, first] { annotateFile(first.path); })->setEnabled(!first.isDeleted());
            menu.addSeparator();
        }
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
