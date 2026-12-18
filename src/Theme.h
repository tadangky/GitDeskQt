#pragma once

#include <QColor>

struct ThemeColors
{
    bool dark = true;
    // Material 3 roles: window = surface, panel = surface-container-low, header = surface-container,
    // raised = surface-container-high (menus, popups), border = outline-variant, outline = outline,
    // accent = primary, accentText = on-primary, selection = secondary-container,
    // check = filled control colour that carries a white check mark.
    QColor window, panel, header, border, text, muted, accent, accentHover, accentText,
        selection, hover, input, scroll, success, danger, warning, info;
    QColor raised, outline, check, accentContainer, onAccentContainer;
};

namespace Theme {
enum class Mode { System, Light, Dark };

void apply(Mode mode);
Mode mode();
const ThemeColors &colors();
} // namespace Theme
