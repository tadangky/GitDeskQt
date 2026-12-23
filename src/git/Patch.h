#pragma once

#include <QByteArray>
#include <QString>
#include <QStringList>

// What a patch file holds, for showing it before it is applied; git itself applies the original bytes.
struct PatchInfo
{
    int files = 0;
    QString diff;         // only the changes, without mail headers and signatures
    QStringList subjects; // of the commits in it; empty for a plain diff
    bool crlfMail = false; // the mail itself (not just the files in it) has CRLF line ends

    static PatchInfo parse(const QByteArray &raw);
    // "=?UTF-8?q?…?=" in mail headers
    static QString decodeHeader(const QString &value);
    // A file name for a patch, made from a commit subject.
    static QString fileName(const QString &subject);
};
