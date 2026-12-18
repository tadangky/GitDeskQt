#include "GitTypes.h"

#include <QCoreApplication>
#include <QDateTime>
#include <QList>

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
        list.push_back(c);
    }
    return list;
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
    return dt.toLocalTime().toString(QStringLiteral("yyyy-MM-dd"));
}

} // namespace GitParse
