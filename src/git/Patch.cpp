#include "git/Patch.h"

#include <QRegularExpression>

QString PatchInfo::decodeHeader(const QString &value)
{
    static const QRegularExpression word(QStringLiteral("=\\?([^?]+)\\?([qQbB])\\?([^?]*)\\?="));
    QString out;
    qsizetype pos = 0;
    bool afterWord = false;
    for (auto it = word.globalMatch(value); it.hasNext();) {
        const QRegularExpressionMatch m = it.next();
        const QString between = value.mid(pos, m.capturedStart() - pos);
        if (!afterWord || !between.trimmed().isEmpty()) // space between two encoded words is not text
            out += between;
        QByteArray data = m.captured(3).toLatin1();
        if (m.captured(2).compare(QLatin1String("b"), Qt::CaseInsensitive) == 0)
            data = QByteArray::fromBase64(data);
        else
            data = QByteArray::fromPercentEncoding(data.replace('_', ' '), '=');
        out += m.captured(1).compare(QLatin1String("utf-8"), Qt::CaseInsensitive) == 0 ? QString::fromUtf8(data) : QString::fromLatin1(data);
        pos = m.capturedEnd();
        afterWord = true;
    }
    return out + value.mid(pos);
}

QString PatchInfo::fileName(const QString &subject)
{
    static const QRegularExpression unsafe(QStringLiteral("[^\\p{L}\\p{N}._]+"));
    QString name = subject;
    name.replace(unsafe, QStringLiteral("-"));
    name = name.left(60);
    while (name.startsWith(QLatin1Char('-')) || name.startsWith(QLatin1Char('.')))
        name.remove(0, 1);
    while (name.endsWith(QLatin1Char('-')) || name.endsWith(QLatin1Char('.')))
        name.chop(1);
    return (name.isEmpty() ? QStringLiteral("changes") : name) + QStringLiteral(".patch");
}

PatchInfo PatchInfo::parse(const QByteArray &raw)
{
    static const QRegularExpression hunk(QStringLiteral("^@@ -\\d+(?:,(\\d+))? \\+\\d+(?:,(\\d+))? @@"));
    static const QRegularExpression tag(QStringLiteral("^\\[PATCH[^\\]]*\\]\\s*"));
    PatchInfo info;
    const QStringList lines = QString::fromUtf8(raw).split(QLatin1Char('\n'));
    qsizetype start = 0;
    while (start < lines.size() && lines[start].trimmed().isEmpty())
        ++start;
    const bool mail = start < lines.size()
                      && (lines[start].startsWith(QLatin1String("From ")) || lines[start].startsWith(QLatin1String("From: ")));
    info.crlfMail = mail && lines[start].endsWith(QLatin1Char('\r'));

    auto put = [&info](const QString &line) { info.diff += line + QLatin1Char('\n'); };
    int oldLeft = 0, newLeft = 0;   // lines the current hunk still has: only these are changes
    bool fileHeader = false;        // between "diff --git" and the first hunk
    bool mailHeader = mail;
    for (qsizetype i = start; i < lines.size(); ++i) {
        const QString &full = lines[i];
        if (oldLeft > 0 || newLeft > 0) {
            const QChar c = full.isEmpty() ? QLatin1Char(' ') : full.front();
            if (c != QLatin1Char('\\')) {
                oldLeft -= c != QLatin1Char('+');
                newLeft -= c != QLatin1Char('-');
            }
            put(full);
            continue;
        }
        const QString line = full.endsWith(QLatin1Char('\r')) ? full.chopped(1) : full;
        if (mailHeader) {
            if (line.isEmpty()) {
                mailHeader = false;
            } else if (line.startsWith(QLatin1String("Subject:"), Qt::CaseInsensitive)) {
                QString subject = line.mid(8);
                while (i + 1 < lines.size() && (lines[i + 1].startsWith(QLatin1Char(' ')) || lines[i + 1].startsWith(QLatin1Char('\t')))) {
                    subject += lines[++i]; // folded header
                    if (subject.endsWith(QLatin1Char('\r')))
                        subject.chop(1);
                }
                info.subjects << decodeHeader(subject).trimmed().remove(tag);
            }
            continue;
        }
        if (const auto m = hunk.match(line); m.hasMatch() && info.files > 0) {
            oldLeft = m.captured(1).isEmpty() ? 1 : m.captured(1).toInt();
            newLeft = m.captured(2).isEmpty() ? 1 : m.captured(2).toInt();
            fileHeader = false;
            put(line);
        } else if (line.startsWith(QLatin1String("diff --git "))) {
            ++info.files;
            fileHeader = true;
            put(line);
        } else if (line == QLatin1String("GIT binary patch")) {
            fileHeader = false;
            put(QStringLiteral("Binary files differ"));
        } else if (line.startsWith(QLatin1String("--- ")) && i + 1 < lines.size() && lines[i + 1].startsWith(QLatin1String("+++ "))) {
            // Without the time stamps that plain `diff` writes after a tab.
            const QString before = line.section(QLatin1Char('\t'), 0, 0);
            const QString after = lines[++i].section(QLatin1Char('\t'), 0, 0).remove(QLatin1Char('\r'));
            if (!fileHeader) { // not written by git
                ++info.files;
                put(QStringLiteral("diff --git ") + before.mid(4) + QLatin1Char(' ') + after.mid(4));
            }
            fileHeader = false;
            put(before);
            put(after);
        } else if (fileHeader && (line.isEmpty() || line == QLatin1String("-- "))) {
            fileHeader = false; // the end of a file without content changes
        } else if (fileHeader || line.startsWith(QLatin1Char('\\'))) {
            put(line);
        } else if (mail && line.startsWith(QLatin1String("From ")) && line.section(QLatin1Char(' '), 1, 1).size() >= 40) {
            mailHeader = true; // the next commit
        }
    }
    if (info.subjects.isEmpty())
        info.crlfMail = false;
    return info;
}
