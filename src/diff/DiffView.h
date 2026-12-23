#pragma once

#include "diff/ImageDiffView.h"
#include "diff/Syntax.h"

#include <QAbstractScrollArea>
#include <QBitArray>
#include <QColor>
#include <QFont>
#include <QHash>
#include <QPlainTextEdit>
#include <QSet>
#include <QVector>
#include <QWidget>
#include <functional>

class QLabel;
class QLineEdit;
class QStackedWidget;
class QToolButton;

// Background colours shared by both diff renderers, chosen from the current palette.
// How a diff line is shown: as-is, hidden (git's file header noise), or as a file title.
enum class DiffLineRole : quint8 { Normal, Hidden, FileTitle };

QFont diffFont(); // the fixed-width font of every code view

struct DiffColors
{
    QColor added, removed, hunk, meta;          // row backgrounds
    QColor addedStrong, removedStrong;          // changed-word highlight
    QColor gutterAdded, gutterRemoved, gutter;  // line-number column
    QColor filler, number, border, text, selection;
    QColor match, currentMatch;                 // search results
    QColor syntax[Syntax::kKinds];              // by Syntax::Kind
    void update(const QPalette &pal);
};

// Language of a diff line and the highlighter's state before it, on the old and the new side.
struct LineSyntax
{
    qint16 language = -1;
    qint8 oldState = 0;
    qint8 newState = 0;
};

// Text search in a diff. Each view lists its own matches, in reading order.
struct DiffSearch
{
    struct Match
    {
        int row;   // unified: block, split: row
        int side;  // split: 0 left, 1 right
        int start; // character in the shown text
    };
    static constexpr int kMaxMatches = 10000;

    QString text;
    Qt::CaseSensitivity cs = Qt::CaseInsensitive;
    QVector<Match> matches; // at most kMaxMatches
    int current = -1;

    // Start of every occurrence in `line`, from character `from`.
    QVector<int> in(QStringView line, int from = 0) const;
    void collect(QStringView line, int from, int row, int side);
    // Makes the next (or previous) match current; the first step starts at `topRow`. Wraps around.
    bool step(bool forward, int topRow);
    bool isCurrent(int row, int side, int start) const;
};

// Unified view: the diff text as-is, with an old/new line-number gutter.
// Line backgrounds are painted directly (no QTextFormat per line), so large diffs stay fast.
class UnifiedDiffView : public QPlainTextEdit
{
    Q_OBJECT
public:
    explicit UnifiedDiffView(QWidget *parent = nullptr);

    void setDiff(const QStringList &lines, const QVector<DiffLineRole> &roles, const QVector<LineSyntax> &syntax, bool keepScroll);
    void clearDiff();
    void setWrap(bool on);

    const DiffSearch &search() const { return m_search; }
    void setSearch(const QString &text, Qt::CaseSensitivity cs);
    void stepSearch(bool forward);

    int gutterWidth() const;
    void paintGutter(QPaintEvent *e);
    void gutterPressed(int y);
    void updateGutterCursor();

    // Line picking for partial commits: lines of the diff text (by index) that are left out.
    const QSet<int> *excluded = nullptr;
    bool selectable = false;
    std::function<void(int)> onLineClicked;
    // Discarding lines from the context menu: the diff lines under the selection (or the click).
    bool discardable = false;
    std::function<void(const QList<int> &lines, bool wholeHunk)> onDiscard;

protected:
    void paintEvent(QPaintEvent *e) override;
    void changeEvent(QEvent *e) override;
    void resizeEvent(QResizeEvent *e) override;
    void contextMenuEvent(QContextMenuEvent *e) override;

private:
    void classifyLines(const QVector<DiffLineRole> &roles);
    void layoutChildren();
    int textStart(int block) const; // 1 after the +, - or space of a line of code
    void colourVisibleLines();
    void paintMatches(QPainter &p, const QTextBlock &b, const QPointF &topLeft) const;

    QWidget *m_gutter = nullptr;
    QVector<int> m_oldNo; // per block, 0 = none
    QVector<int> m_newNo;
    QVector<LineSyntax> m_syntax;
    QBitArray m_coloured; // blocks whose text colours are set (done when they are first shown)
    DiffSearch m_search;
    int m_digits = 0;
    DiffColors m_c;
};

// Side-by-side view: old file on the left, new file on the right, removed/added runs paired row by row.
// Custom painted, so it handles huge diffs: every row is one text line high, or a whole number of them when
// long lines are wrapped (the vertical scroll bar counts text lines). Selection is row based per side.
class SplitDiffView : public QAbstractScrollArea
{
    Q_OBJECT
public:
    explicit SplitDiffView(QWidget *parent = nullptr);

    void setDiff(const QStringList &lines, const QVector<DiffLineRole> &roles, const QVector<LineSyntax> &syntax, bool keepScroll);
    void clearDiff();
    void copySelection() const;
    void setWrap(bool on);

    const DiffSearch &search() const { return m_search; }
    void setSearch(const QString &text, Qt::CaseSensitivity cs);
    void stepSearch(bool forward);

    const QSet<int> *excluded = nullptr;
    bool selectable = false;
    std::function<void(int)> onLineClicked;
    bool discardable = false;
    std::function<void(const QList<int> &lines, bool wholeHunk)> onDiscard;

protected:
    void paintEvent(QPaintEvent *e) override;
    void resizeEvent(QResizeEvent *e) override;
    void changeEvent(QEvent *e) override;
    void mousePressEvent(QMouseEvent *e) override;
    void mouseMoveEvent(QMouseEvent *e) override;
    void mouseDoubleClickEvent(QMouseEvent *e) override;
    void keyPressEvent(QKeyEvent *e) override;
    void contextMenuEvent(QContextMenuEvent *e) override;
    void scrollContentsBy(int dx, int dy) override;

private:
    friend class OperationsTest;
    enum Type : quint8 { Context, Added, Removed, Hunk, Meta, Plain, Filler, File };
    struct Side
    {
        QString text;
        int no = 0;          // line number, 0 = none
        int hlStart = -1;    // changed-word highlight (character range)
        int hlLen = 0;
        int src = -1;        // index of the line in the diff text
        qint16 language = -1; // syntax colours: language and state before the line
        qint8 state = 0;
        Type type = Filler;
    };
    struct Row
    {
        Side l, r;
        bool span = false;   // header/hunk/meta row drawn across both halves (text in l)
    };

    void build(const QStringList &lines, const QVector<DiffLineRole> &roles, const QVector<LineSyntax> &syntax);
    void updateScrollBars();
    int rowHeight() const;
    int numberWidth() const;
    int rowAt(int y) const;
    int rowTop(int row) const;    // first text line of a row, counted from the top of the diff
    int rowOfLine(int line) const;
    void layoutRows();
    int textWidth(bool span) const;
    QVector<int> wrapStarts(const QString &text, int width) const;
    int sideAt(int x) const;
    void paintSide(QPainter &p, const Side &s, int x, int w, int y, int rowH, bool selected, int row, int side) const;
    void paintText(QPainter &p, const QString &text, int from, int to, int x, int lineTop, const QVector<Syntax::Span> &spans,
                   int row, int side) const;

    QVector<Row> m_rows;
    DiffSearch m_search;
    int m_digits = 0;
    int m_maxChars = 0;
    bool m_wrap = false;
    QVector<int> m_rowTops;  // wrapped only: rowTop() of every row, then the total
    int m_layoutWidth = -1;  // viewport width m_rowTops was computed for
    mutable QHash<char32_t, qreal> m_charWidths;
    int m_selSide = -1;      // 0 left, 1 right
    int m_selAnchor = -1;
    int m_selEnd = -1;
    DiffColors m_c;
};

// The diff pane: a small header (+/- counts, Unified/Split switch) above the active view,
// or a centred message when there is nothing to show.
class DiffView : public QWidget
{
    Q_OBJECT
public:
    explicit DiffView(QWidget *parent = nullptr);

    void setDiff(QString text, bool keepScroll = false);
    void setMessage(const QString &message);
    // Image files: before/after previews instead of text. A missing version is left default.
    void setImages(const ImageVersion &before, const ImageVersion &after);

    bool isSplit() const { return m_split; }
    void setSplit(bool split);

    // Partial commits: when enabled, clicking a changed line's number (or a hunk header) toggles
    // whether it is committed. Indexes are lines of the text given to setDiff().
    void setLineSelectable(bool on);
    void setExcludedLines(const QSet<int> &lines);
    QSet<int> excludedLines() const { return m_excludedLines; }

    // "Discard …" in the context menu of changed lines (working-copy diffs only).
    void setDiscardable(bool on);

    // Diff options shared by every diff (stored in the settings): hide whitespace-only changes,
    // lines of context around each change (0 = the whole file).
    static bool ignoreWhitespace();
    static int contextLines();
    static QStringList gitDiffOptions();

    // Long lines continue on the next row instead of scrolling sideways. Applies to every open diff.
    static bool wrapLines();
    static void setWrapLines(bool on);

    // Colours for keywords, strings and comments, by the file's name. Applies to every open diff.
    static bool syntaxColours();
    static void setSyntaxColours(bool on);

    // Search in the diff: opens the bar, or goes to the next match when it is open.
    void find();
    void findStep(bool forward);
    void closeFind();

signals:
    void splitChanged(bool split);
    void excludedLinesChanged(const QSet<int> &lines);
    void optionsChanged();
    void wrapChanged(bool on);
    void discardLinesRequested(const QSet<int> &lines);

protected:
    void changeEvent(QEvent *e) override;
    bool event(QEvent *e) override;
    void keyPressEvent(QKeyEvent *e) override;

private:
    friend class OperationsTest;
    QWidget *createFindBar();
    void openFind();
    void updateSearch();
    void updateFindCount();
    void showCurrent(bool keepScroll);
    void updateStats();
    void toggleLine(int line);
    void requestDiscard(const QList<int> &lines, bool wholeHunk);
    bool isChangeLine(int i) const;
    void repaintViews();

    QWidget *m_header = nullptr;
    QLabel *m_stats = nullptr;
    QToolButton *m_findBtn = nullptr;
    QWidget *m_findBar = nullptr;
    QLineEdit *m_findEdit = nullptr;
    QToolButton *m_findCase = nullptr;
    QLabel *m_findCount = nullptr;
    QToolButton *m_optionsBtn = nullptr;
    QToolButton *m_unifiedBtn = nullptr;
    QToolButton *m_splitBtn = nullptr;
    QStackedWidget *m_stack = nullptr;
    UnifiedDiffView *m_unified = nullptr;
    SplitDiffView *m_splitView = nullptr;
    QLabel *m_message = nullptr;
    ImageDiffView *m_image = nullptr;
    QString m_text;
    bool m_hasDiff = false;
    bool m_split = false;
    int m_added = 0;
    int m_removed = 0;
    QStringList m_lines;
    QSet<int> m_excludedLines;
    bool m_selectable = false;
};
