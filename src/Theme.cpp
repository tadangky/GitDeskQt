#include "Theme.h"

#include <QApplication>
#include <QOperatingSystemVersion>
#include <QPalette>
#include <QStyleHints>

namespace {

Theme::Mode g_mode = Theme::Mode::System;
ThemeColors g_colors;

// Material 3 schemes generated from the app icon's indigo (seed #5B5CF0).
ThemeColors darkColors()
{
    ThemeColors c;
    c.dark = true;
    c.window = QColor(0x13, 0x13, 0x1a);           // surface
    c.panel = QColor(0x1b, 0x1b, 0x23);            // surface-container-low
    c.header = QColor(0x1f, 0x1f, 0x27);           // surface-container
    c.raised = QColor(0x2a, 0x29, 0x32);           // surface-container-high
    c.border = QColor(0x3a, 0x39, 0x45);           // outline-variant (slightly softened)
    c.outline = QColor(0x91, 0x8f, 0x9a);          // outline
    c.text = QColor(0xe4, 0xe1, 0xec);             // on-surface
    c.muted = QColor(0xa9, 0xa6, 0xb6);            // on-surface-variant
    c.accent = QColor(0xbf, 0xc1, 0xff);           // primary
    c.accentHover = QColor(0xd2, 0xd3, 0xff);
    c.accentText = QColor(0x22, 0x26, 0x7a);       // on-primary
    c.accentContainer = QColor(0x3b, 0x3f, 0x98);  // primary-container
    c.onAccentContainer = QColor(0xe0, 0xe0, 0xff);
    c.selection = QColor(0x34, 0x35, 0x52);        // secondary-container
    c.hover = QColor(0x26, 0x26, 0x30);            // on-surface 8 % over the panel
    c.input = QColor(0x1b, 0x1b, 0x23);
    c.scroll = QColor(0x46, 0x45, 0x50);
    c.check = QColor(0x6f, 0x73, 0xf2);
    c.success = QColor(0x7b, 0xd8, 0x8f);
    c.danger = QColor(0xff, 0xb4, 0xab);
    c.warning = QColor(0xf0, 0xc0, 0x5a);
    c.info = QColor(0xa8, 0xc8, 0xff);
    return c;
}

ThemeColors lightColors()
{
    ThemeColors c;
    c.dark = false;
    c.window = QColor(0xfb, 0xf8, 0xff);           // surface
    c.panel = QColor(0xf5, 0xf2, 0xfb);            // surface-container-low
    c.header = QColor(0xef, 0xec, 0xf6);           // surface-container
    c.raised = QColor(0xff, 0xff, 0xff);           // menus on white for crispness
    c.border = QColor(0xdc, 0xd9, 0xe6);           // outline-variant (slightly softened)
    c.outline = QColor(0x77, 0x76, 0x80);          // outline
    c.text = QColor(0x1b, 0x1b, 0x21);             // on-surface
    c.muted = QColor(0x5d, 0x5c, 0x6a);            // on-surface-variant
    c.accent = QColor(0x4b, 0x50, 0xc8);           // primary
    c.accentHover = QColor(0x3d, 0x42, 0xb4);
    c.accentText = QColor(0xff, 0xff, 0xff);       // on-primary
    c.accentContainer = QColor(0xe0, 0xe0, 0xff);  // primary-container
    c.onAccentContainer = QColor(0x07, 0x0b, 0x6c);
    c.selection = QColor(0xe2, 0xe0, 0xf9);        // secondary-container
    c.hover = QColor(0xeb, 0xe8, 0xf3);
    c.input = QColor(0xff, 0xff, 0xff);
    c.scroll = QColor(0xc9, 0xc6, 0xd3);
    c.check = QColor(0x4b, 0x50, 0xc8);
    c.success = QColor(0x1e, 0x7d, 0x3a);
    c.danger = QColor(0xba, 0x1a, 0x1a);
    c.warning = QColor(0x8a, 0x5d, 0x00);
    c.info = QColor(0x00, 0x5f, 0xaf);
    return c;
}

QString styleSheet(const ThemeColors &c)
{
    QString s = QStringLiteral(R"(
QWidget { color: @text@; }
QMainWindow, QDialog { background: @window@; }

/* ── menus: surface-container-high, 12 px corners, state-layer highlight ── */
QMenuBar { background: @chrome@; border: none; padding: 3px 6px; }
QMenuBar::item { padding: 5px 12px; border-radius: 11px; background: transparent; }
QMenuBar::item:selected { background: @hover@; }
QMenuBar::item:pressed { background: @selection@; }
QMenu { background: @raised@; border: 1px solid @border@; padding: 6px 0; border-radius: 12px; }
QMenu::item { padding: 8px 32px 8px 16px; margin: 0 6px; border-radius: 8px; }
QMenu::item:selected { background: @selection@; color: @text@; }
QMenu::item:disabled { color: @muted@; }
QMenu::separator { height: 1px; background: @border@; margin: 6px 0; }
QMenu::indicator { width: 16px; height: 16px; left: 8px; }

/* ── top app bar ── */
#topBar { background: @chrome@; border: none; border-bottom: 1px solid @border@; }
#welcome { background: @window@; }
#welcomeTitle { font-size: 24pt; font-weight: 500; }
#welcomeSubtitle { color: @muted@; font-size: 11pt; }
QPushButton#welcomeButton { text-align: left; padding: 16px 20px; font-size: 11pt; border-radius: 16px;
    background: @panel@; border: 1px solid @border@; }
QPushButton#welcomeButton:hover { background: @hover@; border-color: @outline@; }

/* ── primary tabs: label in primary, 3 px rounded indicator ── */
QTabWidget::pane { border: none; }
QTabBar { background: @panel@; }
QTabBar::tab { background: transparent; color: @muted@; padding: 10px 18px 8px 18px; border: none;
    border-bottom: 3px solid transparent; font-weight: 600; }
QTabBar::tab:selected { color: @accent@; border-bottom: 3px solid @accent@; }
QTabBar::tab:hover:!selected { color: @text@; background: @hover@; }
MaterialTabBar { background: @panel@; }

/* ── lists: rounded state layers inset from the edges ── */
QListWidget { background: @panel@; border: none; outline: 0; padding: 4px 0; }
QListWidget::item { padding: 5px 8px; border: none; border-radius: 10px; margin: 1px 6px; }
QListWidget::item:selected { background: @selection@; color: @text@; }
QListWidget::item:hover:!selected { background: @hover@; }

#changesHeader { background: @panel@; border: none; }
#opBanner { background: @accentContainer@; border: none; border-radius: 12px; margin: 6px 8px; }
#opBanner QLabel { color: @onAccentContainer@; }
#commitHeader, #commitHeaderScroll { background: @window@; }
QSplitter#commitSplitter::handle:vertical { height: 6px; background: @window@; border-bottom: 1px solid @border@; }
QSplitter#commitSplitter::handle:vertical:hover { background: @accent@; }
#commitSubject { font-size: 13pt; font-weight: 600; }
#commitBody { color: @text@; }
#commitSha { font-family: "Cascadia Mono", Consolas, "DejaVu Sans Mono", monospace; color: @muted@; }
QToolButton#linkButton { background: transparent; border: none; color: @accent@; padding: 2px 6px; border-radius: 10px; }
QToolButton#linkButton:hover { background: @hover@; }
#commitPanel { background: @panel@; border-top: 1px solid @border@; }
#sectionLabel { color: @muted@; font-weight: 600; }

/* ── outlined text fields ── */
QLineEdit, QPlainTextEdit, QComboBox, QSpinBox { background: @input@; border: 1px solid @outline@; border-radius: 8px;
    padding: 7px 10px; selection-background-color: @accent@; selection-color: @accentText@; }
QLineEdit:hover, QPlainTextEdit:hover, QComboBox:hover { border-color: @text@; }
QLineEdit:focus, QPlainTextEdit:focus, QComboBox:focus { border: 2px solid @accent@; padding: 6px 9px; }
QLineEdit:disabled, QPlainTextEdit:disabled, QComboBox:disabled { border-color: @border@; color: @muted@; }
QComboBox::drop-down { border: none; width: 24px; }
QComboBox QAbstractItemView { background: @raised@; border: 1px solid @border@; border-radius: 8px;
    selection-background-color: @selection@; selection-color: @text@; padding: 4px; }
UnifiedDiffView { background: @window@; border: none; border-radius: 0; padding: 0; }
#diffHeader { background: @window@; border-bottom: 1px solid @border@; }
#diffPage { background: @window@; }
#diffMessage { color: @muted@; font-size: 11pt; }

/* ── segmented button ── */
QToolButton#segLeft, QToolButton#segRight { background: transparent; color: @text@; border: 1px solid @outline@;
    padding: 4px 16px; font-weight: 500; }
QToolButton#segLeft { border-top-left-radius: 12px; border-bottom-left-radius: 12px; }
QToolButton#segRight { border-left: none; border-top-right-radius: 12px; border-bottom-right-radius: 12px; }
QToolButton#segLeft:hover:!checked, QToolButton#segRight:hover:!checked { background: @hover@; }
QToolButton#segLeft:checked, QToolButton#segRight:checked { background: @selection@; color: @text@; font-weight: 600; }

/* ── buttons: outlined pills; filled primary; tonal on hover ── */
QPushButton { background: transparent; color: @accent@; border: 1px solid @outline@; border-radius: 15px;
    padding: 7px 20px; font-weight: 600; }
QPushButton:hover { background: @hover@; }
QPushButton:pressed { background: @selection@; }
QPushButton:disabled { color: @muted@; border-color: @border@; }
QPushButton:default { background: @accent@; color: @accentText@; border: none; }
QPushButton:default:hover { background: @accentHover@; }
QPushButton#primary { background: @accent@; color: @accentText@; border: none; font-weight: 600;
    padding: 10px 20px; border-radius: 17px; }
QPushButton#primary:hover { background: @accentHover@; }
QPushButton#primary:disabled { background: @hover@; color: @muted@; }
QDialogButtonBox QPushButton { min-width: 72px; }

QToolButton#flatTool { background: transparent; border: none; border-radius: 14px; padding: 7px; }
QToolButton#flatTool:hover { background: @hover@; }
QToolButton#flatTool:checked { background: @selection@; }

QSplitter::handle { background: @border@; }
QSplitter::handle:horizontal { width: 1px; }
QSplitter::handle:vertical { height: 1px; }

/* ── thin rounded scroll bars ── */
QScrollBar:vertical { background: transparent; width: 10px; margin: 2px 1px; }
QScrollBar:horizontal { background: transparent; height: 10px; margin: 1px 2px; }
QScrollBar::handle:vertical { background: @scroll@; border-radius: 4px; min-height: 32px; margin: 1px; }
QScrollBar::handle:horizontal { background: @scroll@; border-radius: 4px; min-width: 32px; margin: 1px; }
QScrollBar::handle:hover { background: @outline@; }
QScrollBar::add-line, QScrollBar::sub-line { width: 0; height: 0; }
QScrollBar::add-page, QScrollBar::sub-page { background: none; }

QStatusBar { background: @header@; color: @muted@; border: none; }
QStatusBar QLabel { color: @muted@; padding: 0 8px; }
QProgressBar { border: none; background: @selection@; border-radius: 2px; max-height: 4px; }
QProgressBar::chunk { background: @accent@; border-radius: 2px; }

/* ── checkboxes: 18 px, 2 px outline, filled when on ── */
QCheckBox { spacing: 10px; }
QCheckBox::indicator, QListWidget::indicator { width: 14px; height: 14px; border: 2px solid @muted@;
    border-radius: 4px; background: transparent; }
QCheckBox::indicator:hover, QListWidget::indicator:hover { border-color: @text@; }
QCheckBox::indicator:checked, QListWidget::indicator:checked { background: @check@; border-color: @check@;
    image: url(:/ui/check.png); }
QCheckBox::indicator:indeterminate, QListWidget::indicator:indeterminate { background: @check@; border-color: @check@;
    image: url(:/ui/partial.png); }
QCheckBox::indicator:disabled { border-color: @border@; background: transparent; }
QRadioButton::indicator { width: 14px; height: 14px; border: 2px solid @muted@; border-radius: 9px; }
QRadioButton::indicator:checked { border-color: @accent@; background: qradialgradient(cx:0.5, cy:0.5, radius:0.5,
    fx:0.5, fy:0.5, stop:0 @accent@, stop:0.45 @accent@, stop:0.5 transparent); }

QToolTip { background: @text@; color: @window@; border: none; padding: 6px 8px; border-radius: 4px; }

QTableWidget, QTableView { background: @input@; border: 1px solid @border@; border-radius: 12px;
    gridline-color: @border@; selection-background-color: @selection@; selection-color: @text@; }
QHeaderView::section { background: @header@; color: @muted@; border: none; border-bottom: 1px solid @border@;
    padding: 6px 8px; font-weight: 600; }
QGroupBox { border: 1px solid @border@; border-radius: 12px; margin-top: 14px; padding: 12px 10px 10px 10px; }
QGroupBox::title { subcontrol-origin: margin; left: 12px; padding: 0 4px; color: @accent@; font-weight: 600; }

PopupList { background: @raised@; border: 1px solid @border@; border-radius: 16px; }
PopupList QListWidget { background: transparent; }
PopupList QListWidget::item { padding: 8px 12px; border-radius: 10px; }
#popupTitle { font-weight: 600; padding: 2px 2px 0 2px; }
)");
    const std::pair<const char *, QColor> tokens[] = {
        {"@window@", c.window}, {"@panel@", c.panel}, {"@header@", c.header}, {"@border@", c.border},
        {"@text@", c.text}, {"@muted@", c.muted}, {"@accent@", c.accent}, {"@accentHover@", c.accentHover},
        {"@accentText@", c.accentText}, {"@selection@", c.selection}, {"@hover@", c.hover},
        {"@input@", c.input}, {"@scroll@", c.scroll}, {"@warning@", c.warning}, {"@raised@", c.raised},
        {"@outline@", c.outline}, {"@check@", c.check}, {"@accentContainer@", c.accentContainer},
        {"@onAccentContainer@", c.onAccentContainer}, {"@chrome@", c.chrome},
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
    p.setColor(QPalette::ToolTipBase, c.text);
    p.setColor(QPalette::ToolTipText, c.window);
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
    g_colors.chrome = g_colors.header;
#ifdef Q_OS_WIN
    if (QOperatingSystemVersion::current() < QOperatingSystemVersion::Windows11)
        g_colors.chrome = dark ? QColor(0, 0, 0) : QColor(0xff, 0xff, 0xff); // Windows 10 title bar (measured)
#endif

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
