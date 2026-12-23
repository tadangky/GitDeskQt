#pragma once

#include <QString>
#include <QStringView>
#include <QVector>

// A small line-by-line syntax highlighter for the diff views. It knows comments, strings, numbers and
// keywords of common languages; it does not parse them. A diff shows fragments of files, so every line is
// scanned on its own, given only the state the line before it ended in (e.g. inside a block comment).
namespace Syntax {

enum class Kind : quint8 { Keyword, String, Comment, Number, Meta }; // Meta: directives, tags, keys, annotations
constexpr int kKinds = 5;

struct Span
{
    int start;
    int length;
    Kind kind;
};

// The language of a file, by its name; -1 when it is not known.
int languageFor(const QString &path);

// Scans one line and returns the state for the next one (0 = nothing open). `spans` may be null.
int scan(int language, QStringView line, int state, QVector<Span> *spans);

// The state a fragment starts in, guessed from its lines: inside a block comment that is closed further
// down, or whose lines start with "*".
int initialState(int language, const QVector<QStringView> &lines);

} // namespace Syntax
