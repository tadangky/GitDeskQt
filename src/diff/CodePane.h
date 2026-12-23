#pragma once

#include <QPlainTextEdit>
#include <QTextBlock>
#include <functional>

// A plain text editor for code with a custom gutter and row backgrounds, painted through callbacks.
// Used by the annotate window and the merge editor.
class CodePane : public QPlainTextEdit
{
    Q_OBJECT
public:
    explicit CodePane(QWidget *parent = nullptr);

    // Set these, then call updateGutter(). `line` is a 0-based line of the text.
    std::function<int()> gutterWidth;
    std::function<void(QPainter &p, int line, const QRect &row)> paintGutterRow;
    std::function<QColor(int line)> rowColor; // an invalid colour leaves the row plain
    std::function<void(int line, const QPoint &globalPos)> onGutterClicked;
    std::function<QString(int line)> gutterToolTip;

    void updateGutter();
    int topLine() const { return firstVisibleBlock().blockNumber(); }
    void setTopLine(int line);
    void goToLine(int line); // cursor on the line, shown near the middle

    void paintGutter(QPaintEvent *e);
    void gutterPressed(const QPoint &pos, const QPoint &globalPos);
    QString gutterTipAt(int y) const;

protected:
    void paintEvent(QPaintEvent *e) override;
    void resizeEvent(QResizeEvent *e) override;

private:
    int lineAt(int y) const;

    QWidget *m_gutter = nullptr;
};
