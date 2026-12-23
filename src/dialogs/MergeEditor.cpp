#include "dialogs/MergeEditor.h"

#include "diff/CodePane.h"
#include "ui/Theme.h"

#include <QCloseEvent>
#include <QHBoxLayout>
#include <QLabel>
#include <QMessageBox>
#include <QPainter>
#include <QPushButton>
#include <QScrollBar>
#include <QSplitter>
#include <QStringDecoder>
#include <QTextBlock>
#include <QVBoxLayout>

// ───────────────────────────── text ─────────────────────────────

namespace Merge {

bool decode(const QByteArray &data, Text *out, QString *whyNot)
{
    if (data.contains('\0')) {
        *whyNot = QObject::tr("it is a binary file");
        return false;
    }
    if (data.startsWith("version https://git-lfs.github.com/spec/")) {
        *whyNot = QObject::tr("it is stored with Git LFS");
        return false;
    }
    Text t;
    t.bom = data.startsWith("\xEF\xBB\xBF");
    QStringDecoder utf8(QStringDecoder::Utf8, QStringDecoder::Flag::Stateless);
    t.text = utf8.decode(t.bom ? QByteArrayView(data).sliced(3) : QByteArrayView(data));
    if (utf8.hasError()) {
        *whyNot = QObject::tr("it is not UTF-8 text");
        return false;
    }
    const qsizetype pairs = data.count("\r\n");
    if (pairs != data.count('\r') || (pairs > 0 && pairs != data.count('\n'))) {
        *whyNot = QObject::tr("it mixes different line ends");
        return false;
    }
    // The text editor would take these for line ends or drop them.
    for (const char16_t c : {u'\u2028', u'\u2029', u'\uFDD0', u'\uFDD1'})
        if (t.text.contains(QChar(c))) {
            *whyNot = QObject::tr("it contains special line separators");
            return false;
        }
    t.crlf = pairs > 0;
    t.text.replace(QLatin1String("\r\n"), QLatin1String("\n"));
    t.finalNewline = t.text.endsWith(QLatin1Char('\n'));
    *out = t;
    return true;
}

QByteArray encode(const QStringList &lines, const Text &like, bool crlf)
{
    const QString eol = crlf ? QStringLiteral("\r\n") : QStringLiteral("\n");
    QString text = lines.join(eol);
    if (!lines.isEmpty() && like.finalNewline)
        text += eol;
    return (like.bom ? QByteArray("\xEF\xBB\xBF") : QByteArray()) + text.toUtf8();
}

int markerSize(const QStringList &texts)
{
    int size = 40;
    auto used = [&texts](const QString &marker) {
        for (const QString &t : texts)
            if (t.contains(marker))
                return true;
        return false;
    };
    while (used(QString(size, QLatin1Char('='))) || used(QString(size, QLatin1Char('<'))) || used(QString(size, QLatin1Char('>')))
           || used(QString(size, QLatin1Char('|'))))
        size *= 2;
    return size;
}

QVector<MergeChunk> parse(const QString &merged, int size)
{
    const QString mine(size, QLatin1Char('<')), base(size, QLatin1Char('|')), theirs(size, QLatin1Char('=')), end(size, QLatin1Char('>'));
    QVector<MergeChunk> chunks;
    QStringList lines = merged.split(QLatin1Char('\n'));
    if (!lines.isEmpty() && lines.last().isEmpty())
        lines.removeLast();
    enum { Common, Mine, Base, Theirs } state = Common;
    MergeChunk c;
    for (const QString &l : std::as_const(lines)) {
        if (state == Common && l.startsWith(mine)) {
            if (!c.lines.isEmpty())
                chunks << c;
            c = MergeChunk();
            c.conflict = true;
            state = Mine;
        } else if (state == Mine && l.startsWith(base)) {
            state = Base;
        } else if ((state == Base || state == Mine) && l.startsWith(theirs)) {
            state = Theirs;
        } else if (state == Theirs && l.startsWith(end)) {
            chunks << c;
            c = MergeChunk();
            state = Common;
        } else {
            (state == Common ? c.lines : state == Mine ? c.mine : state == Base ? c.base : c.theirs) << l;
        }
    }
    if (!c.lines.isEmpty())
        chunks << c;
    return chunks;
}

} // namespace Merge

// ───────────────────────────── editor ─────────────────────────────

MergeEditor::MergeEditor(const QString &path, const QString &mineTitle, const QString &theirsTitle, const QVector<MergeChunk> &chunks,
                         QWidget *parent)
    : QDialog(parent, Qt::Dialog | Qt::WindowMaximizeButtonHint | Qt::WindowCloseButtonHint)
    , m_mine(new CodePane)
    , m_result(new CodePane)
    , m_theirs(new CodePane)
    , m_state(new QLabel)
    , m_save(new QPushButton(tr("Save and mark as resolved")))
{
    setObjectName(QStringLiteral("mergeEditor"));
    setWindowTitle(tr("Merge %1").arg(path));
    resize(1240, 760);

    // The three texts. Side panes: the merged parts plus that side of each conflict.
    QStringList mine, theirs, result;
    struct Span
    {
        int first, last;
    };
    QVector<Span> spans;
    for (const MergeChunk &c : chunks) {
        if (!c.conflict) {
            mine += c.lines;
            theirs += c.lines;
            result += c.lines;
            continue;
        }
        Conflict conflict;
        conflict.chunk = c;
        conflict.mine = {int(mine.size()), int(c.mine.size())};
        conflict.theirs = {int(theirs.size()), int(c.theirs.size())};
        mine += c.mine;
        theirs += c.theirs;
        // Starts as the version before both changes; an empty one still takes a line, to have something to show.
        const QStringList initial = c.base.isEmpty() ? QStringList{QString()} : c.base;
        conflict.initial = initial.join(QLatin1Char('\n'));
        spans.append({int(result.size()), int(result.size() + initial.size()) - 1});
        result += initial;
        m_conflicts << conflict;
    }
    m_mine->setPlainText(mine.join(QLatin1Char('\n')));
    m_theirs->setPlainText(theirs.join(QLatin1Char('\n')));
    m_result->setPlainText(result.join(QLatin1Char('\n')));
    for (int i = 0; i < m_conflicts.size(); ++i) {
        Conflict &c = m_conflicts[i];
        c.start = QTextCursor(m_result->document()->findBlockByNumber(spans[i].first));
        c.start.setKeepPositionOnInsert(true);
        c.end = QTextCursor(m_result->document()->findBlockByNumber(spans[i].last));
        c.end.movePosition(QTextCursor::EndOfBlock);
    }

    auto *v = new QVBoxLayout(this);
    v->setContentsMargins(0, 0, 0, 0);
    v->setSpacing(0);
    auto *bar = new QHBoxLayout;
    bar->setContentsMargins(14, 10, 14, 10);
    bar->setSpacing(8);
    auto button = [&](const QString &text, const QString &tip, auto slot) {
        auto *b = new QPushButton(text);
        b->setToolTip(tip);
        b->setAutoDefault(false);
        connect(b, &QPushButton::clicked, this, slot);
        bar->addWidget(b);
        return b;
    };
    QPushButton *previous = button(tr("Previous"), tr("Go to the previous conflict"), [this] { goTo(m_current - 1); });
    QPushButton *next = button(tr("Next"), tr("Go to the next conflict"), [this] { goTo(m_current + 1); });
    previous->setEnabled(m_conflicts.size() > 1);
    next->setEnabled(m_conflicts.size() > 1);
    bar->addWidget(m_state);
    bar->addStretch(1);
    m_choiceButtons << button(tr("Use left"), mineTitle, [this] { choose(m_current, Mine); })
                    << button(tr("Use right"), theirsTitle, [this] { choose(m_current, Theirs); })
                    << button(tr("Use both"), tr("The left version, then the right one"), [this] { choose(m_current, Both); })
                    << button(tr("Use neither"), tr("Keep the text as it was before both changes"), [this] { choose(m_current, Base); });
    v->addLayout(bar);

    auto *split = new QSplitter;
    split->setChildrenCollapsible(false);
    auto column = [&](const QString &title, CodePane *pane) {
        auto *w = new QWidget;
        auto *cv = new QVBoxLayout(w);
        cv->setContentsMargins(0, 0, 0, 0);
        cv->setSpacing(0);
        auto *l = new QLabel(title);
        l->setObjectName(QStringLiteral("sectionLabel"));
        l->setTextFormat(Qt::PlainText);
        l->setContentsMargins(12, 6, 12, 6);
        l->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
        l->setToolTip(title);
        cv->addWidget(l);
        cv->addWidget(pane, 1);
        split->addWidget(w);
    };
    column(mineTitle, m_mine);
    column(tr("Result (you can edit it)"), m_result);
    column(theirsTitle, m_theirs);
    split->setSizes({400, 440, 400});
    v->addWidget(split, 1);

    auto *bottom = new QHBoxLayout;
    bottom->setContentsMargins(14, 10, 14, 10);
    bottom->setSpacing(8);
    auto *hint = new QLabel(tr("Changes that do not conflict are already merged."));
    hint->setObjectName(QStringLiteral("sectionLabel"));
    bottom->addWidget(hint);
    bottom->addStretch(1);
    auto *cancel = new QPushButton(tr("Cancel"));
    cancel->setAutoDefault(false);
    connect(cancel, &QPushButton::clicked, this, &MergeEditor::reject);
    bottom->addWidget(cancel);
    m_save->setObjectName(QStringLiteral("primary"));
    m_save->setAutoDefault(false);
    connect(m_save, &QPushButton::clicked, this, [this] {
        if (unresolvedCount() == 0 && onSave && onSave(resultLines()))
            accept();
    });
    bottom->addWidget(m_save);
    v->addLayout(bottom);

    m_mine->setReadOnly(true);
    m_theirs->setReadOnly(true);
    setUpPane(m_mine, QStringLiteral("\u00BB"), Mine);
    setUpPane(m_result, QString(), Base);
    setUpPane(m_theirs, QStringLiteral("\u00AB"), Theirs);
    connect(m_result->document(), &QTextDocument::contentsChanged, this, [this] {
        if (!m_changing)
            updateState();
    });
    goTo(0);
    updateState();
}

void MergeEditor::setUpPane(CodePane *pane, const QString &arrow, Choice choice)
{
    pane->gutterWidth = [pane, arrow] {
        const QFontMetrics fm(pane->font());
        return fm.horizontalAdvance(QString::number(pane->blockCount())) + 16 + (arrow.isEmpty() ? 0 : 22);
    };
    pane->paintGutterRow = [this, pane, arrow](QPainter &p, int line, const QRect &row) {
        const ThemeColors &c = Theme::colors();
        p.setPen(c.muted);
        p.drawText(row.adjusted(0, 0, arrow.isEmpty() ? -7 : -27, 0), Qt::AlignRight | Qt::AlignVCenter, QString::number(line + 1));
        if (arrow.isEmpty())
            return;
        const int i = conflictAtLine(pane, line);
        int first = 0, last = 0;
        if (i < 0)
            return;
        rangeIn(pane, m_conflicts[i], &first, &last);
        if (line != first)
            return;
        p.setPen(c.accent);
        p.drawText(QRect(row.right() - 22, row.top(), 20, row.height()), Qt::AlignCenter, arrow);
    };
    pane->gutterToolTip = [this, pane, arrow](int line) {
        return !arrow.isEmpty() && conflictAtLine(pane, line) >= 0 ? tr("Click to use this version") : QString();
    };
    pane->onGutterClicked = [this, pane, arrow, choice](int line, const QPoint &) {
        const int i = conflictAtLine(pane, line);
        if (i < 0)
            return;
        m_current = i;
        if (!arrow.isEmpty())
            choose(i, choice);
        else
            updateState();
    };
    pane->rowColor = [this, pane](int line) {
        const int i = conflictAtLine(pane, line);
        if (i < 0)
            return QColor();
        const ThemeColors &c = Theme::colors();
        QColor bg = isResolved(i) ? c.success : c.danger;
        bg.setAlpha(i == m_current ? 64 : 30);
        return bg;
    };
    // A click in a conflict makes it the current one.
    connect(pane, &QPlainTextEdit::cursorPositionChanged, this, [this, pane] {
        if (m_changing)
            return;
        if (const int i = conflictAtLine(pane, pane->textCursor().blockNumber()); i >= 0 && i != m_current) {
            m_current = i;
            updateState();
        }
    });
    connect(pane->verticalScrollBar(), &QScrollBar::valueChanged, this, [this, pane] { syncFrom(pane); });
    connect(pane, &QPlainTextEdit::blockCountChanged, pane, &CodePane::updateGutter);
}

// Lines of a conflict in a pane. A side without lines there gives last < first.
void MergeEditor::rangeIn(const CodePane *pane, const Conflict &c, int *first, int *last) const
{
    if (pane == m_result) {
        *first = c.start.blockNumber();
        *last = c.end.blockNumber();
        return;
    }
    const Range &r = pane == m_mine ? c.mine : c.theirs;
    *first = r.start;
    *last = r.start + r.count - 1;
}

int MergeEditor::conflictAtLine(const CodePane *pane, int line) const
{
    // The conflicts are in order: binary search for the last one that starts at or above the line.
    int lo = 0, hi = int(m_conflicts.size());
    int first = 0, last = 0;
    while (lo < hi) {
        const int mid = (lo + hi) / 2;
        rangeIn(pane, m_conflicts[mid], &first, &last);
        if (first <= line)
            lo = mid + 1;
        else
            hi = mid;
    }
    for (int i = lo - 1; i >= 0; --i) {
        rangeIn(pane, m_conflicts[i], &first, &last);
        if (line >= first && line <= last)
            return i;
        if (first < line)
            break;
    }
    return -1;
}

// Shows the same place in the other panes: lines are counted from the nearest conflict above.
void MergeEditor::syncFrom(CodePane *pane)
{
    if (m_syncing || m_changing)
        return;
    m_syncing = true;
    const int top = pane->topLine();
    int anchor = -1, first = 0, last = -1;
    for (int i = 0; i < m_conflicts.size(); ++i) {
        int f = 0, l = 0;
        rangeIn(pane, m_conflicts[i], &f, &l);
        if (f > top)
            break;
        anchor = i;
        first = f;
        last = l;
    }
    for (CodePane *other : {m_mine, m_result, m_theirs}) {
        if (other == pane)
            continue;
        int target = top;
        if (anchor >= 0) {
            int f = 0, l = 0;
            rangeIn(other, m_conflicts[anchor], &f, &l);
            target = top > last ? l + (top - last) : qMin(f + (top - first), qMax(f, l));
        }
        other->setTopLine(target);
    }
    m_syncing = false;
}

QString MergeEditor::resultText(const Conflict &c) const
{
    QTextCursor all(c.start);
    all.setKeepPositionOnInsert(false);
    all.setPosition(c.start.position());
    all.setPosition(c.end.position(), QTextCursor::KeepAnchor);
    return all.selectedText().replace(QChar::ParagraphSeparator, QLatin1Char('\n'));
}

bool MergeEditor::isResolved(int conflict) const
{
    const Conflict &c = m_conflicts[conflict];
    return c.keepInitial || resultText(c) != c.initial;
}

int MergeEditor::unresolvedCount() const
{
    int n = 0;
    for (int i = 0; i < m_conflicts.size(); ++i)
        n += isResolved(i) ? 0 : 1;
    return n;
}

void MergeEditor::choose(int conflict, Choice choice)
{
    if (conflict < 0 || conflict >= m_conflicts.size())
        return;
    Conflict &c = m_conflicts[conflict];
    const QStringList lines = choice == Mine ? c.chunk.mine : choice == Theirs ? c.chunk.theirs : choice == Both ? c.chunk.mine + c.chunk.theirs : c.chunk.base;
    m_changing = true;
    QTextCursor edit(m_result->document());
    edit.setPosition(c.start.position());
    edit.setPosition(c.end.position(), QTextCursor::KeepAnchor);
    edit.insertText(lines.join(QLatin1Char('\n')));
    c.keepInitial = lines.join(QLatin1Char('\n')) == c.initial;
    c.blankLine = lines.size() == 1 && lines.first().isEmpty();
    m_changing = false;
    m_current = conflict;
    // On to the next open conflict, so that a file can be settled click by click.
    for (int step = 1; step < m_conflicts.size(); ++step) {
        const int i = int((conflict + step) % m_conflicts.size());
        if (!isResolved(i)) {
            goTo(i);
            return;
        }
    }
    updateState();
}

void MergeEditor::goTo(int conflict)
{
    if (m_conflicts.isEmpty())
        return;
    const int n = int(m_conflicts.size());
    m_current = (conflict % n + n) % n;
    int first = 0, last = 0;
    rangeIn(m_result, m_conflicts[m_current], &first, &last);
    m_changing = true;
    m_result->goToLine(first);
    m_changing = false;
    syncFrom(m_result);
    updateState();
}

void MergeEditor::updateState()
{
    // An undone choice must not count: "use neither" only holds while the text is still there.
    for (Conflict &c : m_conflicts)
        if (c.keepInitial && resultText(c) != c.initial)
            c.keepInitial = false;
    const int left = unresolvedCount();
    m_state->setText(m_conflicts.isEmpty() ? tr("No conflicts")
                     : left == 0           ? tr("Conflict %1 of %2 — all settled").arg(m_current + 1).arg(m_conflicts.size())
                                           : tr("Conflict %1 of %2 — %3 left").arg(m_current + 1).arg(m_conflicts.size()).arg(left));
    m_save->setEnabled(left == 0);
    for (QPushButton *b : std::as_const(m_choiceButtons))
        b->setEnabled(!m_conflicts.isEmpty());
    for (CodePane *p : {m_mine, m_result, m_theirs})
        p->updateGutter();
}

QStringList MergeEditor::resultLines() const
{
    // A conflict settled with nothing still shows an empty line, which is not part of the file.
    QSet<int> placeholders;
    for (const Conflict &c : m_conflicts)
        if (!c.blankLine && resultText(c).isEmpty() && c.start.block().length() == 1)
            placeholders.insert(c.start.blockNumber());
    QStringList lines;
    for (QTextBlock b = m_result->document()->firstBlock(); b.isValid(); b = b.next())
        if (!placeholders.contains(b.blockNumber()))
            lines << b.text();
    if (!lines.isEmpty() && lines.last().isEmpty() && m_result->blockCount() == 1)
        lines.clear(); // an empty document still has one block
    return lines;
}

bool MergeEditor::confirmDiscard()
{
    if (m_conflicts.isEmpty() || !m_result->document()->isModified())
        return true;
    return QMessageBox::question(this, tr("Merge"), tr("Close without saving the merge?"), QMessageBox::Yes | QMessageBox::No, QMessageBox::No)
           == QMessageBox::Yes;
}

void MergeEditor::reject()
{
    if (confirmDiscard())
        QDialog::reject();
}

void MergeEditor::closeEvent(QCloseEvent *e)
{
    e->ignore();
    reject(); // hides the window when confirmed
}
