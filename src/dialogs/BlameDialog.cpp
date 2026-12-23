#include "dialogs/BlameDialog.h"

#include "diff/CodePane.h"
#include "diff/DiffView.h"
#include "git/GitRunner.h"
#include "ui/Theme.h"

#include <QHBoxLayout>
#include <QLabel>
#include <QPainter>
#include <QPointer>
#include <QPushButton>
#include <QSplitter>
#include <QTextBlock>
#include <QVBoxLayout>
#include <limits>

BlameDialog::BlameDialog(GitRunner *git, const QString &repo, const QString &path, const QString &rev,
                         const FileWindowActions &actions, QWidget *parent)
    : QDialog(parent, Qt::Window)
    , m_git(git)
    , m_repo(repo)
    , m_actions(actions)
    , m_pane(new CodePane)
    , m_diff(new DiffView)
    , m_title(new QLabel)
    , m_commit(new QLabel)
    , m_backButton(new QPushButton(tr("Back")))
    , m_beforeButton(new QPushButton(tr("Before this commit")))
    , m_historyButton(new QPushButton(tr("Show in History")))
{
    setObjectName(QStringLiteral("blame"));
    setAttribute(Qt::WA_DeleteOnClose);
    resize(1080, 760);
    auto *v = new QVBoxLayout(this);
    v->setContentsMargins(0, 0, 0, 0);
    v->setSpacing(0);

    auto *bar = new QHBoxLayout;
    bar->setContentsMargins(14, 10, 14, 10);
    bar->setSpacing(8);
    m_title->setTextFormat(Qt::PlainText);
    m_title->setTextInteractionFlags(Qt::TextSelectableByMouse);
    m_title->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred); // a long path does not widen the window
    bar->addWidget(m_title, 1);
    for (QPushButton *b : {m_backButton, m_beforeButton, m_historyButton}) {
        b->setAutoDefault(false);
        bar->addWidget(b);
    }
    m_beforeButton->setToolTip(tr("Annotate the file as it was before the selected line's commit"));
    v->addLayout(bar);

    auto *split = new QSplitter(Qt::Vertical);
    split->setChildrenCollapsible(false);
    m_pane->setReadOnly(true);
    m_pane->setTextInteractionFlags(Qt::TextSelectableByMouse | Qt::TextSelectableByKeyboard);
    split->addWidget(m_pane);
    auto *below = new QWidget;
    auto *bv = new QVBoxLayout(below);
    bv->setContentsMargins(0, 0, 0, 0);
    bv->setSpacing(0);
    m_commit->setTextFormat(Qt::PlainText);
    m_commit->setTextInteractionFlags(Qt::TextSelectableByMouse);
    m_commit->setContentsMargins(14, 8, 14, 8);
    m_commit->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    bv->addWidget(m_commit);
    bv->addWidget(m_diff, 1);
    split->addWidget(below);
    split->setSizes({460, 240});
    v->addWidget(split, 1);

    m_pane->gutterWidth = [this] {
        if (m_blame.lines.isEmpty())
            return 0;
        const int digits = QFontMetrics(m_pane->font()).horizontalAdvance(QString::number(m_blame.lines.size()));
        return 10 + m_dateWidth + 10 + m_authorWidth + 12 + digits + 8;
    };
    m_pane->paintGutterRow = [this](QPainter &p, int line, const QRect &row) {
        if (line >= m_blame.lineCommit.size())
            return;
        const int c = m_blame.lineCommit[line];
        const ThemeColors &t = Theme::colors();
        if (c == currentCommit())
            p.fillRect(row, t.selection);
        QColor age = t.accent; // the more recent, the stronger
        age.setAlpha(25 + m_age[c] * 2);
        p.fillRect(QRect(row.left(), row.top(), 4, row.height()), age);
        p.setPen(t.muted);
        const int numbers = 10 + m_dateWidth + 10 + m_authorWidth;
        p.drawText(QRect(numbers, row.top(), row.width() - numbers - 7, row.height()), Qt::AlignRight | Qt::AlignVCenter, QString::number(line + 1));
        // The date and author once per run of lines; again on the first visible row.
        if (line > 0 && m_blame.lineCommit[line - 1] == c && line != m_pane->topLine())
            return;
        const BlameCommit &commit = m_blame.commits[c];
        p.save();
        p.setFont(font());
        p.drawText(QRect(10, row.top(), m_dateWidth, row.height()), Qt::AlignLeft | Qt::AlignVCenter, m_dates[c]);
        p.setPen(t.text);
        const QString who = commit.uncommitted() ? tr("Not committed") : commit.author;
        p.drawText(QRect(20 + m_dateWidth, row.top(), m_authorWidth, row.height()), Qt::AlignLeft | Qt::AlignVCenter,
                   QFontMetrics(font()).elidedText(who, Qt::ElideRight, m_authorWidth));
        p.restore();
    };
    m_pane->gutterToolTip = [this](int line) {
        if (line >= m_blame.lineCommit.size())
            return QString();
        const BlameCommit &c = m_blame.commits[m_blame.lineCommit[line]];
        if (c.uncommitted())
            return tr("Not committed yet");
        return QStringLiteral("%1\n%2, %3\n%4").arg(c.summary, c.author, GitParse::formatDate(c.date, GitParse::dateFormat()), c.sha.left(10));
    };
    m_pane->onGutterClicked = [this](int line, const QPoint &) { selectLine(line); };
    connect(m_pane, &QPlainTextEdit::cursorPositionChanged, this, &BlameDialog::updateButtons);
    connect(m_backButton, &QPushButton::clicked, this, &BlameDialog::goBack);
    connect(m_beforeButton, &QPushButton::clicked, this, &BlameDialog::annotateBefore);
    connect(m_historyButton, &QPushButton::clicked, this, [this] {
        if (const int c = currentCommit(); c >= 0)
            m_actions.showInHistory(m_blame.commits[c].sha);
    });
    load({path, rev, 0});
}

int BlameDialog::currentCommit() const
{
    return m_blame.lineCommit.value(m_pane->textCursor().blockNumber(), -1);
}

void BlameDialog::selectLine(int line)
{
    m_pane->setTextCursor(QTextCursor(m_pane->document()->findBlockByNumber(line)));
}

void BlameDialog::load(const Version &v)
{
    m_version = v;
    const QString title = v.rev.isEmpty() ? tr("%1 (working copy)").arg(v.path) : tr("%1 at %2").arg(v.path, v.rev.left(10));
    m_title->setText(title);
    m_title->setToolTip(title);
    setWindowTitle(tr("Annotate %1").arg(title));
    const quint64 token = ++m_loadToken;
    QStringList args{QStringLiteral("blame"), QStringLiteral("--porcelain")};
    if (DiffView::ignoreWhitespace())
        args << QStringLiteral("-w");
    if (!v.rev.isEmpty())
        args << v.rev;
    args << QStringLiteral("--") << v.path;
    m_git->run(m_repo, args, [self = QPointer<BlameDialog>(this), token, line = v.line](const GitResult &r) {
        if (!self || self->m_loadToken != token)
            return;
        if (!r.ok() || r.out.contains('\0')) {
            self->apply({}, 0);
            self->m_diff->setMessage(r.ok() ? tr("This is a binary file") : r.errorText());
            return;
        }
        self->apply(GitParse::blame(r.out), line);
    });
}

void BlameDialog::apply(const Blame &b, int line)
{
    m_blame = b;
    m_shown = -1;
    m_commit->clear();
    m_dates.clear();
    m_age.clear();
    qint64 oldest = std::numeric_limits<qint64>::max(), newest = 0;
    for (const BlameCommit &c : b.commits) {
        oldest = qMin(oldest, c.date.toSecsSinceEpoch());
        newest = qMax(newest, c.date.toSecsSinceEpoch());
    }
    const QFontMetrics fm(font());
    m_dateWidth = m_authorWidth = 0;
    for (const BlameCommit &c : b.commits) {
        m_dates << (c.uncommitted() ? QString() : GitParse::formatDate(c.date, GitParse::dateFormat()));
        m_age << (newest > oldest ? int(100 * (c.date.toSecsSinceEpoch() - oldest) / (newest - oldest)) : 100);
        m_dateWidth = qMax(m_dateWidth, fm.horizontalAdvance(m_dates.last()));
        m_authorWidth = qMax(m_authorWidth, fm.horizontalAdvance(c.uncommitted() ? tr("Not committed") : c.author));
    }
    m_authorWidth = qMin(m_authorWidth, 150);
    m_pane->setPlainText(b.lines.join(QLatin1Char('\n')));
    m_pane->updateGutter();
    if (b.lines.isEmpty())
        m_diff->setMessage(tr("This file is empty"));
    else
        m_pane->goToLine(line);
    updateButtons();
}

void BlameDialog::updateButtons()
{
    const int c = currentCommit();
    m_backButton->setVisible(!m_back.isEmpty());
    const bool committed = c >= 0 && !m_blame.commits[c].uncommitted();
    m_historyButton->setEnabled(committed);
    m_beforeButton->setEnabled(committed && !m_blame.commits[c].previousSha.isEmpty());
    if (c == m_shown)
        return;
    m_shown = c;
    m_pane->updateGutter();
    const quint64 token = ++m_token; // also drops the changes of the line selected before
    if (c < 0) {
        m_commit->clear();
        return;
    }
    const BlameCommit &commit = m_blame.commits[c];
    if (!committed) {
        m_commit->setText(tr("Not committed yet"));
        m_diff->setMessage(tr("This line has not been committed yet"));
        return;
    }
    m_commit->setText(QStringLiteral("%1  ·  %2  ·  %3  ·  %4")
                          .arg(commit.sha.left(8), commit.author, m_dates[c], commit.summary));
    m_commit->setToolTip(commit.summary);
    FileChange file;
    file.x = 'M';
    file.path = commit.path;
    if (commit.previousPath != commit.path)
        file.origPath = commit.previousPath;
    showFileCommit(m_git, m_repo, m_diff, commit.sha, file,
                   [self = QPointer<BlameDialog>(this), token] { return self && self->m_token == token; });
}

void BlameDialog::annotateBefore()
{
    const int c = currentCommit();
    if (c < 0 || m_blame.commits[c].previousSha.isEmpty())
        return;
    m_version.line = m_pane->textCursor().blockNumber();
    m_back.append(m_version);
    load({m_blame.commits[c].previousPath, m_blame.commits[c].previousSha, m_version.line});
}

void BlameDialog::goBack()
{
    if (!m_back.isEmpty())
        load(m_back.takeLast());
}
