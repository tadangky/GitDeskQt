#pragma once

// Helpers used by several of the MainWindow*.cpp files.

#include "git/GitTypes.h"
#include "ui/Widgets.h"

#include <QSet>
#include <QStringList>
#include <functional>

class QListWidget;
class QListWidgetItem;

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
                  const QString &scope = QString(), int baseDepth = -1, bool hiddenBase = false);
// Hides the rows below collapsed groups and updates the arrows, without rebuilding the list.
void applyCollapsed(QListWidget *list, const QSet<QString> &collapsed);
QString displayPath(const FileChange &c);
QString untrackedAsDiff(const QString &absPath, const QString &relPath);
// Names that git would parse as an option ("--upload-pack=…"). Ref names from a remote are untrusted.
bool optionLike(const QString &name);
// Shows a conflicted file as a diff: the "ours" side of each conflict as removed (red) lines,
// the "theirs" side as added (green) lines, so the split view puts the two versions side by side.
QString conflictAsDiff(const QString &absPath, const QString &relPath, bool rebase);
QString fileManagerName();
// Quoted for the POSIX shell that git runs commands with.
QString shellQuote(const QString &s);
// A commit message as summary and description.
QStringList splitMessage(const QString &msg);
