#pragma once

#include <QColor>
#include <QIcon>

// Small vector icons painted at runtime (no image assets needed).
namespace Icons {
enum Kind { Repo, Branch, Fetch, Push, Pull, Publish, Plus, Folder, Clone, Refresh, Check, Remote, Trash };

QIcon get(Kind kind, const QColor &color);
QIcon status(QChar glyph, const QColor &color);
} // namespace Icons
