#include "Theme.h"

#include <QApplication>
#include <QPalette>
#include <QStyleHints>

namespace {

Theme::Mode g_mode = Theme::Mode::System;
ThemeColors g_colors;

ThemeColors darkColors()
{
    ThemeColors c;
    c.dark = true;
    c.window = QColor(0x1b, 0x1f, 0x26);
    c.panel = QColor(0x1f, 0x24, 0x2c);
    c.header = QColor(0x16, 0x19, 0x1f);
    c.border = QColor(0x2e, 0x34, 0x3e);
    c.text = QColor(0xe4, 0xe8, 0xee);
    c.muted = QColor(0x8a, 0x94, 0xa3);
    c.accent = QColor(0x3b, 0x82, 0xf6);
    c.accentHover = QColor(0x60, 0x9b, 0xff);
    c.accentText = QColor(0xff, 0xff, 0xff);
    c.selection = QColor(0x26, 0x3d, 0x63);
    c.hover = QColor(0x27, 0x2d, 0x37);
    c.input = QColor(0x13, 0x16, 0x1b);
    c.scroll = QColor(0x3a, 0x42, 0x4e);
    c.success = QColor(0x3f, 0xb9, 0x50);
    c.danger = QColor(0xf0, 0x5d, 0x5d);
    c.warning = QColor(0xe3, 0xa7, 0x2f);
    c.info = QColor(0x58, 0xa6, 0xff);
    return c;
}

ThemeColors lightColors()
{
    ThemeColors c;
    c.dark = false;
    c.window = QColor(0xff, 0xff, 0xff);
    c.panel = QColor(0xff, 0xff, 0xff);
    c.header = QColor(0xf5, 0xf7, 0xfa);
    c.border = QColor(0xd8, 0xde, 0xe4);
    c.text = QColor(0x1f, 0x23, 0x28);
    c.muted = QColor(0x65, 0x6d, 0x76);
    c.accent = QColor(0x25, 0x63, 0xeb);
    c.accentHover = QColor(0x1d, 0x4e, 0xd8);
    c.accentText = QColor(0xff, 0xff, 0xff);
    c.selection = QColor(0xdb, 0xe8, 0xff);
    c.hover = QColor(0xf0, 0xf3, 0xf7);
    c.input = QColor(0xff, 0xff, 0xff);
    c.scroll = QColor(0xc4, 0xcb, 0xd3);
    c.success = QColor(0x1a, 0x7f, 0x37);
    c.danger = QColor(0xcf, 0x22, 0x2e);
    c.warning = QColor(0xb0, 0x7a, 0x00);
    c.info = QColor(0x09, 0x69, 0xda);
    return c;
}

QString styleSheet(const ThemeColors &c)
{
    QString s = QStringLiteral(R"(
QWidget { color: @text@; }
QMainWindow, QDialog { background: @window@; }
QMenuBar { background: @header@; border-bottom: 1px solid @border@; padding: 2px; }
QMenuBar::item { padding: 4px 10px; border-radius: 4px; background: transparent; }
QMenuBar::item:selected { background: @hover@; }
QMenu { background: @panel@; border: 1px solid @border@; padding: 5px; border-radius: 6px; }
QMenu::item { padding: 6px 28px 6px 14px; border-radius: 4px; }
QMenu::item:selected { background: @accent@; color: @accentText@; }
QMenu::item:disabled { color: @muted@; }
QMenu::separator { height: 1px; background: @border@; margin: 5px 8px; }

#topBar { background: @header@; border-bottom: 1px solid @border@; }
#welcome { background: @window@; }
#welcomeTitle { font-size: 22pt; font-weight: 600; }
#welcomeSubtitle { color: @muted@; font-size: 11pt; }
QPushButton#welcomeButton { text-align: left; padding: 14px 18px; font-size: 11pt; border-radius: 8px;
    background: @panel@; border: 1px solid @border@; }
QPushButton#welcomeButton:hover { border-color: @accent@; background: @hover@; }

QTabWidget::pane { border: none; }
QTabBar { background: @header@; }
QTabBar::tab { background: transparent; color: @muted@; padding: 9px 18px; border: none;
    border-bottom: 2px solid transparent; font-weight: 600; }
QTabBar::tab:selected { color: @text@; border-bottom: 2px solid @accent@; }
QTabBar::tab:hover:!selected { color: @text@; }

QListWidget { background: @panel@; border: none; outline: 0; }
QListWidget::item { padding: 5px 8px; border: none; }
QListWidget::item:selected { background: @selection@; color: @text@; }
QListWidget::item:hover:!selected { background: @hover@; }

#changesHeader { background: @header@; border-bottom: 1px solid @border@; }
#opBanner { background: @header@; border-bottom: 1px solid @border@; border-left: 3px solid @warning@; }
#commitHeader, #commitHeaderScroll { background: @panel@; }
QSplitter#commitSplitter::handle:vertical { height: 5px; background: @panel@; border-bottom: 1px solid @border@; }
QSplitter#commitSplitter::handle:vertical:hover { background: @accent@; }
#commitSubject { font-size: 12.5pt; font-weight: 600; }
#commitBody { color: @text@; }
#commitSha { font-family: "Cascadia Mono", Consolas, "DejaVu Sans Mono", monospace; color: @muted@; }
QToolButton#linkButton { background: transparent; border: none; color: @accent@; padding: 0 2px; }
QToolButton#linkButton:hover { text-decoration: underline; }
#commitPanel { background: @header@; border-top: 1px solid @border@; }
#sectionLabel { color: @muted@; font-weight: 600; }

QLineEdit, QPlainTextEdit { background: @input@; border: 1px solid @border@; border-radius: 6px;
    padding: 6px 8px; selection-background-color: @accent@; selection-color: @accentText@; }
QLineEdit:focus, QPlainTextEdit:focus { border: 1px solid @accent@; }
UnifiedDiffView { background: @window@; border: none; border-radius: 0; padding: 0; }
#diffHeader { background: @header@; border-bottom: 1px solid @border@; }
#diffPage { background: @window@; }
#diffMessage { color: @muted@; font-size: 11pt; }
QToolButton#segLeft, QToolButton#segRight { background: @panel@; color: @muted@; border: 1px solid @border@; padding: 3px 12px; }
QToolButton#segLeft { border-top-left-radius: 5px; border-bottom-left-radius: 5px; }
QToolButton#segRight { border-left: none; border-top-right-radius: 5px; border-bottom-right-radius: 5px; }
QToolButton#segLeft:hover:!checked, QToolButton#segRight:hover:!checked { background: @hover@; color: @text@; }
QToolButton#segLeft:checked, QToolButton#segRight:checked { background: @accent@; border-color: @accent@; color: @accentText@; }

QPushButton { background: @panel@; border: 1px solid @border@; border-radius: 6px; padding: 6px 14px; }
QPushButton:hover { background: @hover@; }
QPushButton:pressed { background: @border@; }
QPushButton:disabled { color: @muted@; }
QPushButton#primary { background: @accent@; color: @accentText@; border: 1px solid @accent@; font-weight: 600; padding: 8px 14px; }
QPushButton#primary:hover { background: @accentHover@; border-color: @accentHover@; }
QPushButton#primary:disabled { background: @hover@; border-color: @border@; color: @muted@; }

QToolButton#flatTool { background: transparent; border: none; border-radius: 6px; padding: 6px; }
QToolButton#flatTool:hover { background: @hover@; }
QToolButton#flatTool:checked { background: @selection@; }

QSplitter::handle { background: @border@; }
QSplitter::handle:horizontal { width: 1px; }
QSplitter::handle:vertical { height: 1px; }

QScrollBar:vertical { background: transparent; width: 11px; margin: 0; }
QScrollBar:horizontal { background: transparent; height: 11px; margin: 0; }
QScrollBar::handle:vertical { background: @scroll@; border-radius: 4px; min-height: 30px; margin: 2px; }
QScrollBar::handle:horizontal { background: @scroll@; border-radius: 4px; min-width: 30px; margin: 2px; }
QScrollBar::handle:hover { background: @muted@; }
QScrollBar::add-line, QScrollBar::sub-line { width: 0; height: 0; }
QScrollBar::add-page, QScrollBar::sub-page { background: none; }

QStatusBar { background: @header@; color: @muted@; border-top: 1px solid @border@; }
QStatusBar QLabel { color: @muted@; padding: 0 6px; }
QProgressBar { border: none; background: @border@; border-radius: 3px; }
QProgressBar::chunk { background: @accent@; border-radius: 3px; }

QCheckBox { spacing: 8px; }
QCheckBox::indicator, QListWidget::indicator { width: 15px; height: 15px; border: 1px solid @muted@;
    border-radius: 4px; background: @input@; }
QCheckBox::indicator:hover, QListWidget::indicator:hover { border-color: @accent@; }
QCheckBox::indicator:checked, QListWidget::indicator:checked { background: @accent@; border-color: @accent@;
    image: url(:/ui/check.png); }
QCheckBox::indicator:indeterminate, QListWidget::indicator:indeterminate { background: @accent@; border-color: @accent@; image: url(:/ui/partial.png); }
QCheckBox::indicator:disabled { border-color: @border@; background: @header@; }

QToolTip { background: @panel@; color: @text@; border: 1px solid @border@; padding: 5px; }

PopupList { background: @panel@; border: 1px solid @border@; border-radius: 8px; }
PopupList QListWidget { background: transparent; }
PopupList QListWidget::item { padding: 7px 10px; border-radius: 5px; }
#popupTitle { font-weight: 600; padding: 2px 2px 0 2px; }
)");
    const std::pair<const char *, QColor> tokens[] = {
        {"@window@", c.window}, {"@panel@", c.panel}, {"@header@", c.header}, {"@border@", c.border},
        {"@text@", c.text}, {"@muted@", c.muted}, {"@accent@", c.accent}, {"@accentHover@", c.accentHover},
        {"@accentText@", c.accentText}, {"@selection@", c.selection}, {"@hover@", c.hover},
        {"@input@", c.input}, {"@scroll@", c.scroll}, {"@warning@", c.warning},
    };
    for (const auto &t : tokens)
        s.replace(QLatin1String(t.first), t.second.name());
    return s;
}

QPalette palette(const ThemeColors &c)
{
    QPalette p;
    p.setColor(QPalette::Window, c.window);
    p.setColor(QPalette::WindowText, c.text);
    p.setColor(QPalette::Base, c.input);
    p.setColor(QPalette::AlternateBase, c.panel);
    p.setColor(QPalette::Text, c.text);
    p.setColor(QPalette::Button, c.panel);
    p.setColor(QPalette::ButtonText, c.text);
    p.setColor(QPalette::Highlight, c.accent);
    p.setColor(QPalette::HighlightedText, c.accentText);
    p.setColor(QPalette::ToolTipBase, c.panel);
    p.setColor(QPalette::ToolTipText, c.text);
    p.setColor(QPalette::PlaceholderText, c.muted);
    p.setColor(QPalette::Link, c.accent);
    p.setColor(QPalette::Mid, c.border);
    p.setColor(QPalette::Dark, c.border);
    p.setColor(QPalette::Light, c.hover);
    for (auto role : {QPalette::WindowText, QPalette::Text, QPalette::ButtonText})
        p.setColor(QPalette::Disabled, role, c.muted);
    return p;
}

} // namespace

namespace Theme {

void apply(Mode mode)
{
    static bool applying = false;
    if (applying)
        return;
    applying = true;

    g_mode = mode;
    [[maybe_unused]] QStyleHints *hints = QGuiApplication::styleHints();
#if QT_VERSION >= QT_VERSION_CHECK(6, 8, 0)
    // Tell the platform which scheme we use: dark/light window title bar on Windows,
    // portal hint on Linux. For "System" we hand control back to the OS.
    if (mode == Mode::System)
        hints->unsetColorScheme();
    else
        hints->setColorScheme(mode == Mode::Dark ? Qt::ColorScheme::Dark : Qt::ColorScheme::Light);
#endif

    bool dark = mode == Mode::Dark;
    if (mode == Mode::System) {
#if QT_VERSION >= QT_VERSION_CHECK(6, 5, 0)
        dark = hints->colorScheme() == Qt::ColorScheme::Dark;
#else
        dark = false; // Qt < 6.5 cannot query the system scheme
#endif
    }
    g_colors = dark ? darkColors() : lightColors();

#if QT_VERSION >= QT_VERSION_CHECK(6, 5, 0)
    static bool connected = false;
    if (!connected) {
        connected = true;
        QObject::connect(hints, &QStyleHints::colorSchemeChanged, qApp, [] {
            if (g_mode == Mode::System)
                apply(Mode::System);
        });
    }
#endif
    qApp->setPalette(palette(g_colors));
    qApp->setStyleSheet(styleSheet(g_colors));
    applying = false;
}

Mode mode()
{
    return g_mode;
}

const ThemeColors &colors()
{
    return g_colors;
}

} // namespace Theme
