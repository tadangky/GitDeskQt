#include "git/GitTypes.h"

#include <QRegularExpression>
#include <QSet>

#include <QCoreApplication>
#include <QDateTime>
#include <QHash>
#include <QList>
#include <QLocale>
#include <QSettings>

namespace GitParse {

QVector<FileChange> status(const QByteArray &raw)
{
    QVector<FileChange> list;
    const QList<QByteArray> parts = raw.split('\0');
    for (int i = 0; i < parts.size(); ++i) {
        const QByteArray &e = parts.at(i);
        if (e.size() < 4)
            continue;
        FileChange c;
        c.x = e.at(0);
        c.y = e.at(1);
        c.path = QString::fromUtf8(e.mid(3));
        // In -z mode the rename source follows as a separate field.
        if ((c.x == 'R' || c.x == 'C' || c.y == 'R' || c.y == 'C') && i + 1 < parts.size())
            c.origPath = QString::fromUtf8(parts.at(++i));
        list.push_back(c);
    }
    return list;
}

QVector<FileChange> nameStatus(const QByteArray &raw)
{
    QVector<FileChange> list;
    const QList<QByteArray> parts = raw.split('\0');
    for (int i = 0; i < parts.size(); ++i) {
        const QByteArray tok = parts.at(i).trimmed();
        if (tok.isEmpty() || tok.size() > 5 || !QByteArray("AMDRCTUX").contains(tok.at(0)))
            continue;
        FileChange c;
        c.x = tok.at(0);
        if (c.x == 'R' || c.x == 'C') {
            if (i + 2 >= parts.size())
                break;
            c.origPath = QString::fromUtf8(parts.at(++i));
        }
        if (i + 1 >= parts.size())
            break;
        c.path = QString::fromUtf8(parts.at(++i));
        list.push_back(c);
    }
    return list;
}

// Starts with the record separator, so that --name-status output belongs to the commit before it.
const char kLogFormat[] = "--format=%x1e%H%x1f%h%x1f%an%x1f%ae%x1f%aI%x1f%s%x1f%D%x1f%P%x1f";

QVector<FileCommit> fileLog(const QByteArray &raw)
{
    QVector<FileCommit> list;
    for (const QByteArray &rec : raw.split('\x1e')) {
        const QVector<CommitInfo> one = log(rec);
        if (one.isEmpty())
            continue;
        const QVector<FileChange> files = nameStatus(rec.mid(rec.lastIndexOf('\x1f') + 1));
        if (!files.isEmpty()) // merges list no files
            list.push_back({one.first(), files.first()});
    }
    return list;
}

Blame blame(const QByteArray &raw)
{
    Blame b;
    QHash<QByteArray, int> known;
    int current = -1;
    qint64 time = 0;
    for (qsizetype pos = 0; pos < raw.size();) {
        qsizetype end = raw.indexOf('\n', pos);
        if (end < 0)
            end = raw.size();
        const QByteArray line = raw.mid(pos, end - pos);
        pos = end + 1;
        if (line.startsWith('\t')) {
            QByteArray text = line.mid(1);
            if (text.endsWith('\r'))
                text.chop(1);
            b.lines << QString::fromUtf8(text);
            b.lineCommit << current;
            current = -1;
            continue;
        }
        const qsizetype sp = line.indexOf(' ');
        const QByteArray key = sp < 0 ? line : line.left(sp);
        const QByteArray value = sp < 0 ? QByteArray() : line.mid(sp + 1);
        if (current < 0) { // "<sha> <old line> <new line> [<lines in group>]"
            auto it = known.constFind(key);
            if (it == known.constEnd()) {
                it = known.insert(key, int(b.commits.size()));
                BlameCommit c;
                c.sha = QString::fromLatin1(key);
                b.commits << c;
            }
            current = it.value();
            continue;
        }
        BlameCommit &c = b.commits[current];
        if (key == "author")
            c.author = QString::fromUtf8(value);
        else if (key == "author-time")
            time = value.toLongLong();
        else if (key == "author-tz")
            c.date = QDateTime::fromSecsSinceEpoch(time);
        else if (key == "summary")
            c.summary = QString::fromUtf8(value);
        else if (key == "filename")
            c.path = QString::fromUtf8(value);
        else if (key == "previous") {
            c.previousSha = QString::fromLatin1(value.left(value.indexOf(' ')));
            c.previousPath = QString::fromUtf8(value.mid(value.indexOf(' ') + 1));
        }
    }
    return b;
}

QVector<CommitInfo> log(const QByteArray &raw)
{
    QVector<CommitInfo> list;
    const QList<QByteArray> records = raw.split('\x1e');
    for (QByteArray rec : records) {
        while (!rec.isEmpty() && (rec.front() == '\n' || rec.front() == '\r'))
            rec.remove(0, 1);
        const QList<QByteArray> f = rec.split('\x1f');
        if (f.size() < 6)
            continue;
        CommitInfo c;
        c.sha = QString::fromUtf8(f[0]);
        c.shortSha = QString::fromUtf8(f[1]);
        c.author = QString::fromUtf8(f[2]);
        c.email = QString::fromUtf8(f[3]);
        c.date = QString::fromUtf8(f[4]);
        c.subject = QString::fromUtf8(f[5]);
        if (f.size() > 6)
            c.refs = QString::fromUtf8(f[6]).trimmed().split(QStringLiteral(", "), Qt::SkipEmptyParts);
        if (f.size() > 7)
            c.parents = QString::fromUtf8(f[7]).split(QLatin1Char(' '), Qt::SkipEmptyParts);
        list.push_back(c);
    }
    return list;
}

QString dateTime(const QString &isoDate)
{
    const QDateTime dt = QDateTime::fromString(isoDate, Qt::ISODate);
    return dt.isValid() ? formatDate(dt.toLocalTime(), dateFormat()) : isoDate;
}

QString formatDate(const QDateTime &dt, const QString &format)
{
    return format == kSystemDateFormat ? QLocale().toString(dt, QLocale::ShortFormat) : QLocale().toString(dt, format);
}

bool isValidDateFormat(const QString &format)
{
    if (format == kSystemDateFormat)
        return true;
    // Two dates with nothing in common: a pattern without any date part gives the same text for both.
    const QString a = formatDate(QDateTime(QDate(2001, 2, 3), QTime(4, 5, 6)), format);
    const QString b = formatDate(QDateTime(QDate(2012, 11, 22), QTime(19, 38, 47)), format);
    return a != b && qMax(a.size(), b.size()) <= 60 && !format.contains(QLatin1Char('\n'));
}

namespace {
QString &currentDateFormat()
{
    static QString format = [] {
        const QString f = QSettings().value(QStringLiteral("dateFormat"), kDefaultDateFormat).toString();
        return isValidDateFormat(f) ? f : kDefaultDateFormat;
    }();
    return format;
}
} // namespace

QString dateFormat()
{
    return currentDateFormat();
}

void setDateFormat(const QString &format)
{
    currentDateFormat() = isValidDateFormat(format) ? format : kDefaultDateFormat;
    QSettings().setValue(QStringLiteral("dateFormat"), currentDateFormat());
}

QString relativeTime(const QString &isoDate)
{
    const QDateTime dt = QDateTime::fromString(isoDate, Qt::ISODate);
    if (!dt.isValid())
        return isoDate;
    const qint64 s = dt.secsTo(QDateTime::currentDateTime());
    auto tr = [](const char *t) { return QCoreApplication::translate("GitParse", t); };
    if (s < 60)
        return tr("just now");
    if (s < 3600)
        return tr("%1 min ago").arg(s / 60);
    if (s < 86400)
        return tr("%1 h ago").arg(s / 3600);
    if (s < 86400 * 30)
        return tr("%1 days ago").arg(s / 86400);
    return dateTime(isoDate);
}

// Builds a patch (against HEAD) that contains only the picked lines of a one-file `git diff HEAD` output.
// Left-out removals become context, left-out additions are dropped; hunk headers are recomputed.
QByteArray discardPatch(const QString &diff, const QSet<int> &chosen)
{
    // Old side: the working tree with the chosen changes undone; new side: the working tree.
    // Unchosen removals are not in either (dropped), unchosen additions are in both (context).
    static const QRegularExpression hunkRe(QStringLiteral("^@@ -(\\d+)(?:,(\\d+))? \\+(\\d+)(?:,(\\d+))? @@(.*)$"));
    const QStringList lines = diff.split(QLatin1Char('\n'));
    QString out;
    int i = 0;
    for (; i < lines.size() && !lines[i].startsWith(QLatin1String("@@")); ++i)
        if (!lines[i].isEmpty())
            out += lines[i] + QLatin1Char('\n');
    bool any = false;
    while (i < lines.size()) {
        const auto m = hunkRe.match(lines[i]);
        if (!m.hasMatch()) {
            ++i;
            continue;
        }
        const int newStart = m.captured(3).toInt();
        ++i;
        QString body;
        int oldCount = 0, newCount = 0;
        bool changed = false, lastKept = false;
        for (; i < lines.size() && !lines[i].startsWith(QLatin1String("@@")) && !lines[i].startsWith(QLatin1String("diff ")); ++i) {
            const QString &l = lines[i];
            if (l.isEmpty())
                continue;
            const QChar ch = l.at(0);
            if (ch == QLatin1Char(' ')) {
                body += l + QLatin1Char('\n');
                ++oldCount;
                ++newCount;
                lastKept = true;
            } else if (ch == QLatin1Char('-')) {
                lastKept = chosen.contains(i);
                if (lastKept) {
                    body += l + QLatin1Char('\n');
                    ++oldCount;
                    changed = true;
                }
            } else if (ch == QLatin1Char('+')) {
                if (chosen.contains(i)) {
                    body += l + QLatin1Char('\n');
                    changed = true;
                } else {
                    body += QLatin1Char(' ') + l.mid(1) + QLatin1Char('\n');
                    ++oldCount;
                }
                ++newCount;
                lastKept = true;
            } else if (ch == QLatin1Char('\\')) {
                if (lastKept)
                    body += l + QLatin1Char('\n');
            }
        }
        if (!changed)
            continue;
        any = true;
        out += QStringLiteral("@@ -%1,%2 +%1,%3 @@\n").arg(newStart).arg(oldCount).arg(newCount);
        out += body;
    }
    return any ? out.toUtf8() : QByteArray();
}

QByteArray partialPatch(const QString &diff, const QSet<int> &excluded, QString *error)
{
    static const QRegularExpression hunkRe(QStringLiteral("^@@ -(\\d+)(?:,(\\d+))? \\+(\\d+)(?:,(\\d+))? @@(.*)$"));
    const QStringList lines = diff.split(QLatin1Char('\n'));
    QString out;
    int i = 0;
    for (; i < lines.size() && !lines[i].startsWith(QLatin1String("@@")); ++i)
        if (!lines[i].isEmpty())
            out += lines[i] + QLatin1Char('\n');
    int delta = 0;
    bool any = false;
    while (i < lines.size()) {
        const auto m = hunkRe.match(lines[i]);
        if (!m.hasMatch()) {
            ++i;
            continue;
        }
        const int oldStart = m.captured(1).toInt();
        ++i;
        QString body;
        int oldCount = 0, newCount = 0;
        bool changed = false, lastKept = true;
        bool lastWasKeptOld = false, oldLacksNewline = false;
        for (; i < lines.size() && !lines[i].startsWith(QLatin1String("@@")) && !lines[i].startsWith(QLatin1String("diff ")); ++i) {
            const QString &l = lines[i];
            if (l.isEmpty())
                continue; // only the trailing newline of the output
            const QChar ch = l.at(0);
            if (ch == QLatin1Char(' ')) {
                body += l + QLatin1Char('\n');
                ++oldCount;
                ++newCount;
                lastKept = true;
                lastWasKeptOld = false;
            } else if (ch == QLatin1Char('-')) {
                lastWasKeptOld = excluded.contains(i);
                if (lastWasKeptOld) {
                    body += QLatin1Char(' ') + l.mid(1) + QLatin1Char('\n');
                    ++newCount;
                } else {
                    body += l + QLatin1Char('\n');
                    changed = true;
                }
                ++oldCount;
                lastKept = true;
            } else if (ch == QLatin1Char('+')) {
                lastKept = !excluded.contains(i);
                lastWasKeptOld = false;
                if (lastKept) {
                    if (oldLacksNewline) {
                        // The kept last line has no newline, so nothing can follow it.
                        if (error)
                            *error = QCoreApplication::translate(
                                "GitParse", "These lines touch the end of a file that has no final newline. "
                                            "Pick the whole hunk there (or none of it).");
                        return QByteArray();
                    }
                    body += l + QLatin1Char('\n');
                    ++newCount;
                    changed = true;
                }
            } else if (ch == QLatin1Char('\\')) {
                if (lastWasKeptOld)
                    oldLacksNewline = true;
                if (lastKept)
                    body += l + QLatin1Char('\n');
            }
        }
        if (!changed)
            continue; // nothing picked in this hunk
        any = true;
        out += QStringLiteral("@@ -%1,%2 +%3,%4 @@\n").arg(oldStart).arg(oldCount).arg(qMax(0, oldStart + delta)).arg(newCount);
        out += body;
        delta += newCount - oldCount;
    }
    return any ? out.toUtf8() : QByteArray();
}


} // namespace GitParse
