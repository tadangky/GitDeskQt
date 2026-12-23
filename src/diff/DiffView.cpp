#include "diff/DiffView.h"

#include "ui/Theme.h"

#include <QActionGroup>
#include <QApplication>
#include <QSettings>
#include <QClipboard>
#include <QContextMenuEvent>
#include <QEvent>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QLocale>
#include <QMouseEvent>
#include <QMenu>
#include <QPainter>
#include <QRegularExpression>
#include <QScrollArea>
#include <QScrollBar>
#include <QStackedWidget>
#include <QTextBlock>
#include <QTextLayout>
#include <QToolButton>
#include <QVBoxLayout>
#include <algorithm>

static constexpr qsizetype kMaxDiffChars = 4 * 1024 * 1024;

namespace {

enum LineType { LtContext = 0, LtAdded, LtRemoved, LtHunk, LtMeta, LtFile };

const QRegularExpression &hunkRe()
{
    static const QRegularExpression re(QStringLiteral("^@@ -(\\d+)(?:,\\d+)? \\+(\\d+)"));
    return re;
}

bool isFileHeader(const QString &t)
{
    return t.startsWith(QLatin1String("diff ")) || t.startsWith(QLatin1String("new file:"));
}

// Header lines between "diff --git" and the first hunk.
bool isMetaLine(const QString &t)
{
    static const char *const prefixes[] = {"+++ ", "--- ", "index ", "new file mode", "deleted file mode", "similarity ",
                                           "dissimilarity ", "rename ", "copy ", "old mode", "new mode", "Binary files"};
    for (const char *p : prefixes)
        if (t.startsWith(QLatin1String(p)))
            return true;
    return false;
}

// Lines of git's per-file header that say nothing a reader needs (the file list already shows the
// path and status): they are hidden, and the "diff --git" line becomes a plain file title. The line
// count never changes, so line indexes (used for partial commits) stay those of the original diff.
// The indexes of the title lines go to `titles`.
QVector<DiffLineRole> displayRoles(QStringList &lines, QVector<int> *titles)
{
    QVector<DiffLineRole> roles(lines.size(), DiffLineRole::Normal);
    int files = 0;
    for (const QString &l : lines)
        if (isFileHeader(l))
            ++files;
    auto stripPrefix = [](QString p) {
        if (p.size() > 2 && p.startsWith(QLatin1Char('"')) && p.endsWith(QLatin1Char('"')))
            p = p.mid(1, p.size() - 2);
        if (p.startsWith(QLatin1String("a/")) || p.startsWith(QLatin1String("b/")))
            p = p.mid(2);
        return p;
    };
    for (qsizetype i = 0; i < lines.size(); ++i) {
        if (!isFileHeader(lines[i]))
            continue;
        QString oldPath, newPath, renameFrom, renameTo;
        qsizetype j = i + 1;
        for (; j < lines.size(); ++j) {
            const QString &l = lines[j];
            if (isFileHeader(l) || l.startsWith(QLatin1String("@@")) || !isMetaLine(l))
                break;
            if (l.startsWith(QLatin1String("--- ")))
                oldPath = stripPrefix(l.mid(4));
            else if (l.startsWith(QLatin1String("+++ ")))
                newPath = stripPrefix(l.mid(4));
            else if (l.startsWith(QLatin1String("rename from ")) || l.startsWith(QLatin1String("copy from ")))
                renameFrom = l.mid(l.indexOf(QLatin1String("from ")) + 5);
            else if (l.startsWith(QLatin1String("rename to ")) || l.startsWith(QLatin1String("copy to ")))
                renameTo = l.mid(l.indexOf(QLatin1String("to ")) + 3);
            // Kept: mode changes and "Binary files … differ" carry information.
            if (!l.startsWith(QLatin1String("old mode")) && !l.startsWith(QLatin1String("new mode"))
                && !l.startsWith(QLatin1String("Binary files")))
                roles[j] = DiffLineRole::Hidden;
        }
        QString title;
        if (!renameFrom.isEmpty() && !renameTo.isEmpty())
            title = renameFrom + QStringLiteral("  →  ") + renameTo;
        else if (!newPath.isEmpty() && newPath != QLatin1String("/dev/null"))
            title = newPath;
        else if (!oldPath.isEmpty() && oldPath != QLatin1String("/dev/null"))
            title = oldPath;
        else {
            const QString &h = lines[i];
            if (h.startsWith(QLatin1String("diff --git "))) {
                const QString rest = h.mid(11); // "a/X b/X": both halves equal when there is no rename
                title = stripPrefix(rest.left((rest.size() - 1) / 2));
            } else if (h.startsWith(QLatin1String("new file: ")) || h.startsWith(QLatin1String("diff --cc "))) {
                title = h.mid(10); // pseudo diffs built by the main window
            } else {
                title = h;
            }
        }
        lines[i] = title;
        titles->append(int(i));
        // One file: the title would only repeat what the file list shows.
        roles[i] = files > 1 ? DiffLineRole::FileTitle : DiffLineRole::Hidden;
        i = j - 1;
    }
    return roles;
}

// Follows each file of the diff through its hunks. The old and the new version are two texts, so each
// has its own state; the views colour a line from it when they paint it.
QVector<LineSyntax> syntaxOf(const QStringList &lines, const QVector<int> &titles)
{
    QVector<LineSyntax> out(lines.size());
    int language = -1, oldState = 0, newState = 0;
    bool inHunk = false;
    qsizetype title = 0;
    for (qsizetype i = 0; i < lines.size(); ++i) {
        const QString &t = lines[i];
        if (title < titles.size() && titles[title] == i) {
            ++title;
            language = Syntax::languageFor(t);
            inHunk = false;
            continue;
        }
        if (language < 0)
            continue;
        const QChar c = t.isEmpty() ? QLatin1Char(' ') : t.front();
        if (c == QLatin1Char('@') && t.startsWith(QLatin1String("@@"))) {
            inHunk = hunkRe().match(t).hasMatch();
            const qsizetype next = title < titles.size() ? titles[title] : lines.size();
            QVector<QStringView> before, after;
            for (qsizetype k = i + 1; inHunk && k < next && !lines[k].startsWith(QLatin1String("@@")) && k - i <= 2000; ++k) {
                const QStringView text = QStringView(lines[k]).mid(1);
                if (!lines[k].startsWith(QLatin1Char('+')))
                    before << text;
                if (!lines[k].startsWith(QLatin1Char('-')))
                    after << text;
            }
            oldState = Syntax::initialState(language, before);
            newState = Syntax::initialState(language, after);
            continue;
        }
        if (!inHunk || c == QLatin1Char('\\'))
            continue;
        out[i] = {qint16(language), qint8(oldState), qint8(newState)};
        const QStringView text = QStringView(t).mid(1);
        if (c == QLatin1Char('-')) {
            oldState = Syntax::scan(language, text, oldState, nullptr);
        } else if (c == QLatin1Char('+')) {
            newState = Syntax::scan(language, text, newState, nullptr);
        } else {
            const bool same = oldState == newState;
            newState = Syntax::scan(language, text, newState, nullptr);
            oldState = same ? newState : Syntax::scan(language, text, oldState, nullptr);
        }
    }
    return out;
}

// File bar between the files of a multi-file diff: a raised band with rules above and below.
QColor fileBarColor(const QPalette &pal)
{
    const QColor c = Theme::colors().raised;
    return c.isValid() ? c : pal.color(QPalette::AlternateBase);
}

QColor fileBarRule(const QPalette &pal)
{
    const QColor c = Theme::colors().outline;
    return c.isValid() ? c : pal.color(QPalette::Mid);
}

QFont fileBarFont(const QFont &base)
{
    QFont f = QApplication::font();
    f.setBold(true);
    f.setPointSizeF(qMax(base.pointSizeF(), f.pointSizeF()) + 1.5);
    return f;
}

// Height of the empty first line of a file bar (the gap between files), 0 for the first file.
qreal fileBarGap(const QTextBlock &b)
{
    const QTextLayout *l = b.layout();
    return l && l->lineCount() > 1 && b.text().startsWith(QChar::LineSeparator) ? l->lineAt(0).height() : 0;
}

QFont monoFont()
{
    QFont f;
    f.setFamilies({QStringLiteral("Cascadia Mono"), QStringLiteral("Consolas"), QStringLiteral("JetBrains Mono"),
                   QStringLiteral("DejaVu Sans Mono"), QStringLiteral("Noto Sans Mono"), QStringLiteral("Liberation Mono"),
                   QStringLiteral("Menlo"), QStringLiteral("monospace")});
    f.setStyleHint(QFont::Monospace);
    f.setFixedPitch(true);
    f.setPointSize(10);
    return f;
}

QString expandTabs(const QString &s)
{
    if (!s.contains(QLatin1Char('\t')))
        return s;
    QString out;
    out.reserve(s.size() + 16);
    for (QChar ch : s) {
        if (ch == QLatin1Char('\t')) {
            const int n = 4 - int(out.size() % 4);
            out.append(QString(n, QLatin1Char(' ')));
        } else {
            out.append(ch);
        }
    }
    return out;
}

QColor orFallback(const QColor &c, const QColor &fallback)
{
    return c.isValid() ? c : fallback;
}

class Gutter : public QWidget
{
public:
    explicit Gutter(UnifiedDiffView *v)
        : QWidget(v)
        , m_view(v)
    {
    }
    QSize sizeHint() const override { return QSize(m_view->gutterWidth(), 0); }

protected:
    void paintEvent(QPaintEvent *e) override { m_view->paintGutter(e); }
    void mousePressEvent(QMouseEvent *e) override
    {
        if (e->button() == Qt::LeftButton)
            m_view->gutterPressed(e->position().toPoint().y());
    }

private:
    UnifiedDiffView *m_view;
};

} // namespace

QFont diffFont()
{
    return monoFont();
}

// ───────────────────────────── search ─────────────────────────────

QVector<int> DiffSearch::in(QStringView line, int from) const
{
    QVector<int> found;
    if (text.isEmpty())
        return found;
    for (qsizetype i = line.indexOf(text, from, cs); i >= 0; i = line.indexOf(text, i + text.size(), cs))
        found << int(i);
    return found;
}

void DiffSearch::collect(QStringView line, int from, int row, int side)
{
    if (matches.size() >= kMaxMatches)
        return;
    for (int start : in(line, from))
        if (matches.size() < kMaxMatches)
            matches.append({row, side, start});
}

bool DiffSearch::step(bool forward, int topRow)
{
    const int n = int(matches.size());
    if (n == 0)
        return false;
    if (current >= 0) {
        current = (current + (forward ? 1 : n - 1)) % n;
        return true;
    }
    const auto it = std::lower_bound(matches.cbegin(), matches.cend(), topRow, [](const Match &m, int row) { return m.row < row; });
    const int at = int(it - matches.cbegin());
    current = forward ? at % n : (at + n - 1) % n;
    return true;
}

bool DiffSearch::isCurrent(int row, int side, int start) const
{
    if (current < 0 || current >= matches.size())
        return false;
    const Match &m = matches[current];
    return m.row == row && m.side == side && m.start == start;
}

// ───────────────────────────── colours ─────────────────────────────

void DiffColors::update(const QPalette &pal)
{
    const ThemeColors &c = Theme::colors();
    const bool dark = pal.color(QPalette::Base).lightness() < 128;
    if (dark) {
        added = QColor(46, 160, 67, 46);
        removed = QColor(248, 81, 73, 46);
        hunk = QColor(56, 139, 253, 34);
        meta = QColor(110, 118, 129, 30);
        addedStrong = QColor(46, 160, 67, 115);
        removedStrong = QColor(248, 81, 73, 115);
        gutterAdded = QColor(46, 160, 67, 80);
        gutterRemoved = QColor(248, 81, 73, 80);
        filler = QColor(255, 255, 255, 9);
        match = QColor(0x9e, 0x6a, 0x03, 130);
        currentMatch = QColor(0x9e, 0x6a, 0x03);
        syntax[int(Syntax::Kind::Keyword)] = QColor(0xff, 0x7b, 0x72);
        syntax[int(Syntax::Kind::String)] = QColor(0xa5, 0xd6, 0xff);
        syntax[int(Syntax::Kind::Comment)] = QColor(0x9a, 0xa4, 0xaf);
        syntax[int(Syntax::Kind::Number)] = QColor(0x79, 0xc0, 0xff);
        syntax[int(Syntax::Kind::Meta)] = QColor(0x7e, 0xe7, 0x87);
    } else {
        added = QColor(0xe6, 0xff, 0xec);
        removed = QColor(0xff, 0xeb, 0xe9);
        hunk = QColor(0xdd, 0xf4, 0xff);
        meta = QColor(0xf3, 0xf5, 0xf8);
        addedStrong = QColor(0xab, 0xf2, 0xbc);
        removedStrong = QColor(0xff, 0xc1, 0xbd);
        gutterAdded = QColor(0xcc, 0xff, 0xd8);
        gutterRemoved = QColor(0xff, 0xd7, 0xd5);
        filler = QColor(0, 0, 0, 10);
        match = QColor(0xff, 0xe9, 0x8f);
        currentMatch = QColor(0xff, 0xb7, 0x4d);
        syntax[int(Syntax::Kind::Keyword)] = QColor(0xb3, 0x1d, 0x28);
        syntax[int(Syntax::Kind::String)] = QColor(0x0a, 0x30, 0x69);
        syntax[int(Syntax::Kind::Comment)] = QColor(0x59, 0x63, 0x6e);
        syntax[int(Syntax::Kind::Number)] = QColor(0x05, 0x50, 0xae);
        syntax[int(Syntax::Kind::Meta)] = QColor(0x82, 0x50, 0xdf);
    }
    if (c.accent.isValid()) { // hunk headers tinted with the theme's primary colour
        hunk = c.accent;
        hunk.setAlpha(dark ? 28 : 26);
    }
    gutter = orFallback(c.panel, pal.color(QPalette::Window));
    number = orFallback(c.muted, pal.color(QPalette::PlaceholderText));
    border = orFallback(c.border, pal.color(QPalette::Mid));
    text = orFallback(c.text, pal.color(QPalette::Text));
    selection = orFallback(c.accent, pal.color(QPalette::Highlight));
    selection.setAlpha(dark ? 70 : 50);
}

// ───────────────────────────── unified ─────────────────────────────

UnifiedDiffView::UnifiedDiffView(QWidget *parent)
    : QPlainTextEdit(parent)
{
    setReadOnly(true);
    setUndoRedoEnabled(false);
    setLineWrapMode(QPlainTextEdit::NoWrap);
    setFrameShape(QFrame::NoFrame);
    setTextInteractionFlags(Qt::TextSelectableByMouse | Qt::TextSelectableByKeyboard);
    const QFont f = monoFont();
    setFont(f);
    setTabStopDistance(QFontMetricsF(f).horizontalAdvance(QLatin1Char(' ')) * 4);

    m_gutter = new Gutter(this);
    connect(this, &QPlainTextEdit::updateRequest, this, [this](const QRect &r, int dy) {
        if (dy)
            m_gutter->scroll(0, dy);
        else
            m_gutter->update(0, r.y(), m_gutter->width(), r.height());
    });
    m_c.update(palette());
    layoutChildren();
}

void UnifiedDiffView::clearDiff()
{
    m_oldNo.clear();
    m_newNo.clear();
    m_syntax.clear();
    m_coloured.clear();
    m_search.matches.clear();
    m_search.current = -1;
    m_digits = 0;
    setPlainText(QString());
    layoutChildren();
}

void UnifiedDiffView::setDiff(const QStringList &lines, const QVector<DiffLineRole> &roles, const QVector<LineSyntax> &syntax, bool keepScroll)
{
    const int h = horizontalScrollBar()->value();
    const int v = verticalScrollBar()->value();
    setPlainText(lines.join(QLatin1Char('\n')));
    classifyLines(roles);
    m_syntax = syntax;
    m_coloured = QBitArray(syntax.size());
    layoutChildren();
    if (keepScroll) {
        horizontalScrollBar()->setValue(h);
        verticalScrollBar()->setValue(v);
    }
    viewport()->update();
    m_gutter->update();
}

void UnifiedDiffView::setWrap(bool on)
{
    const int top = firstVisibleBlock().blockNumber(); // keep the same line at the top
    setLineWrapMode(on ? QPlainTextEdit::WidgetWidth : QPlainTextEdit::NoWrap);
    if (const QTextBlock b = document()->findBlockByNumber(top); b.isValid())
        verticalScrollBar()->setValue(b.firstLineNumber());
    m_gutter->update();
}

void UnifiedDiffView::classifyLines(const QVector<DiffLineRole> &roles)
{
    bool anyHidden = false;
    const int n = document()->blockCount();
    m_oldNo.fill(0, n);
    m_newNo.fill(0, n);
    int oldNo = 0, newNo = 0, maxNo = 0;
    bool inHunk = false;
    int i = 0;
    for (QTextBlock b = document()->begin(); b.isValid(); b = b.next(), ++i) {
        const QString t = b.text();
        LineType type = LtContext;
        const DiffLineRole role = i < roles.size() ? roles[i] : DiffLineRole::Normal;
        if (role == DiffLineRole::Hidden) {
            type = LtMeta;
            if (!t.startsWith(QLatin1Char('\\')))
                inHunk = false;
            b.setVisible(false);
            anyHidden = true;
        } else if (role == DiffLineRole::FileTitle) {
            type = LtFile;
            inHunk = false;
            QTextCursor cur(b);
            cur.movePosition(QTextCursor::EndOfBlock, QTextCursor::KeepAnchor);
            QTextCharFormat bar;
            bar.setFont(fileBarFont(font()));
            // No colour of its own: the text follows the theme when it changes.
            cur.mergeCharFormat(bar);
            if (i > 0) {
                // Gap above every file but the first: a soft line break inside the same block, so the
                // block count (and the line indexes used for partial commits) stays the same.
                // (QPlainTextEdit ignores block margins.)
                QTextCursor start(b);
                start.insertText(QString(QChar::LineSeparator), bar);
            }
        } else if (isFileHeader(t)) {
            type = LtMeta;
            inHunk = false;
        } else if (t.startsWith(QLatin1String("@@"))) {
            type = LtHunk;
            const auto m = hunkRe().match(t);
            inHunk = m.hasMatch();
            if (inHunk) {
                oldNo = m.captured(1).toInt();
                newNo = m.captured(2).toInt();
            }
        } else if (inHunk) {
            if (t.startsWith(QLatin1Char('+'))) {
                type = LtAdded;
                m_newNo[i] = newNo++;
            } else if (t.startsWith(QLatin1Char('-'))) {
                type = LtRemoved;
                m_oldNo[i] = oldNo++;
            } else if (!t.startsWith(QLatin1Char('\\'))) {
                m_oldNo[i] = oldNo++;
                m_newNo[i] = newNo++;
            }
            maxNo = qMax(maxNo, qMax(oldNo, newNo));
        } else if (isMetaLine(t)) {
            type = LtMeta;
        }
        b.setUserState(type);
    }
    m_digits = maxNo > 0 ? qMax(3, int(QString::number(maxNo).size())) : 0;
    if (anyHidden)
        document()->markContentsDirty(0, document()->characterCount());
}

int UnifiedDiffView::textStart(int block) const
{
    return m_oldNo.value(block) || m_newNo.value(block) ? 1 : 0;
}

void UnifiedDiffView::setSearch(const QString &text, Qt::CaseSensitivity cs)
{
    m_search = {text, cs, {}, -1};
    if (!text.isEmpty()) {
        int i = 0;
        for (QTextBlock b = document()->begin(); b.isValid(); b = b.next(), ++i)
            if (b.isVisible() && b.userState() != LtFile)
                m_search.collect(b.text(), textStart(i), i, 0);
    }
    viewport()->update();
}

void UnifiedDiffView::stepSearch(bool forward)
{
    if (!m_search.step(forward, firstVisibleBlock().blockNumber()))
        return;
    const DiffSearch::Match &m = m_search.matches[m_search.current];
    // The cursor only marks the place: a selection would change what "Discard …" in the menu means.
    QTextCursor cur(document()->findBlockByNumber(m.row));
    cur.setPosition(cur.position() + m.start + int(m_search.text.size()));
    setTextCursor(cur);
    if (!viewport()->rect().contains(cursorRect(cur)))
        centerCursor();
    ensureCursorVisible();
    cur.setPosition(cur.block().position() + m.start);
    setTextCursor(cur); // the start of the match, too
    viewport()->update();
}

// Text colours are set on a line when it first comes into view: a large diff costs no more than a small one.
void UnifiedDiffView::colourVisibleLines()
{
    if (m_syntax.isEmpty())
        return;
    const QSignalBlocker quiet(document()->documentLayout()); // colours do not move anything
    const QPointF off = contentOffset();
    for (QTextBlock b = firstVisibleBlock(); b.isValid(); b = b.next()) {
        if (!b.isVisible())
            continue;
        if (blockBoundingGeometry(b).translated(off).top() > viewport()->height())
            break;
        const int i = b.blockNumber();
        if (i >= m_syntax.size() || m_coloured.testBit(i))
            continue;
        m_coloured.setBit(i);
        const LineSyntax &s = m_syntax[i];
        if (s.language < 0)
            continue;
        QVector<Syntax::Span> spans;
        const QString text = b.text();
        Syntax::scan(s.language, QStringView(text).mid(1), m_newNo[i] ? s.newState : s.oldState, &spans);
        if (spans.isEmpty())
            continue;
        QList<QTextLayout::FormatRange> formats;
        for (const Syntax::Span &span : std::as_const(spans)) {
            QTextLayout::FormatRange r;
            r.start = span.start + 1; // after the +, - or space
            r.length = span.length;
            r.format.setForeground(m_c.syntax[int(span.kind)]);
            formats << r;
        }
        b.layout()->setFormats(formats);
        document()->markContentsDirty(b.position(), b.length());
    }
}

void UnifiedDiffView::paintMatches(QPainter &p, const QTextBlock &b, const QPointF &topLeft) const
{
    const QTextLayout *layout = b.layout();
    const int i = b.blockNumber();
    for (int start : m_search.in(b.text(), textStart(i))) {
        const int end = start + int(m_search.text.size());
        for (int k = 0; k < layout->lineCount(); ++k) {
            const QTextLine line = layout->lineAt(k);
            const int from = qMax(start, line.textStart()), to = qMin(end, line.textStart() + line.textLength());
            if (from >= to)
                continue;
            const qreal x1 = line.cursorToX(from), x2 = line.cursorToX(to); // include the margin, line.x()
            p.fillRect(QRectF(topLeft.x() + x1, topLeft.y() + line.y(), x2 - x1, line.height()),
                       m_search.isCurrent(i, 0, start) ? m_c.currentMatch : m_c.match);
        }
    }
}

int UnifiedDiffView::gutterWidth() const
{
    if (m_digits == 0)
        return 0;
    const int cw = fontMetrics().horizontalAdvance(QLatin1Char('9'));
    return cw * m_digits * 2 + 28;
}

void UnifiedDiffView::layoutChildren()
{
    const int gw = gutterWidth();
    setViewportMargins(gw, 0, 0, 0);
    const QRect cr = contentsRect();
    m_gutter->setGeometry(cr.left(), cr.top(), gw, cr.height());
    m_gutter->setVisible(gw > 0);
}

void UnifiedDiffView::resizeEvent(QResizeEvent *e)
{
    QPlainTextEdit::resizeEvent(e);
    layoutChildren();
}

void UnifiedDiffView::changeEvent(QEvent *e)
{
    if (e->type() == QEvent::PaletteChange || e->type() == QEvent::ApplicationPaletteChange
        || e->type() == QEvent::StyleChange) {
        m_c.update(palette());
        m_coloured.fill(false);
    }
    QPlainTextEdit::changeEvent(e);
}

void UnifiedDiffView::updateGutterCursor()
{
    m_gutter->setCursor(selectable ? Qt::PointingHandCursor : Qt::ArrowCursor);
    m_gutter->update();
    viewport()->update();
}

void UnifiedDiffView::gutterPressed(int y)
{
    if (!selectable || !onLineClicked)
        return;
    const QPointF off = contentOffset();
    for (QTextBlock b = firstVisibleBlock(); b.isValid(); b = b.next()) {
        if (!b.isVisible())
            continue;
        const QRectF r = blockBoundingGeometry(b).translated(off);
        if (r.top() > y)
            break;
        if (y < r.bottom()) {
            const int type = b.userState();
            if (type == LtAdded || type == LtRemoved || type == LtHunk)
                onLineClicked(b.blockNumber());
            return;
        }
    }
}

void UnifiedDiffView::paintGutter(QPaintEvent *e)
{
    QPainter p(m_gutter);
    p.fillRect(e->rect(), m_c.gutter);
    p.setFont(font());
    const int w = m_gutter->width();
    const int half = (w - 4) / 2;
    const QPointF off = contentOffset();
    for (QTextBlock b = firstVisibleBlock(); b.isValid(); b = b.next()) {
        if (!b.isVisible())
            continue;
        const QRectF r = blockBoundingGeometry(b).translated(off);
        if (r.top() > e->rect().bottom())
            break;
        const int type = b.userState();
        const QRect row(0, int(r.top()), w, int(r.height()));
        const bool out = excluded && excluded->contains(b.blockNumber());
        if (out && (type == LtAdded || type == LtRemoved)) {
            // left out of the commit: neutral gutter, no check bar
        } else if (type == LtAdded)
            p.fillRect(row, m_c.gutterAdded);
        else if (type == LtRemoved)
            p.fillRect(row, m_c.gutterRemoved);
        else if (type == LtHunk)
            p.fillRect(row, m_c.hunk);
        else if (type == LtMeta)
            p.fillRect(row, m_c.meta);
        else if (type == LtFile) {
            const int gap = int(fileBarGap(b));
            p.fillRect(QRect(0, row.top(), w, gap), viewport()->palette().color(QPalette::Base)); // gap: no gutter
            const QRect bar = row.adjusted(0, gap, 0, 0);
            p.fillRect(bar, fileBarColor(palette()));
            p.fillRect(QRect(0, bar.top(), w, 1), fileBarRule(palette()));
            p.fillRect(QRect(0, bar.bottom(), w, 1), fileBarRule(palette()));
            continue; // no line numbers on the file bar
        }
        const int i = b.blockNumber();
        if (i < m_oldNo.size()) {
            p.setPen(m_c.number);
            const QTextLayout *l = b.layout(); // a wrapped line has its number next to its first row
            const int numH = l && l->lineCount() > 1 ? qRound(l->lineAt(0).height()) : row.height();
            if (m_oldNo[i])
                p.drawText(QRect(0, row.top(), half - 6, numH), Qt::AlignRight | Qt::AlignVCenter, QString::number(m_oldNo[i]));
            if (m_newNo[i])
                p.drawText(QRect(half, row.top(), half - 6, numH), Qt::AlignRight | Qt::AlignVCenter, QString::number(m_newNo[i]));
        }
        if (selectable && !out && (type == LtAdded || type == LtRemoved))
            p.fillRect(QRect(0, row.top(), 3, row.height()), m_c.selection.rgb()); // "will be committed" bar
    }
    p.fillRect(QRect(w - 1, e->rect().top(), 1, e->rect().height()), m_c.border);
}

void UnifiedDiffView::paintEvent(QPaintEvent *e)
{
    colourVisibleLines();
    if (m_digits > 0 || document()->blockCount() > 1) {
        QPainter p(viewport());
        const QPointF off = contentOffset();
        const qreal width = viewport()->width();
        const int bottom = e->rect().bottom();
        for (QTextBlock b = firstVisibleBlock(); b.isValid(); b = b.next()) {
            if (!b.isVisible())
                continue;
            const QRectF r = blockBoundingGeometry(b).translated(off);
            if (r.top() > bottom)
                break;
            const QColor *bg = nullptr;
            const bool out = excluded && excluded->contains(b.blockNumber()) && (b.userState() == LtAdded || b.userState() == LtRemoved);
            switch (out ? int(LtContext) : b.userState()) { // left out of the commit: shown like unchanged text
            case LtAdded: bg = &m_c.added; break;
            case LtRemoved: bg = &m_c.removed; break;
            case LtHunk: bg = &m_c.hunk; break;
            case LtMeta: bg = &m_c.meta; break;
            case LtFile: {
                const qreal gap = fileBarGap(b); // the gap above stays plain background
                const QRectF band(0, r.top() + gap, width, r.height() - gap);
                p.fillRect(band, fileBarColor(palette()));
                p.fillRect(QRectF(0, band.top(), width, 1), fileBarRule(palette()));
                p.fillRect(QRectF(0, band.bottom() - 1, width, 1), fileBarRule(palette()));
                continue;
            }
            default: break;
            }
            if (bg)
                p.fillRect(QRectF(0, r.top(), width, r.height()), *bg);
            if (!m_search.text.isEmpty())
                paintMatches(p, b, r.topLeft());
        }
    }
    QPlainTextEdit::paintEvent(e);
}

// ───────────────────────────── split ─────────────────────────────

SplitDiffView::SplitDiffView(QWidget *parent)
    : QAbstractScrollArea(parent)
{
    setFrameShape(QFrame::NoFrame);
    setFocusPolicy(Qt::StrongFocus);
    viewport()->setCursor(Qt::IBeamCursor);
    setFont(monoFont());
    m_c.update(palette());
}

void SplitDiffView::clearDiff()
{
    m_rows.clear();
    m_rows.squeeze();
    m_search.matches.clear();
    m_search.current = -1;
    m_digits = 0;
    m_maxChars = 0;
    m_layoutWidth = -1;
    m_selSide = m_selAnchor = m_selEnd = -1;
    updateScrollBars();
    viewport()->update();
}

void SplitDiffView::setDiff(const QStringList &lines, const QVector<DiffLineRole> &roles, const QVector<LineSyntax> &syntax, bool keepScroll)
{
    const int h = horizontalScrollBar()->value();
    const int v = verticalScrollBar()->value();
    build(lines, roles, syntax);
    m_layoutWidth = -1;
    m_selSide = m_selAnchor = m_selEnd = -1;
    updateScrollBars();
    horizontalScrollBar()->setValue(keepScroll ? h : 0);
    verticalScrollBar()->setValue(keepScroll ? v : 0);
    viewport()->update();
}

void SplitDiffView::setSearch(const QString &text, Qt::CaseSensitivity cs)
{
    m_search = {text, cs, {}, -1};
    for (int i = 0; i < m_rows.size() && !text.isEmpty(); ++i) {
        const Row &row = m_rows[i];
        if (row.span) {
            if (row.l.type != File)
                m_search.collect(row.l.text, 0, i, 0);
            continue;
        }
        if (row.l.type != Context) // unchanged lines count once
            m_search.collect(row.l.text, 0, i, 0);
        m_search.collect(row.r.text, 0, i, 1);
    }
    viewport()->update();
}

void SplitDiffView::stepSearch(bool forward)
{
    if (!m_search.step(forward, rowOfLine(verticalScrollBar()->value())))
        return;
    const DiffSearch::Match &m = m_search.matches[m_search.current];
    const Row &row = m_rows[m.row];
    const QString &text = m.side == 0 ? row.l.text : row.r.text;
    const int width = textWidth(row.span);
    int line = rowTop(m.row);
    if (m_wrap) {
        const QVector<int> starts = wrapStarts(text, width);
        line += int(std::upper_bound(starts.cbegin(), starts.cend(), m.start) - starts.cbegin()) - 1;
    }
    const int visible = qMax(1, viewport()->height() / rowHeight());
    QScrollBar *v = verticalScrollBar();
    if (line < v->value() || line >= v->value() + visible)
        v->setValue(line - visible / 2);
    if (!m_wrap) {
        const QFontMetrics fm = fontMetrics();
        const int x1 = fm.horizontalAdvance(text.left(m.start));
        const int x2 = x1 + fm.horizontalAdvance(text.mid(m.start, m_search.text.size()));
        QScrollBar *h = horizontalScrollBar();
        if (x1 < h->value() || x2 > h->value() + width)
            h->setValue(x2 <= width ? 0 : x1 - width / 3);
    }
    viewport()->update();
}

void SplitDiffView::build(const QStringList &lines, const QVector<DiffLineRole> &roles, const QVector<LineSyntax> &syntax)
{
    m_rows.clear();
    m_maxChars = 0;
    QVector<Side> dels, adds;
    int oldNo = 0, newNo = 0, maxNo = 0;
    bool inHunk = false;

    auto noteWidth = [this](const QString &s) { m_maxChars = qMax(m_maxChars, int(s.size())); };
    int lineNo = -1; // index of the current line in the diff text
    auto pushSpan = [&](const QString &t, Type type) {
        Row row;
        row.span = true;
        row.l.text = expandTabs(t);
        row.l.type = type;
        row.l.src = lineNo;
        noteWidth(row.l.text);
        m_rows.append(row);
    };
    // Pair the pending removed/added run row by row; mark what changed inside each pair.
    auto flush = [&] {
        const qsizetype n = qMax(dels.size(), adds.size());
        for (qsizetype i = 0; i < n; ++i) {
            Row row;
            if (i < dels.size())
                row.l = dels[i];
            if (i < adds.size())
                row.r = adds[i];
            if (row.l.type == Removed && row.r.type == Added) {
                const QString &a = row.l.text, &b = row.r.text;
                const int la = int(a.size()), lb = int(b.size());
                int pre = 0;
                while (pre < la && pre < lb && a[pre] == b[pre])
                    ++pre;
                int suf = 0;
                while (suf < la - pre && suf < lb - pre && a[la - 1 - suf] == b[lb - 1 - suf])
                    ++suf;
                // Only worth marking when part of the line stayed the same.
                if (pre + suf >= 2) {
                    if (la - pre - suf > 0) {
                        row.l.hlStart = pre;
                        row.l.hlLen = la - pre - suf;
                    }
                    if (lb - pre - suf > 0) {
                        row.r.hlStart = pre;
                        row.r.hlLen = lb - pre - suf;
                    }
                }
            }
            m_rows.append(row);
        }
        dels.clear();
        adds.clear();
    };

    m_rows.reserve(lines.size());
    for (const QString &t : lines) {
        ++lineNo;
        const DiffLineRole role = lineNo < roles.size() ? roles[lineNo] : DiffLineRole::Normal;
        if (role == DiffLineRole::Hidden) {
            if (!t.startsWith(QLatin1Char('\\')))
                inHunk = false;
            continue;
        }
        if (role == DiffLineRole::FileTitle) {
            flush();
            inHunk = false;
            if (!m_rows.isEmpty())
                pushSpan(QString(), Plain); // empty row: space between files
            pushSpan(t, File);
        } else if (isFileHeader(t)) {
            flush();
            inHunk = false;
            pushSpan(t, Meta);
        } else if (t.startsWith(QLatin1String("@@"))) {
            flush();
            const auto m = hunkRe().match(t);
            inHunk = m.hasMatch();
            if (inHunk) {
                oldNo = m.captured(1).toInt();
                newNo = m.captured(2).toInt();
            }
            pushSpan(t, Hunk);
        } else if (inHunk && t.startsWith(QLatin1Char('-'))) {
            if (!adds.isEmpty())
                flush();
            Side s;
            s.text = expandTabs(t.mid(1));
            s.no = oldNo++;
            s.type = Removed;
            s.src = lineNo;
            s.language = syntax.value(lineNo).language;
            s.state = syntax.value(lineNo).oldState;
            noteWidth(s.text);
            dels.append(s);
        } else if (inHunk && t.startsWith(QLatin1Char('+'))) {
            Side s;
            s.text = expandTabs(t.mid(1));
            s.no = newNo++;
            s.type = Added;
            s.src = lineNo;
            s.language = syntax.value(lineNo).language;
            s.state = syntax.value(lineNo).newState;
            noteWidth(s.text);
            adds.append(s);
        } else if (inHunk && t.startsWith(QLatin1Char('\\'))) {
            flush();
            pushSpan(t, Meta); // "\ No newline at end of file"
        } else if (inHunk) {
            flush();
            Row row;
            row.l.text = expandTabs(t.mid(1));
            row.l.no = oldNo++;
            row.l.type = Context;
            row.l.language = syntax.value(lineNo).language;
            row.l.state = syntax.value(lineNo).oldState;
            row.r = row.l;
            row.r.no = newNo++;
            row.r.state = syntax.value(lineNo).newState;
            noteWidth(row.l.text);
            m_rows.append(row);
        } else {
            flush();
            pushSpan(t, isMetaLine(t) ? Meta : Plain);
        }
        if (inHunk)
            maxNo = qMax(maxNo, qMax(oldNo, newNo));
    }
    flush();
    m_digits = maxNo > 0 ? qMax(3, int(QString::number(maxNo).size())) : 0;
}

int SplitDiffView::rowHeight() const
{
    return qMax(1, fontMetrics().lineSpacing() + 2);
}

int SplitDiffView::numberWidth() const
{
    if (m_digits == 0)
        return 0;
    return fontMetrics().horizontalAdvance(QLatin1Char('9')) * m_digits + 18;
}

void SplitDiffView::setWrap(bool on)
{
    if (on == m_wrap)
        return;
    const int top = rowOfLine(verticalScrollBar()->value()); // keep the same row at the top
    m_wrap = on;
    m_layoutWidth = -1;
    updateScrollBars();
    verticalScrollBar()->setValue(rowTop(top));
    horizontalScrollBar()->setValue(0);
    viewport()->update();
}

int SplitDiffView::rowTop(int row) const
{
    return m_wrap ? m_rowTops.value(row) : row;
}

int SplitDiffView::rowOfLine(int line) const
{
    if (!m_wrap || m_rowTops.isEmpty())
        return line;
    return int(std::upper_bound(m_rowTops.cbegin(), m_rowTops.cend(), line) - m_rowTops.cbegin()) - 1;
}

// Room for text in one half, or across both for headers.
int SplitDiffView::textWidth(bool span) const
{
    const int w = viewport()->width();
    return qMax(1, (span ? w : w / 2) - numberWidth() - 16);
}

// Where each row of a wrapped line starts. Breaks after a space when there is one, else anywhere.
// Measured per character: laying out every line with QTextLayout is too slow for large diffs.
QVector<int> SplitDiffView::wrapStarts(const QString &text, int width) const
{
    QVector<int> starts{0};
    const QFontMetricsF fm(font());
    qreal x = 0;
    qreal sinceBreak = 0; // width of the text after the last possible break
    int lastBreak = -1;
    for (int i = 0; i < text.size();) {
        char32_t ch = text[i].unicode();
        int len = 1;
        if (text[i].isHighSurrogate() && i + 1 < text.size() && text[i + 1].isLowSurrogate()) {
            ch = QChar::surrogateToUcs4(text[i], text[i + 1]);
            len = 2;
        }
        auto it = m_charWidths.constFind(ch);
        if (it == m_charWidths.constEnd())
            it = m_charWidths.insert(ch, QChar::isMark(ch) ? 0 : fm.horizontalAdvance(text.mid(i, len)));
        const qreal cw = *it;
        // Spaces may hang over the edge, so a line never starts with the space that ended the last one.
        if (x + cw > width && i > starts.last() && ch != U' ' && cw > 0) {
            if (lastBreak > starts.last()) {
                starts.append(lastBreak);
                x = sinceBreak;
            }
            if (x + cw > width && i > starts.last()) {
                starts.append(i);
                x = 0;
            }
            lastBreak = -1;
        }
        x += cw;
        sinceBreak += cw;
        i += len;
        if (ch == U' ') {
            lastBreak = i;
            sinceBreak = 0;
        }
    }
    return starts;
}

void SplitDiffView::layoutRows()
{
    if (!m_wrap) {
        m_rowTops.clear();
        return;
    }
    if (m_layoutWidth == viewport()->width())
        return;
    m_layoutWidth = viewport()->width();
    m_rowTops.resize(m_rows.size() + 1);
    const int sideW = textWidth(false), spanW = textWidth(true);
    int line = 0;
    for (qsizetype i = 0; i < m_rows.size(); ++i) {
        const Row &r = m_rows[i];
        m_rowTops[i] = line;
        if (r.span) {
            line += r.l.type == File ? 1 : int(wrapStarts(r.l.text, spanW).size());
        } else {
            const int left = int(wrapStarts(r.l.text, sideW).size());
            line += r.l.type == Context ? left : qMax(left, int(wrapStarts(r.r.text, sideW).size()));
        }
    }
    m_rowTops[m_rows.size()] = line;
}

void SplitDiffView::updateScrollBars()
{
    layoutRows();
    const int rh = rowHeight();
    const int visible = qMax(1, viewport()->height() / rh);
    verticalScrollBar()->setRange(0, qMax(0, rowTop(int(m_rows.size())) - visible));
    verticalScrollBar()->setPageStep(visible);
    verticalScrollBar()->setSingleStep(1);

    const int cw = fontMetrics().horizontalAdvance(QLatin1Char('M'));
    const int textW = textWidth(false);
    horizontalScrollBar()->setRange(0, m_wrap ? 0 : qMax(0, m_maxChars * cw + 24 - textW));
    horizontalScrollBar()->setPageStep(textW);
    horizontalScrollBar()->setSingleStep(cw * 3);
}

int SplitDiffView::rowAt(int y) const
{
    const int row = rowOfLine(verticalScrollBar()->value() + y / rowHeight());
    return qBound(0, row, qMax(0, int(m_rows.size()) - 1));
}

int SplitDiffView::sideAt(int x) const
{
    return x < viewport()->width() / 2 ? 0 : 1;
}

// Draws text[from, to) as one line, with the search matches behind it. The pen is the plain text colour.
void SplitDiffView::paintText(QPainter &p, const QString &text, int from, int to, int x, int lineTop,
                              const QVector<Syntax::Span> &spans, int row, int side) const
{
    const QFontMetrics fm = fontMetrics();
    const int rh = rowHeight();
    if (!m_search.text.isEmpty()) {
        for (int start : m_search.in(QStringView(text).left(to + m_search.text.size()))) {
            const int a = qMax(from, start), b = qMin(to, start + int(m_search.text.size()));
            if (a >= b)
                continue;
            const int hx = x + fm.horizontalAdvance(text.mid(from, a - from));
            p.fillRect(QRect(hx, lineTop + 1, fm.horizontalAdvance(text.mid(a, b - a)), rh - 2),
                       m_search.isCurrent(row, side, start) ? m_c.currentMatch : m_c.match);
        }
    }
    const int baseline = lineTop + (rh - fm.height()) / 2 + fm.ascent();
    QList<QTextLayout::FormatRange> formats;
    for (const Syntax::Span &s : spans) {
        const int a = qMax(from, s.start), b = qMin(to, s.start + s.length);
        if (a >= b)
            continue;
        QTextLayout::FormatRange r;
        r.start = a - from;
        r.length = b - a;
        r.format.setForeground(m_c.syntax[int(s.kind)]);
        formats << r;
    }
    if (formats.isEmpty()) {
        p.drawText(QPoint(x, baseline), text.mid(from, to - from));
        return;
    }
    QTextLayout layout(text.mid(from, to - from), font(), viewport());
    QTextOption option;
    option.setWrapMode(QTextOption::NoWrap);
    layout.setTextOption(option);
    layout.setFormats(formats);
    layout.beginLayout();
    QTextLine line = layout.createLine();
    line.setLineWidth(1e6);
    layout.endLayout();
    layout.draw(&p, QPointF(x, baseline - line.ascent()));
}

void SplitDiffView::paintSide(QPainter &p, const Side &s, int x, int w, int y, int rowH, bool selected, int row, int side) const
{
    const int rh = rowHeight(); // one text line; the row is taller when it is wrapped
    const int nw = numberWidth();
    const QRect gutter(x, y, nw, rowH);
    const QRect textRect(x + nw, y, w - nw, rowH);
    const bool out = excluded && s.src >= 0 && excluded->contains(s.src) && (s.type == Added || s.type == Removed);
    switch (out ? Context : s.type) {
    case Added:
        p.fillRect(gutter, m_c.gutterAdded);
        p.fillRect(textRect, m_c.added);
        break;
    case Removed:
        p.fillRect(gutter, m_c.gutterRemoved);
        p.fillRect(textRect, m_c.removed);
        break;
    case Filler: {
        const QRect all(x, y, w, rowH);
        p.fillRect(all, m_c.filler);
        QColor hatch = m_c.border;
        hatch.setAlpha(110);
        p.setBrushOrigin(0, -verticalScrollBar()->value() * rh);
        p.fillRect(all, QBrush(hatch, Qt::BDiagPattern));
        return;
    }
    default:
        p.fillRect(gutter, m_c.gutter);
        break;
    }
    if (selected)
        p.fillRect(textRect, m_c.selection);

    const QFontMetrics fm = fontMetrics();
    if (s.no) {
        p.setPen(m_c.number);
        p.drawText(QRect(x, y, nw - 8, rh), Qt::AlignRight | Qt::AlignVCenter, QString::number(s.no));
    }
    if (selectable && !out && (s.type == Added || s.type == Removed))
        p.fillRect(QRect(x, y, 3, rowH), m_c.selection.rgb()); // "will be committed" bar
    if (s.text.isEmpty())
        return;

    p.save();
    p.setClipRect(textRect.adjusted(1, 0, 0, 0));
    const int x0 = x + nw + 8 - horizontalScrollBar()->value();
    QVector<Syntax::Span> spans;
    if (s.language >= 0)
        Syntax::scan(s.language, s.text, s.state, &spans);
    if (m_wrap) {
        const QVector<int> starts = wrapStarts(s.text, textWidth(false));
        p.setPen(m_c.text);
        for (int k = qMax(0, -y / rh); k < starts.size() && y + k * rh < viewport()->height(); ++k) {
            const int from = starts[k];
            const int to = k + 1 < starts.size() ? starts[k + 1] : int(s.text.size());
            const int hlFrom = qMax(from, s.hlStart), hlTo = qMin(to, s.hlStart + s.hlLen);
            if (s.hlStart >= 0 && !out && hlFrom < hlTo) {
                const int hx = x0 + fm.horizontalAdvance(s.text.mid(from, hlFrom - from));
                const int hw = fm.horizontalAdvance(s.text.mid(hlFrom, hlTo - hlFrom));
                p.fillRect(QRect(hx, y + k * rh + 1, hw, rh - 2), s.type == Added ? m_c.addedStrong : m_c.removedStrong);
            }
            paintText(p, s.text, from, to, x0, y + k * rh, spans, row, side);
        }
        p.restore();
        return;
    }
    if (s.hlStart >= 0 && !out) {
        const int hx = x0 + fm.horizontalAdvance(s.text.left(s.hlStart));
        const int hw = fm.horizontalAdvance(s.text.mid(s.hlStart, s.hlLen));
        p.fillRect(QRect(hx, y + 1, hw, rh - 2), s.type == Added ? m_c.addedStrong : m_c.removedStrong);
    }
    // Do not shape kilobytes of text that would be clipped away anyway.
    const int cw = qMax(1, fm.horizontalAdvance(QLatin1Char('M')));
    const int maxChars = (horizontalScrollBar()->value() + w) / cw * 2 + 64;
    p.setPen(m_c.text);
    paintText(p, s.text, 0, qMin(maxChars, int(s.text.size())), x0, y, spans, row, side);
    p.restore();
}

void SplitDiffView::paintEvent(QPaintEvent *e)
{
    QPainter p(viewport());
    const ThemeColors &tc = Theme::colors();
    p.fillRect(e->rect(), orFallback(tc.window, palette().color(QPalette::Base)));
    p.setFont(font());

    const int rh = rowHeight();
    const int w = viewport()->width();
    const int half = w / 2;
    const int nw = numberWidth();
    const int topLine = verticalScrollBar()->value();
    const int first = rowOfLine(topLine);
    const int selLo = qMin(m_selAnchor, m_selEnd), selHi = qMax(m_selAnchor, m_selEnd);

    for (int i = first; i < m_rows.size(); ++i) {
        const int y = (rowTop(i) - topLine) * rh; // negative when the first row is partly scrolled away
        if (y >= viewport()->height())
            break;
        const int rowH = (rowTop(i + 1) - rowTop(i)) * rh;
        const Row &row = m_rows[i];
        const bool sel = m_selSide >= 0 && i >= selLo && i <= selHi;
        if (row.span) {
            const QRect r(0, y, w, rowH);
            if (row.l.type == Hunk)
                p.fillRect(r, m_c.hunk);
            else if (row.l.type == Meta)
                p.fillRect(r, m_c.meta);
            if (row.l.type == File) {
                p.fillRect(r, fileBarColor(palette()));
                p.fillRect(QRect(0, r.top(), w, 1), fileBarRule(palette()));
                p.fillRect(QRect(0, r.bottom(), w, 1), fileBarRule(palette()));
                if (sel)
                    p.fillRect(r, m_c.selection);
                p.save();
                p.setClipRect(r);
                QFont bar = QApplication::font(); // rows have a fixed height here: bold, not bigger
                bar.setBold(true);
                p.setFont(bar);
                p.setPen(palette().color(QPalette::Text));
                p.drawText(r.adjusted(12, 0, -12, 0), Qt::AlignVCenter | Qt::AlignLeft, row.l.text);
                p.restore();
                continue;
            }
            if (sel)
                p.fillRect(r, m_c.selection);
            if (!row.l.text.isEmpty()) {
                p.save();
                p.setClipRect(r);
                p.setPen(row.l.type == Plain ? m_c.text : m_c.number);
                const int x0 = (nw ? nw + 8 : 10) - horizontalScrollBar()->value();
                const QVector<int> starts = m_wrap ? wrapStarts(row.l.text, textWidth(true)) : QVector<int>{0};
                for (int k = 0; k < starts.size(); ++k)
                    paintText(p, row.l.text, starts[k], k + 1 < starts.size() ? starts[k + 1] : int(row.l.text.size()), x0, y + k * rh, {}, i, 0);
                p.restore();
            }
            continue;
        }
        paintSide(p, row.l, 0, half, y, rowH, sel && m_selSide == 0, i, 0);
        paintSide(p, row.r, half, w - half, y, rowH, sel && m_selSide == 1, i, 1);
        p.fillRect(QRect(half, y, 1, rowH), m_c.border);
    }
}

void SplitDiffView::resizeEvent(QResizeEvent *e)
{
    QAbstractScrollArea::resizeEvent(e);
    const int top = rowOfLine(verticalScrollBar()->value());
    const bool rewrap = m_wrap && m_layoutWidth != viewport()->width();
    updateScrollBars();
    if (rewrap) // other line breaks: keep the same row at the top
        verticalScrollBar()->setValue(rowTop(top));
}

void SplitDiffView::changeEvent(QEvent *e)
{
    if (e->type() == QEvent::PaletteChange || e->type() == QEvent::ApplicationPaletteChange
        || e->type() == QEvent::StyleChange) {
        m_c.update(palette());
        viewport()->update();
    } else if (e->type() == QEvent::FontChange) {
        m_charWidths.clear();
        m_layoutWidth = -1;
        updateScrollBars();
    }
    QAbstractScrollArea::changeEvent(e);
}

void SplitDiffView::scrollContentsBy(int, int)
{
    viewport()->update();
}

void SplitDiffView::mousePressEvent(QMouseEvent *e)
{
    if (e->button() == Qt::LeftButton && !m_rows.isEmpty() && selectable && onLineClicked) {
        const QPoint pos = e->position().toPoint();
        const int row = rowAt(pos.y());
        const int side = sideAt(pos.x());
        const int x0 = side == 0 ? 0 : viewport()->width() / 2;
        const Row &r = m_rows[row];
        if (r.span && r.l.type == Hunk && r.l.src >= 0 && pos.x() < numberWidth() + 8) {
            onLineClicked(r.l.src);
            return;
        }
        const Side &s = side == 0 ? r.l : r.r;
        if (!r.span && pos.x() >= x0 && pos.x() < x0 + numberWidth() && s.src >= 0 && (s.type == Added || s.type == Removed)) {
            onLineClicked(s.src);
            return;
        }
    }
    if (e->button() == Qt::LeftButton && !m_rows.isEmpty()) {
        const int row = rowAt(e->position().toPoint().y());
        const int side = sideAt(e->position().toPoint().x());
        if ((e->modifiers() & Qt::ShiftModifier) && m_selSide == side && m_selAnchor >= 0) {
            m_selEnd = row;
        } else {
            m_selSide = side;
            m_selAnchor = m_selEnd = row;
        }
        viewport()->update();
    }
    QAbstractScrollArea::mousePressEvent(e);
}

void SplitDiffView::mouseMoveEvent(QMouseEvent *e)
{
    if ((e->buttons() & Qt::LeftButton) && m_selSide >= 0) {
        const int y = e->position().toPoint().y();
        if (y < 0)
            verticalScrollBar()->setValue(verticalScrollBar()->value() - 1);
        else if (y > viewport()->height())
            verticalScrollBar()->setValue(verticalScrollBar()->value() + 1);
        const int row = rowAt(qBound(0, y, viewport()->height() - 1));
        if (row != m_selEnd) {
            m_selEnd = row;
            viewport()->update();
        }
    }
    QAbstractScrollArea::mouseMoveEvent(e);
}

void SplitDiffView::mouseDoubleClickEvent(QMouseEvent *e)
{
    mousePressEvent(e);
}

void SplitDiffView::copySelection() const
{
    if (m_selSide < 0 || m_selAnchor < 0 || m_rows.isEmpty())
        return;
    const int lo = qMin(m_selAnchor, m_selEnd), hi = qMin(int(m_rows.size()) - 1, qMax(m_selAnchor, m_selEnd));
    QStringList out;
    for (int i = lo; i <= hi; ++i) {
        const Row &row = m_rows[i];
        const Side &s = row.span ? row.l : (m_selSide == 0 ? row.l : row.r);
        if (s.type != Filler)
            out << s.text;
    }
    QGuiApplication::clipboard()->setText(out.join(QLatin1Char('\n')));
}

void SplitDiffView::keyPressEvent(QKeyEvent *e)
{
    if (e->matches(QKeySequence::Copy)) {
        copySelection();
        return;
    }
    if (e->matches(QKeySequence::SelectAll) && !m_rows.isEmpty()) {
        if (m_selSide < 0)
            m_selSide = 1;
        m_selAnchor = 0;
        m_selEnd = int(m_rows.size()) - 1;
        viewport()->update();
        return;
    }
    if (e->key() == Qt::Key_Home && (e->modifiers() & Qt::ControlModifier)) {
        verticalScrollBar()->setValue(0);
        return;
    }
    if (e->key() == Qt::Key_End && (e->modifiers() & Qt::ControlModifier)) {
        verticalScrollBar()->setValue(verticalScrollBar()->maximum());
        return;
    }
    QAbstractScrollArea::keyPressEvent(e);
}

void SplitDiffView::contextMenuEvent(QContextMenuEvent *e)
{
    if (m_rows.isEmpty())
        return;
    const int side = sideAt(e->pos().x());
    QMenu menu(this);
    QAction *copy = menu.addAction(tr("Copy"), this, &SplitDiffView::copySelection);
    copy->setShortcut(QKeySequence::Copy);
    copy->setEnabled(m_selSide >= 0);
    menu.addAction(side == 0 ? tr("Select all (old)") : tr("Select all (new)"), this, [this, side] {
        m_selSide = side;
        m_selAnchor = 0;
        m_selEnd = int(m_rows.size()) - 1;
        viewport()->update();
    });
    if (discardable && onDiscard) {
        const bool range = m_selSide >= 0 && m_selAnchor >= 0;
        const int lo = range ? qMin(m_selAnchor, m_selEnd) : rowAt(e->pos().y());
        const int hi = range ? qMax(m_selAnchor, m_selEnd) : lo;
        QList<int> lines;
        for (int r = qMax(0, lo); r <= hi && r < m_rows.size(); ++r)
            for (const Side *s : {&m_rows[r].l, &m_rows[r].r})
                if (s->src >= 0)
                    lines << s->src;
        menu.addSeparator();
        menu.addAction(range && hi > lo ? tr("Discard selected lines…") : tr("Discard this line…"), this,
                       [this, lines] { onDiscard(lines, false); });
        menu.addAction(tr("Discard this hunk…"), this, [this, lines] { onDiscard(lines, true); });
    }
    menu.exec(e->globalPos());
}

void UnifiedDiffView::contextMenuEvent(QContextMenuEvent *e)
{
    QMenu *menu = createStandardContextMenu(e->pos());
    if (discardable && onDiscard) {
        const QTextCursor c = textCursor();
        QList<int> lines;
        if (c.hasSelection()) {
            const int a = document()->findBlock(c.selectionStart()).blockNumber();
            const int b = document()->findBlock(c.selectionEnd()).blockNumber();
            for (int i = a; i <= b; ++i)
                lines << i;
        } else {
            lines << cursorForPosition(e->pos()).blockNumber();
        }
        menu->addSeparator();
        menu->addAction(c.hasSelection() ? tr("Discard selected lines…") : tr("Discard this line…"), this,
                        [this, lines] { onDiscard(lines, false); });
        menu->addAction(tr("Discard this hunk…"), this, [this, lines] { onDiscard(lines, true); });
    }
    menu->exec(e->globalPos());
    delete menu;
}

// ───────────────────────────── container ─────────────────────────────

DiffView::DiffView(QWidget *parent)
    : QWidget(parent)
{
    auto *v = new QVBoxLayout(this);
    v->setContentsMargins(0, 0, 0, 0);
    v->setSpacing(0);

    m_header = new QWidget;
    m_header->setObjectName(QStringLiteral("diffHeader"));
    m_header->setAttribute(Qt::WA_StyledBackground);
    auto *h = new QHBoxLayout(m_header);
    h->setContentsMargins(12, 5, 10, 5);
    h->setSpacing(0);
    m_stats = new QLabel;
    m_stats->setTextFormat(Qt::RichText);
    h->addWidget(m_stats);
    h->addStretch(1);

    m_findBtn = new QToolButton;
    m_findBtn->setObjectName(QStringLiteral("flatTool"));
    m_findBtn->setText(tr("Find"));
    m_findBtn->setToolTip(tr("Find text in this diff (F3, or Ctrl+F in the diff)"));
    m_findBtn->setCursor(Qt::PointingHandCursor);
    m_findBtn->setFocusPolicy(Qt::NoFocus);
    connect(m_findBtn, &QToolButton::clicked, this, [this] { m_findBar->isHidden() ? openFind() : closeFind(); });
    h->addWidget(m_findBtn);

    m_optionsBtn = new QToolButton;
    m_optionsBtn->setObjectName(QStringLiteral("flatTool"));
    m_optionsBtn->setText(tr("Options"));
    m_optionsBtn->setToolTip(tr("Whitespace, line wrapping, syntax colors and context lines"));
    m_optionsBtn->setCursor(Qt::PointingHandCursor);
    m_optionsBtn->setFocusPolicy(Qt::NoFocus);
    m_optionsBtn->setPopupMode(QToolButton::InstantPopup);
    {
        auto *menu = new QMenu(m_optionsBtn);
        QAction *ws = menu->addAction(tr("Hide whitespace changes"));
        ws->setCheckable(true);
        connect(ws, &QAction::toggled, this, [this](bool on) {
            if (on == ignoreWhitespace())
                return;
            QSettings().setValue(QStringLiteral("diffIgnoreWhitespace"), on);
            emit optionsChanged();
        });
        QAction *wrap = menu->addAction(tr("Wrap long lines"));
        wrap->setCheckable(true);
        connect(wrap, &QAction::triggered, this, [](bool on) { setWrapLines(on); });
        QAction *syntax = menu->addAction(tr("Syntax colors"));
        syntax->setCheckable(true);
        connect(syntax, &QAction::triggered, this, [](bool on) { setSyntaxColours(on); });
        menu->addSection(tr("Context lines"));
        auto *group = new QActionGroup(menu);
        QList<QPair<QAction *, int>> contexts;
        for (int n : {3, 10, 25, 0}) {
            QAction *a = menu->addAction(n ? tr("%1 lines").arg(n) : tr("Whole file"));
            a->setCheckable(true);
            group->addAction(a);
            contexts.append({a, n});
            connect(a, &QAction::triggered, this, [this, n] {
                if (n == contextLines())
                    return;
                QSettings().setValue(QStringLiteral("diffContext"), n);
                emit optionsChanged();
            });
        }
        connect(menu, &QMenu::aboutToShow, this, [ws, wrap, syntax, contexts] {
            QSignalBlocker block(ws);
            ws->setChecked(ignoreWhitespace());
            wrap->setChecked(wrapLines());
            syntax->setChecked(syntaxColours());
            for (const auto &c : contexts)
                c.first->setChecked(c.second == contextLines());
        });
        m_optionsBtn->setMenu(menu);
    }
    {
        QSizePolicy sp = m_optionsBtn->sizePolicy();
        sp.setRetainSizeWhenHidden(true);
        m_optionsBtn->setSizePolicy(sp);
    }
    h->addWidget(m_optionsBtn);
    h->addSpacing(8);

    m_unifiedBtn = new QToolButton;
    m_unifiedBtn->setObjectName(QStringLiteral("segLeft"));
    m_unifiedBtn->setText(tr("Unified"));
    m_splitBtn = new QToolButton;
    m_splitBtn->setObjectName(QStringLiteral("segRight"));
    m_splitBtn->setText(tr("Split"));
    for (QToolButton *b : {m_unifiedBtn, m_splitBtn}) {
        b->setCheckable(true);
        b->setAutoExclusive(true);
        b->setCursor(Qt::PointingHandCursor);
        b->setFocusPolicy(Qt::NoFocus);
        QSizePolicy sp = b->sizePolicy();
        sp.setRetainSizeWhenHidden(true); // the header keeps its height when an image hides them
        b->setSizePolicy(sp);
        h->addWidget(b);
    }
    m_unifiedBtn->setToolTip(tr("Show old and new lines in one column"));
    m_splitBtn->setToolTip(tr("Show old and new versions side by side"));
    m_unifiedBtn->setChecked(true);
    connect(m_unifiedBtn, &QToolButton::clicked, this, [this] { setSplit(false); });
    connect(m_splitBtn, &QToolButton::clicked, this, [this] { setSplit(true); });
    v->addWidget(m_header);
    v->addWidget(createFindBar());

    m_stack = new QStackedWidget;
    m_unified = new UnifiedDiffView;
    m_splitView = new SplitDiffView;
    auto *msgPage = new QWidget;
    msgPage->setObjectName(QStringLiteral("diffPage"));
    msgPage->setAttribute(Qt::WA_StyledBackground);
    auto *mv = new QVBoxLayout(msgPage);
    mv->setContentsMargins(40, 20, 40, 20);
    m_message = new QLabel;
    m_message->setObjectName(QStringLiteral("diffMessage"));
    m_message->setAlignment(Qt::AlignCenter);
    m_message->setWordWrap(true);
    m_message->setTextInteractionFlags(Qt::TextSelectableByMouse);
    mv->addWidget(m_message);
    m_stack->addWidget(m_unified);
    m_stack->addWidget(m_splitView);
    // Scrolls instead of growing: git errors and paths can be longer than the screen, and the label's
    // minimum size would otherwise push the window's own buttons off the screen.
    auto *msgScroll = new QScrollArea;
    msgScroll->setFrameShape(QFrame::NoFrame);
    msgScroll->setWidgetResizable(true);
    msgScroll->setWidget(msgPage);
    m_stack->addWidget(msgScroll);
    m_image = new ImageDiffView;
    m_stack->addWidget(m_image);
    v->addWidget(m_stack, 1);

    auto clicked = [this](int line) { toggleLine(line); };
    m_unified->onLineClicked = clicked;
    m_splitView->onLineClicked = clicked;
    m_unified->excluded = &m_excludedLines;
    m_splitView->excluded = &m_excludedLines;
    auto discard = [this](const QList<int> &lines, bool hunk) { requestDiscard(lines, hunk); };
    m_unified->onDiscard = discard;
    m_splitView->onDiscard = discard;
    m_unified->setWrap(wrapLines());
    m_splitView->setWrap(wrapLines());

    setMessage(QString());
}

void DiffView::setLineSelectable(bool on)
{
    if (on == m_selectable)
        return;
    m_selectable = on;
    m_unified->selectable = on;
    m_splitView->selectable = on;
    m_unified->updateGutterCursor();
    updateStats();
    repaintViews();
}

void DiffView::setDiscardable(bool on)
{
    m_unified->discardable = on;
    m_splitView->discardable = on;
}

bool DiffView::ignoreWhitespace()
{
    return QSettings().value(QStringLiteral("diffIgnoreWhitespace"), false).toBool();
}

bool DiffView::wrapLines()
{
    return QSettings().value(QStringLiteral("diffWrapLines"), false).toBool();
}

void DiffView::setWrapLines(bool on)
{
    if (on == wrapLines())
        return;
    QSettings().setValue(QStringLiteral("diffWrapLines"), on);
    const QWidgetList all = QApplication::allWidgets();
    for (QWidget *w : all)
        if (auto *view = qobject_cast<DiffView *>(w)) {
            view->m_unified->setWrap(on);
            view->m_splitView->setWrap(on);
            emit view->wrapChanged(on);
        }
}

bool DiffView::syntaxColours()
{
    return QSettings().value(QStringLiteral("diffSyntax"), true).toBool();
}

void DiffView::setSyntaxColours(bool on)
{
    if (on == syntaxColours())
        return;
    QSettings().setValue(QStringLiteral("diffSyntax"), on);
    const QWidgetList all = QApplication::allWidgets();
    for (QWidget *w : all)
        if (auto *view = qobject_cast<DiffView *>(w); view && view->m_hasDiff)
            view->showCurrent(true);
}

QWidget *DiffView::createFindBar()
{
    m_findBar = new QWidget;
    m_findBar->setObjectName(QStringLiteral("diffFindBar"));
    m_findBar->setAttribute(Qt::WA_StyledBackground);
    auto *h = new QHBoxLayout(m_findBar);
    h->setContentsMargins(10, 4, 10, 4);
    h->setSpacing(4);
    m_findEdit = new QLineEdit;
    m_findEdit->setPlaceholderText(tr("Find in this diff"));
    m_findEdit->setAccessibleName(m_findEdit->placeholderText());
    m_findEdit->setMinimumWidth(80);
    m_findEdit->setMaximumWidth(360);
    h->addWidget(m_findEdit, 1);
    m_findCount = new QLabel;
    m_findCount->setObjectName(QStringLiteral("sectionLabel"));
    h->addWidget(m_findCount);
    h->addStretch();
    auto button = [h](const QString &text, const QString &tip) {
        auto *b = new QToolButton;
        b->setObjectName(QStringLiteral("flatTool"));
        b->setText(text);
        b->setToolTip(tip);
        b->setAccessibleName(tip);
        b->setCursor(Qt::PointingHandCursor);
        b->setFocusPolicy(Qt::NoFocus);
        h->addWidget(b);
        return b;
    };
    m_findCase = button(QStringLiteral("Aa"), tr("Match case"));
    m_findCase->setCheckable(true);
    connect(m_findCase, &QToolButton::toggled, this, [this] {
        updateSearch();
        findStep(true);
    });
    connect(button(QStringLiteral("↑"), tr("Previous match (Shift+Enter)")), &QToolButton::clicked, this, [this] { findStep(false); });
    connect(button(QStringLiteral("↓"), tr("Next match (Enter)")), &QToolButton::clicked, this, [this] { findStep(true); });
    connect(button(QStringLiteral("✕"), tr("Close (Esc)")), &QToolButton::clicked, this, &DiffView::closeFind);
    connect(m_findEdit, &QLineEdit::textChanged, this, [this] {
        updateSearch();
        findStep(true); // from the top of what is on screen
    });
    m_findBar->hide();
    return m_findBar;
}

void DiffView::openFind()
{
    if (!m_hasDiff)
        return;
    const QString selected = m_split ? QString() : m_unified->textCursor().selectedText();
    m_findBar->show();
    if (!selected.isEmpty() && !selected.contains(QChar::ParagraphSeparator))
        m_findEdit->setText(selected);
    m_findEdit->setFocus();
    m_findEdit->selectAll();
    updateSearch();
    findStep(true);
}

void DiffView::closeFind()
{
    const bool hadFocus = m_findEdit->hasFocus();
    m_findBar->hide();
    updateSearch();
    if (hadFocus)
        m_stack->currentWidget()->setFocus();
}

void DiffView::find()
{
    if (m_findBar->isHidden() || m_findEdit->text().isEmpty())
        openFind();
    else
        findStep(true);
}

void DiffView::findStep(bool forward)
{
    if (!m_hasDiff || m_findBar->isHidden())
        return;
    if (m_split)
        m_splitView->stepSearch(forward);
    else
        m_unified->stepSearch(forward);
    updateFindCount();
}

// Lists the matches again, after the text searched for or the diff has changed.
void DiffView::updateSearch()
{
    const QString text = m_findBar->isHidden() ? QString() : m_findEdit->text();
    const Qt::CaseSensitivity cs = m_findCase->isChecked() ? Qt::CaseSensitive : Qt::CaseInsensitive;
    if (m_split)
        m_splitView->setSearch(text, cs);
    else
        m_unified->setSearch(text, cs);
    updateFindCount();
}

void DiffView::updateFindCount()
{
    const DiffSearch &s = m_split ? m_splitView->search() : m_unified->search();
    const int n = int(s.matches.size());
    const QString total = n >= DiffSearch::kMaxMatches ? QStringLiteral("%1+").arg(n) : QString::number(n);
    m_findCount->setText(!m_hasDiff || s.text.isEmpty() ? QString()
                         : n == 0                       ? tr("No matches")
                         : s.current >= 0               ? tr("%1 of %2").arg(s.current + 1).arg(total)
                         : n == 1                       ? tr("1 match")
                                                        : tr("%1 matches").arg(total));
}

// The window has its own Ctrl+F (find a commit): inside the diff, the key belongs to the diff.
bool DiffView::event(QEvent *e)
{
    if (e->type() == QEvent::ShortcutOverride && m_hasDiff) {
        auto *k = static_cast<QKeyEvent *>(e);
        if (k->matches(QKeySequence::Find) || k->key() == Qt::Key_F3) {
            e->accept();
            return true;
        }
    }
    return QWidget::event(e);
}

void DiffView::keyPressEvent(QKeyEvent *e)
{
    const bool open = !m_findBar->isHidden();
    const bool enter = e->key() == Qt::Key_Return || e->key() == Qt::Key_Enter;
    if (m_hasDiff && e->matches(QKeySequence::Find))
        openFind();
    else if (m_hasDiff && e->key() == Qt::Key_F3 && !(e->modifiers() & Qt::ShiftModifier))
        find();
    else if (open && (e->key() == Qt::Key_F3 || (enter && m_findEdit->hasFocus())))
        findStep(!(e->modifiers() & Qt::ShiftModifier));
    else if (open && enter)
        e->ignore();
    else if (open && e->key() == Qt::Key_Escape)
        closeFind();
    else
        QWidget::keyPressEvent(e);
}

int DiffView::contextLines()
{
    return qMax(0, QSettings().value(QStringLiteral("diffContext"), 3).toInt());
}

QStringList DiffView::gitDiffOptions()
{
    const int n = contextLines();
    QStringList o{QStringLiteral("-U%1").arg(n == 0 ? 1000000 : n)};
    if (ignoreWhitespace())
        o << QStringLiteral("-w");
    return o;
}

bool DiffView::isChangeLine(int i) const
{
    if (i < 0 || i >= m_lines.size())
        return false;
    const QString &t = m_lines[i];
    if (!(t.startsWith(QLatin1Char('+')) || t.startsWith(QLatin1Char('-'))) || t.startsWith(QLatin1String("+++ "))
        || t.startsWith(QLatin1String("--- ")))
        return false;
    for (int k = i - 1; k >= 0; --k) { // inside a hunk, not in a file header
        if (m_lines[k].startsWith(QLatin1String("@@")))
            return true;
        if (m_lines[k].startsWith(QLatin1String("diff ")))
            return false;
    }
    return false;
}

void DiffView::requestDiscard(const QList<int> &lines, bool wholeHunk)
{
    QSet<int> chosen;
    for (int i : lines) {
        if (!wholeHunk) {
            if (isChangeLine(i))
                chosen.insert(i);
            continue;
        }
        int start = i;
        while (start >= 0 && !m_lines[start].startsWith(QLatin1String("@@")))
            --start;
        if (start < 0) {
            start = i; // on the hunk header itself or before the first hunk: take the next one
            while (start < m_lines.size() && !m_lines[start].startsWith(QLatin1String("@@")))
                ++start;
        }
        for (int k = start + 1; k < m_lines.size() && !m_lines[k].startsWith(QLatin1String("@@"))
                                && !m_lines[k].startsWith(QLatin1String("diff ")); ++k)
            if (isChangeLine(k))
                chosen.insert(k);
    }
    if (!chosen.isEmpty())
        emit discardLinesRequested(chosen);
}

void DiffView::setExcludedLines(const QSet<int> &lines)
{
    if (lines == m_excludedLines)
        return;
    m_excludedLines = lines;
    repaintViews();
}

void DiffView::repaintViews()
{
    m_unified->updateGutterCursor();
    m_splitView->viewport()->update();
}

void DiffView::toggleLine(int line)
{
    if (!m_selectable || line < 0 || line >= m_lines.size())
        return;
    auto isChange = [this](int i) {
        const QString &t = m_lines[i];
        return (t.startsWith(QLatin1Char('+')) || t.startsWith(QLatin1Char('-'))) && !t.startsWith(QLatin1String("+++ "))
               && !t.startsWith(QLatin1String("--- "));
    };
    QList<int> targets;
    if (m_lines[line].startsWith(QLatin1String("@@"))) {
        for (int i = line + 1; i < m_lines.size() && !m_lines[i].startsWith(QLatin1String("@@")) && !isFileHeader(m_lines[i]); ++i)
            if (isChange(i))
                targets << i;
    } else if (isChange(line)) {
        targets << line;
    }
    if (targets.isEmpty())
        return;
    // A hunk click includes the whole hunk if any of it was left out, otherwise leaves it all out.
    bool anyOut = false;
    for (int i : std::as_const(targets))
        anyOut = anyOut || m_excludedLines.contains(i);
    for (int i : std::as_const(targets)) {
        if (anyOut)
            m_excludedLines.remove(i);
        else
            m_excludedLines.insert(i);
    }
    repaintViews();
    emit excludedLinesChanged(m_excludedLines);
}

void DiffView::setImages(const ImageVersion &before, const ImageVersion &after)
{
    setMessage(QString());
    m_unifiedBtn->hide(); // no text to lay out
    m_splitBtn->hide();
    m_optionsBtn->hide();
    m_findBtn->hide();
    m_findBar->hide();
    QString html;
    if (before.present && after.present && before.bytes > 0 && after.bytes > 0) {
        const qint64 d = after.bytes - before.bytes;
        html = tr("Image") + QStringLiteral("&nbsp;&nbsp;<span style='color:%1'>%2</span>")
                                 .arg(orFallback(Theme::colors().muted, QColor(Qt::gray)).name(),
                                      (d >= 0 ? QStringLiteral("+") : QStringLiteral("&minus;"))
                                          + QLocale().formattedDataSize(qAbs(d)));
    } else {
        html = tr("Image");
    }
    m_stats->setText(html);
    m_image->setImages(before, after);
    m_stack->setCurrentWidget(m_image);
}

void DiffView::setMessage(const QString &message)
{
    m_unifiedBtn->show();
    m_splitBtn->show();
    m_optionsBtn->show();
    m_image->clear();
    m_text.clear();
    m_lines.clear();
    m_hasDiff = false;
    m_findBtn->show();
    m_findBtn->setEnabled(false);
    m_unified->clearDiff();
    m_splitView->clearDiff();
    updateFindCount();
    m_added = m_removed = 0;
    m_stats->clear();
    m_message->setText(message);
    m_stack->setCurrentIndex(2);
}

void DiffView::setDiff(QString text, bool keepScroll)
{
    text.replace(QStringLiteral("\r\n"), QStringLiteral("\n"));
    while (text.endsWith(QLatin1Char('\n')))
        text.chop(1); // no phantom numbered line at the end
    if (m_hasDiff && text == m_text)
        return; // unchanged: avoid flicker and keep the scroll position
    m_text = text;
    m_lines = text.size() > kMaxDiffChars ? QStringList() : text.split(QLatin1Char('\n'));
    m_hasDiff = true;
    m_findBtn->show();
    m_findBtn->setEnabled(true);
    m_unifiedBtn->show();
    m_splitBtn->show();
    m_optionsBtn->show();
    m_image->clear();
    showCurrent(keepScroll);
}

void DiffView::setSplit(bool split)
{
    m_unifiedBtn->setChecked(!split);
    m_splitBtn->setChecked(split);
    if (split == m_split)
        return;
    m_split = split;
    if (m_hasDiff)
        showCurrent(false);
    emit splitChanged(split);
}

void DiffView::showCurrent(bool keepScroll)
{
    QString text = m_text;
    if (text.size() > kMaxDiffChars)
        text = text.left(kMaxDiffChars) + tr("\n\n… diff truncated (too large to display) …");

    // Count changed lines for the header.
    m_added = m_removed = 0;
    bool inHunk = false;
    for (QStringView line : QStringView(text).split(QLatin1Char('\n'))) {
        if (line.startsWith(QLatin1String("diff ")))
            inHunk = false;
        else if (line.startsWith(QLatin1String("@@")))
            inHunk = true;
        else if (inHunk && line.startsWith(QLatin1Char('+')))
            ++m_added;
        else if (inHunk && line.startsWith(QLatin1Char('-')))
            ++m_removed;
    }
    updateStats();

    QStringList lines = text.split(QLatin1Char('\n'));
    QVector<int> titles;
    const QVector<DiffLineRole> roles = displayRoles(lines, &titles);
    const QVector<LineSyntax> syntax = syntaxColours() ? syntaxOf(lines, titles) : QVector<LineSyntax>();

    // Only the visible renderer holds the diff; the other one is emptied to save memory.
    if (m_split) {
        m_unified->clearDiff();
        m_splitView->setDiff(lines, roles, syntax, keepScroll);
        m_stack->setCurrentWidget(m_splitView);
    } else {
        m_splitView->clearDiff();
        m_unified->setDiff(lines, roles, syntax, keepScroll);
        m_stack->setCurrentWidget(m_unified);
    }
    updateSearch();
}

void DiffView::changeEvent(QEvent *e)
{
    // Stats colours come from the theme.
    if ((e->type() == QEvent::PaletteChange || e->type() == QEvent::ApplicationPaletteChange) && m_hasDiff)
        updateStats();
    QWidget::changeEvent(e);
}

void DiffView::updateStats()
{
    const ThemeColors &c = Theme::colors();
    QString html;
    if (m_added || m_removed)
        html = QStringLiteral("<span style='color:%1;font-weight:600'>+%2</span>&nbsp;&nbsp;"
                              "<span style='color:%3;font-weight:600'>&minus;%4</span>")
                   .arg(orFallback(c.success, QColor(46, 160, 67)).name())
                   .arg(m_added)
                   .arg(orFallback(c.danger, QColor(248, 81, 73)).name())
                   .arg(m_removed);
    if (m_selectable && m_hasDiff)
        html += QStringLiteral("&nbsp;&nbsp;&nbsp;<span style='color:%1'>%2</span>")
                    .arg(orFallback(c.muted, QColor(Qt::gray)).name(),
                         tr("Click a line number (or a hunk header) to leave it out of the commit"));
    m_stats->setText(html);
}
