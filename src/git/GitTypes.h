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
    QStringList parents;
    QStringList refs; // decorations: "HEAD -> main", "tag: v1.0", "origin/main"
};

struct FileCommit
{
    CommitInfo commit;
    FileChange change; // the file as this commit left it (its name may differ from today's)
};

// `git blame --porcelain`
struct BlameCommit
{
    QString sha; // all zeros: not committed yet
    QString author;
    QDateTime date;
    QString summary;
    QString path;
    QString previousSha, previousPath; // the version before this commit, if any
    bool uncommitted() const { return !sha.isEmpty() && sha.count(QLatin1Char('0')) == sha.size(); }
};
struct Blame
{
    QVector<BlameCommit> commits;
    QVector<int> lineCommit; // per line of the file: index into commits
    QStringList lines;
};

namespace GitParse {
QVector<FileChange> status(const QByteArray &raw);     // status --porcelain=v1 -z
QVector<FileChange> nameStatus(const QByteArray &raw); // --name-status -z
extern const char kLogFormat[];                        // --format argument whose output log() reads
QVector<CommitInfo> log(const QByteArray &raw);
QVector<FileCommit> fileLog(const QByteArray &raw);    // log -z --name-status with kLogFormat

Blame blame(const QByteArray &raw);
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
