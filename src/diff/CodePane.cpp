#include "diff/CodePane.h"

#include "diff/DiffView.h"
#include "ui/Theme.h"

#include <QHelpEvent>
#include <QMouseEvent>
#include <QPainter>
#include <QScrollBar>
#include <QTextBlock>
#include <QToolTip>

namespace {
class PaneGutter : public QWidget
{
public:
    explicit PaneGutter(CodePane *pane)
        : QWidget(pane)
        , m_pane(pane)
    {
    }

protected:
    void paintEvent(QPaintEvent *e) override { m_pane->paintGutter(e); }
    void mousePressEvent(QMouseEvent *e) override
    {
        if (e->button() == Qt::LeftButton)
            m_pane->gutterPressed(e->position().toPoint(), e->globalPosition().toPoint());
    }
    bool event(QEvent *e) override
    {
        if (e->type() == QEvent::ToolTip) {
            auto *h = static_cast<QHelpEvent *>(e);
            QToolTip::showText(h->globalPos(), m_pane->gutterTipAt(h->pos().y()), this);
            return true;
        }
        return QWidget::event(e);
    }

private:
    CodePane *m_pane;
};
} // namespace

CodePane::CodePane(QWidget *parent)
    : QPlainTextEdit(parent)
{
    setLineWrapMode(QPlainTextEdit::NoWrap);
    setFrameShape(QFrame::NoFrame);
    setFont(diffFont());
    setTabStopDistance(QFontMetricsF(font()).horizontalAdvance(QLatin1Char(' ')) * 4);
    m_gutter = new PaneGutter(this);
    connect(this, &QPlainTextEdit::updateRequest, this, [this](const QRect &r, int dy) {
        if (dy)
            m_gutter->scroll(0, dy);
        else
            m_gutter->update(0, r.y(), m_gutter->width(), r.height());
    });
}

void CodePane::updateGutter()
{
    const int w = gutterWidth ? gutterWidth() : 0;
    setViewportMargins(w, 0, 0, 0);
    const QRect r = contentsRect();
    m_gutter->setGeometry(r.left(), r.top(), w, r.height());
    m_gutter->update();
    viewport()->update();
}

void CodePane::resizeEvent(QResizeEvent *e)
{
    QPlainTextEdit::resizeEvent(e);
    updateGutter();
}

void CodePane::setTopLine(int line)
{
    verticalScrollBar()->setValue(line); // without wrapping the scroll bar counts lines
}

void CodePane::goToLine(int line)
{
    const QTextBlock b = document()->findBlockByNumber(qBound(0, line, blockCount() - 1));
    setTextCursor(QTextCursor(b));
    centerCursor();
}

int CodePane::lineAt(int y) const
{
    const QPointF off = contentOffset();
    for (QTextBlock b = firstVisibleBlock(); b.isValid(); b = b.next()) {
        const QRectF r = blockBoundingGeometry(b).translated(off);
        if (y < r.bottom())
            return y >= r.top() ? b.blockNumber() : -1;
    }
    return -1;
}

void CodePane::gutterPressed(const QPoint &pos, const QPoint &globalPos)
{
    if (const int line = lineAt(pos.y()); line >= 0 && onGutterClicked)
        onGutterClicked(line, globalPos);
}

QString CodePane::gutterTipAt(int y) const
{
    const int line = lineAt(y);
    return line >= 0 && gutterToolTip ? gutterToolTip(line) : QString();
}

void CodePane::paintGutter(QPaintEvent *e)
{
    QPainter p(m_gutter);
    const ThemeColors &c = Theme::colors();
    p.fillRect(e->rect(), c.panel);
    p.setFont(font());
    const QPointF off = contentOffset();
    const qreal lineHeight = blockBoundingRect(document()->firstBlock()).height(); // the last block is a little taller
    for (QTextBlock b = firstVisibleBlock(); b.isValid(); b = b.next()) {
        const QRectF r = blockBoundingGeometry(b).translated(off);
        if (r.top() > e->rect().bottom())
            break;
        if (paintGutterRow)
            paintGutterRow(p, b.blockNumber(), QRect(0, int(r.top()), m_gutter->width() - 1, int(qMin(r.height(), lineHeight))));
    }
    p.fillRect(QRect(m_gutter->width() - 1, e->rect().top(), 1, e->rect().height()), c.border);
}

void CodePane::paintEvent(QPaintEvent *e)
{
    if (rowColor) {
        QPainter p(viewport());
        const QPointF off = contentOffset();
        for (QTextBlock b = firstVisibleBlock(); b.isValid(); b = b.next()) {
            const QRectF r = blockBoundingGeometry(b).translated(off);
            if (r.top() > e->rect().bottom())
                break;
            if (const QColor bg = rowColor(b.blockNumber()); bg.isValid())
                p.fillRect(QRectF(0, r.top(), viewport()->width(), r.height()), bg);
        }
    }
    QPlainTextEdit::paintEvent(e);
}
