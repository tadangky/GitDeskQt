#pragma once

#include <QDialog>
#include <QSet>
#include <QStringList>
#include <QTextCursor>
#include <QVector>
#include <functional>

class CodePane;
class QLabel;
class QPushButton;

// Part of a three-way merge: lines both sides agree on (or that only one side changed), or a conflict.
struct MergeChunk
{
    bool conflict = false;
    QStringList lines;              // the merged text of a part without conflict
    QStringList mine, base, theirs; // the three versions of a conflict
};

namespace Merge {
// The text of one side, ready to be merged and edited as lines.
struct Text
{
    QString text; // line ends are \n
    bool crlf = false;
    bool bom = false;
    bool finalNewline = false;
};
// False (with a reason) for content the editor could not write back unchanged: binary, not UTF-8, mixed line ends, ….
bool decode(const QByteArray &data, Text *out, QString *whyNot);
QByteArray encode(const QStringList &lines, const Text &like, bool crlf);

// Reads `git merge-file -p --diff3 --marker-size=<size>` output.
QVector<MergeChunk> parse(const QString &merged, int markerSize);
// A marker length that no line of the texts can be mistaken for.
int markerSize(const QStringList &texts);
} // namespace Merge

// Three columns: my version, the result (editable) and the incoming version. Each conflict is settled by taking
// a side, both, or by typing in the result.
class MergeEditor : public QDialog
{
    Q_OBJECT
public:
    MergeEditor(const QString &path, const QString &mineTitle, const QString &theirsTitle, const QVector<MergeChunk> &chunks,
                QWidget *parent = nullptr);

    enum Choice { Mine, Theirs, Both, Base };
    int conflictCount() const { return int(m_conflicts.size()); }
    int unresolvedCount() const;
    bool isResolved(int conflict) const;
    void choose(int conflict, Choice choice);
    void goTo(int conflict);
    int current() const { return m_current; }
    QStringList resultLines() const;
    CodePane *resultPane() const { return m_result; }

    // Writes the result; the window closes when it returns true.
    std::function<bool(const QStringList &lines)> onSave;

protected:
    void closeEvent(QCloseEvent *e) override;
    void reject() override;

private:
    struct Range
    {
        int start = 0; // first line in the side pane
        int count = 0;
    };
    struct Conflict
    {
        MergeChunk chunk;
        Range mine, theirs;
        QTextCursor start, end; // in the result; follow edits
        QString initial;        // text shown while unresolved
        bool keepInitial = false; // settled although the text is still the initial one
        bool blankLine = false;   // settled with one empty line, which belongs to the file
    };
    QString resultText(const Conflict &c) const;
    int conflictAtLine(const CodePane *pane, int line) const;
    void rangeIn(const CodePane *pane, const Conflict &c, int *first, int *last) const;
    void syncFrom(CodePane *pane);
    void updateState();
    void setUpPane(CodePane *pane, const QString &arrow, Choice choice);
    bool confirmDiscard();

    CodePane *m_mine;
    CodePane *m_result;
    CodePane *m_theirs;
    QLabel *m_state;
    QPushButton *m_save;
    QVector<QPushButton *> m_choiceButtons;
    QVector<Conflict> m_conflicts;
    int m_current = 0;
    bool m_syncing = false;
    bool m_changing = false;
};
