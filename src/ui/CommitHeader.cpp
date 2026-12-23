#include "ui/CommitHeader.h"

#include "git/GitTypes.h"
#include "ui/Theme.h"

#include <QApplication>
#include <QClipboard>
#include <QDateTime>
#include <QEvent>
#include <QHBoxLayout>
#include <QLabel>
#include <QPainter>
#include <QToolButton>
#include <QVBoxLayout>

namespace {

constexpr int kFoldLines = 10;

// Round avatar with the author's initials; the colour is stable per email.
class Avatar : public QWidget
{
public:
    explicit Avatar(QWidget *parent = nullptr)
        : QWidget(parent)
    {
        setFixedSize(34, 34);
    }
    void set(const QString &name, const QString &email)
    {
        QString initials;
        for (const QString &part : name.split(QLatin1Char(' '), Qt::SkipEmptyParts)) {
            initials += part.at(0).toUpper();
            if (initials.size() == 2)
                break;
        }
        m_initials = initials.isEmpty() ? QStringLiteral("?") : initials;
        m_color = QColor::fromHsl(int(qHash(email.toLower()) % 360), 120, 110);
        update();
    }

protected:
    void paintEvent(QPaintEvent *) override
    {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing);
        p.setPen(Qt::NoPen);
        p.setBrush(m_color);
        p.drawEllipse(rect());
        QFont f = font();
        f.setBold(true);
        f.setPointSizeF(f.pointSizeF() * 1.05);
        p.setFont(f);
        p.setPen(Qt::white);
        p.drawText(rect(), Qt::AlignCenter, m_initials);
    }

private:
    QString m_initials;
    QColor m_color;
};

QString localDate(const QString &iso)
{
    const QDateTime dt = QDateTime::fromString(iso, Qt::ISODate);
    return dt.isValid() ? QLocale().toString(dt.toLocalTime(), QLocale::LongFormat) : iso;
}

} // namespace

QStringList CommitDetails::formatArgs()
{
    return {QStringLiteral("-s"), QStringLiteral("--format=%H%x1f%an%x1f%ae%x1f%aI%x1f%cn%x1f%ce%x1f%cI%x1f%P%x1f%D%x1f%B")};
}

CommitDetails CommitDetails::parse(const QByteArray &raw)
{
    CommitDetails d;
    const QList<QByteArray> f = raw.split('\x1f');
    if (f.size() < 10)
        return d;
    auto s = [&](int i) { return QString::fromUtf8(f[i]).trimmed(); };
    d.sha = s(0);
    d.author = s(1);
    d.authorEmail = s(2);
    d.authorDate = s(3);
    d.committer = s(4);
    d.committerEmail = s(5);
    d.committerDate = s(6);
    d.parents = s(7).split(QLatin1Char(' '), Qt::SkipEmptyParts);
    d.refs = s(8).split(QStringLiteral(", "), Qt::SkipEmptyParts);
    // The message may itself contain \x1f only in theory; keep everything after the 9th separator.
    QByteArray msg;
    for (qsizetype i = 9; i < f.size(); ++i) {
        if (i > 9)
            msg += '\x1f';
        msg += f[i];
    }
    QString m = QString::fromUtf8(msg);
    m.replace(QStringLiteral("\r\n"), QStringLiteral("\n"));
    m = m.trimmed();
    const qsizetype nl = m.indexOf(QLatin1Char('\n'));
    d.subject = nl < 0 ? m : m.left(nl).trimmed();
    d.body = nl < 0 ? QString() : m.mid(nl + 1).trimmed();
    return d;
}

CommitHeader::CommitHeader(QWidget *parent)
    : QFrame(parent)
{
    setObjectName(QStringLiteral("commitHeader"));
    setAttribute(Qt::WA_StyledBackground);

    auto *outer = new QVBoxLayout(this);
    outer->setContentsMargins(16, 12, 16, 12);
    outer->setSpacing(8);

    m_subject = new QLabel;
    m_subject->setObjectName(QStringLiteral("commitSubject"));
    m_subject->setWordWrap(true);
    m_subject->setTextFormat(Qt::PlainText);
    m_subject->setTextInteractionFlags(Qt::TextSelectableByMouse);
    outer->addWidget(m_subject);

    m_body = new QLabel;
    m_body->setObjectName(QStringLiteral("commitBody"));
    m_body->setWordWrap(true);
    m_body->setTextFormat(Qt::PlainText);
    m_body->setTextInteractionFlags(Qt::TextSelectableByMouse);
    outer->addWidget(m_body);

    m_more = new QToolButton;
    m_more->setObjectName(QStringLiteral("linkButton"));
    m_more->setCursor(Qt::PointingHandCursor);
    connect(m_more, &QToolButton::clicked, this, [this] {
        m_expanded = !m_expanded;
        render();
    });
    outer->addWidget(m_more, 0, Qt::AlignLeft);

    auto *row = new QHBoxLayout;
    row->setSpacing(10);
    auto *avatar = new Avatar;
    m_avatar = avatar;
    row->addWidget(avatar, 0, Qt::AlignTop);
    auto *who = new QVBoxLayout;
    who->setSpacing(2);
    m_meta = new QLabel;
    m_meta->setObjectName(QStringLiteral("commitMeta"));
    m_meta->setTextFormat(Qt::RichText);
    m_meta->setWordWrap(true);
    m_meta->setTextInteractionFlags(Qt::TextSelectableByMouse);
    who->addWidget(m_meta);
    m_refs = new QLabel;
    m_refs->setTextFormat(Qt::RichText);
    m_refs->setWordWrap(true);
    who->addWidget(m_refs);
    row->addLayout(who, 1);

    auto *ids = new QVBoxLayout;
    ids->setSpacing(2);
    auto *shaRow = new QHBoxLayout;
    shaRow->setSpacing(4);
    m_sha = new QLabel;
    m_sha->setObjectName(QStringLiteral("commitSha"));
    m_sha->setTextInteractionFlags(Qt::TextSelectableByMouse);
    m_copy = new QToolButton;
    m_copy->setObjectName(QStringLiteral("linkButton"));
    m_copy->setText(tr("Copy"));
    m_copy->setCursor(Qt::PointingHandCursor);
    m_copy->setToolTip(tr("Copy the full SHA"));
    connect(m_copy, &QToolButton::clicked, this, [this] { QGuiApplication::clipboard()->setText(m_details.sha); });
    shaRow->addStretch(1);
    shaRow->addWidget(m_sha);
    shaRow->addWidget(m_copy);
    ids->addLayout(shaRow);
    m_parents = new QLabel;
    m_parents->setTextFormat(Qt::RichText);
    m_parents->setAlignment(Qt::AlignRight);
    connect(m_parents, &QLabel::linkActivated, this, &CommitHeader::parentClicked);
    ids->addWidget(m_parents);
    row->addLayout(ids);
    outer->addLayout(row);
}

void CommitHeader::setCommit(const CommitDetails &d)
{
    if (d.sha != m_details.sha)
        m_expanded = false;
    m_details = d;
    render();
}

void CommitHeader::updateTimes()
{
    if (m_details.sha.isEmpty())
        return;
    const QString meta = metaText();
    if (m_meta->text() != meta) // setting it again would drop the user's text selection
        m_meta->setText(meta);
}

void CommitHeader::changeEvent(QEvent *e)
{
    if (e->type() == QEvent::PaletteChange || e->type() == QEvent::ApplicationPaletteChange)
        render(); // colours inside rich text come from the theme
    QFrame::changeEvent(e);
}

QString CommitHeader::metaText() const
{
    const CommitDetails &d = m_details;
    const QString muted = Theme::colors().muted.name();
    const QString date = GitParse::dateTime(d.authorDate);
    QString when = tr("authored %1").arg(date);
    if (const QString ago = GitParse::relativeTime(d.authorDate); ago != date) // old commits: the date only
        when += QStringLiteral(" · ") + ago;
    QString meta = QStringLiteral("<b>%1</b> <span style='color:%2'>&lt;%3&gt;</span><br>"
                                  "<span style='color:%2'>%4</span>")
                       .arg(d.author.toHtmlEscaped(), muted, d.authorEmail.toHtmlEscaped(),
                            when.toHtmlEscaped());
    if (d.committer != d.author || d.committerEmail != d.authorEmail)
        meta += QStringLiteral("<br><span style='color:%1'>%2</span>")
                    .arg(muted, tr("committed by %1, %2").arg(d.committer, GitParse::dateTime(d.committerDate)).toHtmlEscaped());
    return meta;
}

void CommitHeader::render()
{
    const CommitDetails &d = m_details;
    const ThemeColors &c = Theme::colors();
    const QString muted = c.muted.name();

    m_subject->setText(d.subject.isEmpty() ? tr("(no commit message)") : d.subject);

    const QStringList bodyLines = d.body.split(QLatin1Char('\n'));
    const bool long_ = bodyLines.size() > kFoldLines + 2;
    m_body->setText(long_ && !m_expanded ? QStringList(bodyLines.mid(0, kFoldLines)).join(QLatin1Char('\n')) + QStringLiteral(" …")
                                         : d.body);
    m_body->setVisible(!d.body.isEmpty());
    m_more->setVisible(long_);
    m_more->setText(m_expanded ? tr("Show less") : tr("Show all %n lines", nullptr, int(bodyLines.size())));

    static_cast<Avatar *>(m_avatar)->set(d.author, d.authorEmail);
    m_meta->setText(metaText());
    m_meta->setToolTip(localDate(d.authorDate)); // in full, whatever the chosen format

    QStringList chips;
    for (QString ref : d.refs) {
        const bool tag = ref.startsWith(QLatin1String("tag: "));
        if (tag)
            ref = ref.mid(5);
        ref.remove(QStringLiteral("HEAD -> "));
        if (ref == QLatin1String("HEAD"))
            continue;
        const QColor col = tag ? c.warning : c.accent;
        chips << QStringLiteral("<span style='color:%1'>%2%3</span>")
                     .arg(col.name(), tag ? QStringLiteral("🏷 ") : QStringLiteral("⎇ "), ref.toHtmlEscaped());
    }
    m_refs->setText(chips.join(QStringLiteral("&nbsp;&nbsp;&nbsp;")));
    m_refs->setVisible(!chips.isEmpty());

    m_sha->setText(d.sha.left(10));
    m_sha->setToolTip(d.sha);
    QStringList parents;
    for (const QString &p : d.parents) // hex only: safe inside the link
        parents << QStringLiteral("<a href='%1' style='color:%2'>%3</a>").arg(p, c.accent.name(), p.left(7));
    m_parents->setText(parents.isEmpty() ? QStringLiteral("<span style='color:%1'>%2</span>").arg(muted, tr("root commit"))
                                         : QStringLiteral("<span style='color:%1'>%2</span> %3")
                                               .arg(muted, parents.size() > 1 ? tr("parents") : tr("parent"),
                                                    parents.join(QStringLiteral(" ")))
                                               );
}
