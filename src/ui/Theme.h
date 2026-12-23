#pragma once

#include <QColor>

class QWidget;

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
    // Menu bar and top bar. On Windows 10 the native title bar cannot be coloured, so this matches it
    // (white / near-black) and the window's top reads as one block; elsewhere it is the header colour.
    QColor chrome;
};

namespace Theme {
enum class Mode { System, Light, Dark };

// Popups with rounded corners: hides the corners and the shadow of the square window. Call before it is shown.
void makeRoundedPopup(QWidget *w);
void apply(Mode mode);
Mode mode();
const ThemeColors &colors();
} // namespace Theme
