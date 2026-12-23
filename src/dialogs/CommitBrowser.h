#pragma once

#include "git/GitTypes.h"

#include <QDialog>
#include <QHash>
#include <QSplitter>
#include <functional>

class DiffView;
class GitRunner;
class QListWidget;

// A list of commits next to the changes of the selected one.
class CommitBrowser : public QSplitter
{
    Q_OBJECT
public:
    CommitBrowser(GitRunner *git, const QString &repo, QWidget *parent = nullptr);

    void setCommits(const QVector<CommitInfo> &commits);
    void setFileCommits(const QVector<FileCommit> &commits); // shows only that file's changes
    void setMessage(const QString &text);
    QListWidget *list() const { return m_list; }
    DiffView *diff() const { return m_diff; }
    QString currentSha() const;
    FileChange currentFile() const { return m_files.value(currentSha()); }

private:
    void showCurrent();

    GitRunner *m_git;
    QString m_repo;
    QListWidget *m_list;
    DiffView *m_diff;
    QHash<QString, FileChange> m_files;
    quint64 m_token = 0;
};

// What the file windows below ask the main window to do.
struct FileWindowActions
{
    std::function<void(const QString &sha)> showInHistory;
    std::function<void(const QString &sha, const QString &path)> annotate;
    std::function<void(const QString &rev, const QString &path)> restore;
};

// Shows the changes of one commit to one file (an image as before / after pictures).
void showFileCommit(GitRunner *git, const QString &repo, DiffView *diff, const QString &sha, const FileChange &file,
                    std::function<bool()> stillWanted);

// Every commit that changed one file, followed across renames.
class FileHistoryDialog : public QDialog
{
    Q_OBJECT
public:
    FileHistoryDialog(GitRunner *git, const QString &repo, const QString &path, const QString &rev,
                      const FileWindowActions &actions, QWidget *parent = nullptr);
    CommitBrowser *browser() const { return m_browser; }

private:
    void contextMenu(const QPoint &pos);

    FileWindowActions m_actions;
    CommitBrowser *m_browser;
};
