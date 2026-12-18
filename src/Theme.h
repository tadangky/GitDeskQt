#pragma once

#include <QColor>

struct ThemeColors
{
    bool dark = true;
    QColor window, panel, header, border, text, muted, accent, accentHover, accentText,
        selection, hover, input, scroll, success, danger, warning, info;
};

namespace Theme {
enum class Mode { System, Light, Dark };

void apply(Mode mode);
Mode mode();
const ThemeColors &colors();
} // namespace Theme
