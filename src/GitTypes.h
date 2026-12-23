#pragma once

#include <QDateTime>
#include <QString>
#include <QSet>
#include <QStringList>
#include <QVector>

// One entry of `git status --porcelain=v1` (x = index, y = worktree),
// also reused for `--name-status` output (status letter in x).
struct FileChange
{
    char x = ' ';
    char y = ' ';
    QString path;
    QString origPath; // rename/copy source

    bool isUntracked() const { return x == '?'; }
    bool isConflicted() const
    {
        return x == 'U' || y == 'U' || (x == 'A' && y == 'A') || (x == 'D' && y == 'D');
    }
    bool isNew() const { return x == '?' || x == 'A'; }
    bool isDeleted() const { return x == 'D' || y == 'D'; }
    bool isRenamed() const { return x == 'R' || y == 'R' || x == 'C'; }
};

struct CommitInfo
{
    QString sha;
    QString shortSha;
    QString author;
    QString email;
    QString date; // ISO 8601
    QString subject;
    QStringList refs; // decorations: "HEAD -> main", "tag: v1.0", "origin/main"
};

namespace GitParse {
QVector<FileChange> status(const QByteArray &raw);     // status --porcelain=v1 -z
QVector<FileChange> nameStatus(const QByteArray &raw); // --name-status -z
QVector<CommitInfo> log(const QByteArray &raw);        // see MainWindow::loadHistory format
QString relativeTime(const QString &isoDate);
QString dateTime(const QString &isoDate); // local time in the user's date format
// The date format: a QDateTime pattern, or kSystemDateFormat for the short format of the system.
inline const QString kDefaultDateFormat = QStringLiteral("yyyy-MM-dd HH:mm");
inline const QString kSystemDateFormat = QStringLiteral("system");
QString dateFormat();
void setDateFormat(const QString &format);     // remembered; the default replaces an invalid one
bool isValidDateFormat(const QString &format); // shows some part of the date and is not too long
QString formatDate(const QDateTime &dt, const QString &format);
// Patch with only the picked lines of a one-file `git diff HEAD` (line indexes in `excluded` are left out).
QByteArray partialPatch(const QString &diff, const QSet<int> &excluded, QString *error = nullptr);
// Patch that, applied in reverse to the working tree (git apply -R --recount), undoes only the
// changed lines of `diff` listed in `chosen` (indexes of diff lines); other changes stay.
QByteArray discardPatch(const QString &diff, const QSet<int> &chosen);
} // namespace GitParse
