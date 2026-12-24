#include "ui/Widgets.h"

#include "git/CommitGraph.h"
#include "ui/Theme.h"

#include <QApplication>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QMimeData>
#include <QMouseEvent>
#include <QRegularExpression>
#include <QVariantAnimation>
#include <QListWidget>
#include <QPainter>
#include <QPainterPath>
#include <QPushButton>
#include <QScreen>
#include <QStyleOption>
#include <QVBoxLayout>

// ─────────────────────────────── message boxes ───────────────────────────────

void setOutputText(QMessageBox &box, const QString &text, const QString &intro)
{
    constexpr int kEdgeLines = 6; // kept at each end: git states the reason first, hooks state it last
    constexpr int kMaxLineWidth = 600; // px; long paths have no spaces to wrap at
    QStringList lines = text.split(QLatin1Char('\n'));
    bool shortened = false;
    if (lines.size() > 2 * kEdgeLines + 1) {
        lines = lines.mid(0, kEdgeLines) + QStringList{QStringLiteral("…")} + lines.mid(lines.size() - kEdgeLines);
        shortened = true;
    }
    const QFontMetrics fm(box.font());
    for (QString &line : lines) {
        const QString fitted = fm.elidedText(line, Qt::ElideRight, kMaxLineWidth);
        shortened = shortened || fitted != line;
        line = fitted;
    }
    box.setTextFormat(Qt::PlainText);
    box.setTextInteractionFlags(Qt::TextSelectableByMouse);
    box.setText(intro + lines.join(QLatin1Char('\n')));
    if (shortened)
        box.setDetailedText(text);
}

// ─────────────────────────────── HeaderButton ───────────────────────────────

HeaderButton::HeaderButton(Icons::Kind icon, QWidget *parent)
    : QAbstractButton(parent)
    , m_icon(icon)
{
    setAttribute(Qt::WA_Hover);
    setCursor(Qt::PointingHandCursor);
    setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Fixed);
}

void HeaderButton::setIconKind(Icons::Kind k)
{
    m_icon = k;
    update();
}

void HeaderButton::setTitle(const QString &t)
{
    m_title = t;
    setToolTip(t);
    update();
}

void HeaderButton::setSubtitle(const QString &s)
{
    m_subtitle = s;
    update();
}

QSize HeaderButton::sizeHint() const
{
    return QSize(250, 54);
}

void HeaderButton::paintEvent(QPaintEvent *)
{
    const ThemeColors &c = Theme::colors();
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing);

    const bool hot = isEnabled() && underMouse();
    const QRectF pill = QRectF(rect()).adjusted(4, 6, -4, -6);
    p.setPen(Qt::NoPen);
    if (isDown() || isChecked()) {
        p.setBrush(c.selection);
        p.drawRoundedRect(pill, 14, 14);
    } else if (hot) {
        p.setBrush(c.hover);
        p.drawRoundedRect(pill, 14, 14);
    }
    p.fillRect(QRect(width() - 1, height() / 4, 1, height() / 2), c.border);

    const QColor fg = isEnabled() ? c.text : c.muted;
    const int iconSize = 20;
    const QRect iconRect(14, (height() - iconSize) / 2, iconSize, iconSize);
    Icons::get(m_icon, isEnabled() ? c.muted.lighter(c.dark ? 130 : 90) : c.muted).paint(&p, iconRect);

    const int textLeft = iconRect.right() + 12;
    const int textRight = width() - (m_showArrow ? 30 : 12);
    QFont small = font();
    small.setPointSizeF(font().pointSizeF() * 0.88);
    QFont bold = font();
    bold.setWeight(QFont::DemiBold);
    bold.setPointSizeF(font().pointSizeF() * 1.05);
    const QFontMetrics fmS(small), fmB(bold);
    const int total = fmS.height() + fmB.height() + 2;
    int y = (height() - total) / 2;

    auto drawLine = [&](const QString &text, const QFont &f, const QColor &col) {
        const QFontMetrics fm(f);
        p.setFont(f);
        p.setPen(col);
        p.drawText(QRect(textLeft, y, textRight - textLeft, fm.height()), Qt::AlignLeft | Qt::AlignVCenter,
                   fm.elidedText(text, Qt::ElideRight, textRight - textLeft));
        y += fm.height() + 2;
    };
    if (m_subtitleOnTop) {
        drawLine(m_subtitle, small, c.muted);
        drawLine(m_title, bold, fg);
    } else {
        drawLine(m_title, bold, fg);
        drawLine(m_subtitle, small, c.muted);
    }

    if (m_showArrow) {
        p.setPen(QPen(c.muted, 1.6, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        const QPointF m(width() - 18, height() / 2.0 + 1);
        p.drawPolyline(QPolygonF({m + QPointF(-4.5, -2.5), m + QPointF(0, 2), m + QPointF(4.5, -2.5)}));
    }
}

// ──────────────────────────────── PopupList ────────────────────────────────

namespace {
enum PopupRoles { PopupNoteRole = Qt::UserRole + 1, PopupHeaderRole, PopupCurrentRole };

// A normal row plus a muted note on the right; the text is shortened to leave room for it.
class PopupItemDelegate : public QStyledItemDelegate
{
public:
    using QStyledItemDelegate::QStyledItemDelegate;
    void paint(QPainter *p, const QStyleOptionViewItem &option, const QModelIndex &idx) const override
    {
        const QString note = idx.data(PopupNoteRole).toString();
        if (note.isEmpty()) {
            QStyledItemDelegate::paint(p, option, idx);
            return;
        }
        QStyleOptionViewItem opt = option;
        initStyleOption(&opt, idx);
        const QStyle *style = opt.widget ? opt.widget->style() : QApplication::style();
        const QRect area = style->subElementRect(QStyle::SE_ItemViewItemText, &opt, opt.widget).adjusted(0, 0, -12, 0);
        const QFontMetrics noteFm(option.font), textFm(opt.font);
        constexpr int kGap = 12;
        const QString shownNote = noteFm.elidedText(note, Qt::ElideMiddle, area.width() * 2 / 5);
        const int noteWidth = noteFm.horizontalAdvance(shownNote);
        opt.text = textFm.elidedText(opt.text, Qt::ElideMiddle, area.width() - noteWidth - kGap);
        style->drawControl(QStyle::CE_ItemViewItem, &opt, p, opt.widget);
        p->save();
        p->setFont(option.font);
        p->setPen(Theme::colors().muted);
        p->drawText(area, Qt::AlignRight | Qt::AlignVCenter, shownNote);
        p->restore();
    }
};
} // namespace

PopupList::PopupList(const QString &title, QWidget *parent)
    : QFrame(parent, Qt::Popup)
{
    Theme::makeRoundedPopup(this);
    setAttribute(Qt::WA_StyledBackground);
    auto *v = new QVBoxLayout(this);
    v->setContentsMargins(10, 10, 10, 10);
    v->setSpacing(8);

    m_title = new QLabel(title, this);
    m_title->setObjectName(QStringLiteral("popupTitle"));
    m_filter = new QLineEdit(this);
    m_filter->setPlaceholderText(tr("Filter…"));
    m_filter->setClearButtonEnabled(true);
    m_list = new QListWidget(this);
    m_list->setUniformItemSizes(true);
    m_list->setTextElideMode(Qt::ElideMiddle);
    m_list->setIconSize(QSize(16, 16));
    m_list->setItemDelegate(new PopupItemDelegate(m_list));
    m_list->setVerticalScrollMode(QAbstractItemView::ScrollPerPixel);
    m_footer = new QVBoxLayout;
    m_footer->setSpacing(6);

    v->addWidget(m_title);
    v->addWidget(m_filter);
    v->addWidget(m_list, 1);
    v->addLayout(m_footer);

    m_filter->installEventFilter(this);
    connect(m_filter, &QLineEdit::textChanged, this, &PopupList::applyFilter);
    connect(m_list, &QListWidget::itemClicked, this, [this](QListWidgetItem *it) { activateRow(m_list->row(it)); });
    connect(m_list, &QListWidget::itemActivated, this, [this](QListWidgetItem *it) { activateRow(m_list->row(it)); });
    m_list->setContextMenuPolicy(Qt::CustomContextMenu);
    connect(m_list, &QWidget::customContextMenuRequested, this, [this](const QPoint &pos) {
        if (const QListWidgetItem *it = m_list->itemAt(pos); it && !it->data(PopupHeaderRole).toBool())
            emit itemMenuRequested(it->data(Qt::UserRole).toString(), m_list->viewport()->mapToGlobal(pos));
    });
}

void PopupList::paintEvent(QPaintEvent *)
{
    // Qt does not draw the style sheet background of a translucent window by itself.
    QStyleOption opt;
    opt.initFrom(this);
    QPainter p(this);
    style()->drawPrimitive(QStyle::PE_Widget, &opt, &p, this);
}

void PopupList::setItems(const QList<Item> &items)
{
    m_list->clear();
    const ThemeColors &c = Theme::colors();
    for (const Item &i : items) {
        auto *it = new QListWidgetItem(i.text, m_list);
        it->setData(Qt::UserRole, i.data);
        it->setToolTip(i.tooltip);
        it->setData(PopupNoteRole, i.note);
        it->setData(PopupHeaderRole, i.header);
        it->setData(PopupCurrentRole, i.current);
        if (i.header) {
            QFont f = it->font();
            f.setWeight(QFont::DemiBold);
            it->setFont(f);
            it->setForeground(c.muted);
            it->setFlags(Qt::NoItemFlags);
        } else if (i.current) {
            QFont f = it->font();
            f.setBold(true);
            it->setFont(f);
            it->setIcon(Icons::get(Icons::Check, c.accent));
        } else if (i.icon) {
            it->setIcon(Icons::get(*i.icon, c.muted));
        } else {
            QPixmap empty(16, 16);
            empty.fill(Qt::transparent);
            it->setIcon(QIcon(empty));
        }
    }
}

void PopupList::addFooterButton(const QString &text, Icons::Kind icon, std::function<void()> fn)
{
    auto *b = new QPushButton(Icons::get(icon, Theme::colors().text), text, this);
    b->setStyleSheet(QStringLiteral("text-align: left; padding: 7px 12px;"));
    connect(b, &QPushButton::clicked, this, [this, fn] {
        hide();
        fn();
    });
    m_footer->addWidget(b);
}

void PopupList::popup(QWidget *anchor)
{
    m_filter->clear();
    applyFilter();
    const int rows = qBound(4, m_list->count(), 12);
    ensurePolished(); // the style sheet sets the row padding; before the first show it is not applied yet
    m_list->ensurePolished();
    m_list->doItemsLayout();
    const int rowH = m_list->count() > 0 ? qMax(m_list->visualItemRect(m_list->item(0)).height(), m_list->sizeHintForRow(0)) : 30;
    m_list->setFixedHeight(rows * rowH + 10); // the style sheet pads the list by 8: less would make a list that fits scroll
    const int w = qMax(anchor->width() + 60, 340);
    resize(w, sizeHint().height());

    QPoint pos = anchor->mapToGlobal(QPoint(0, anchor->height()));
    if (QScreen *s = anchor->screen()) {
        const QRect avail = s->availableGeometry();
        pos.setX(qMin(pos.x(), avail.right() - w));
    }
    move(pos);
    show();
    m_filter->setFocus();
    for (int i = 0; i < m_list->count(); ++i)
        if (m_list->item(i)->data(PopupCurrentRole).toBool()) {
            m_list->setCurrentRow(i);
            m_list->scrollToItem(m_list->item(i), QAbstractItemView::PositionAtCenter);
        }
}

void PopupList::applyFilter()
{
    const QString f = m_filter->text().trimmed();
    int firstVisible = -1;
    QListWidgetItem *header = nullptr;
    for (int i = 0; i < m_list->count(); ++i) {
        QListWidgetItem *it = m_list->item(i);
        if (it->data(PopupHeaderRole).toBool()) {
            header = it;
            header->setHidden(true); // until a row below it matches
            continue;
        }
        const bool show = f.isEmpty() || it->text().contains(f, Qt::CaseInsensitive);
        it->setHidden(!show);
        if (show && header)
            header->setHidden(false);
        if (show && firstVisible < 0)
            firstVisible = i;
    }
    if (!f.isEmpty() && firstVisible >= 0)
        m_list->setCurrentRow(firstVisible);
}

void PopupList::activateRow(int row)
{
    QListWidgetItem *it = m_list->item(row);
    if (!it || it->isHidden() || it->data(PopupHeaderRole).toBool())
        return;
    const QString data = it->data(Qt::UserRole).toString();
    hide();
    emit activated(data);
}

bool PopupList::eventFilter(QObject *o, QEvent *e)
{
    if (o == m_filter && e->type() == QEvent::KeyPress) {
        auto *ke = static_cast<QKeyEvent *>(e);
        if (ke->key() == Qt::Key_Down || ke->key() == Qt::Key_Up) {
            QApplication::sendEvent(m_list, e);
            return true;
        }
        if (ke->key() == Qt::Key_Return || ke->key() == Qt::Key_Enter) {
            activateRow(m_list->currentRow());
            return true;
        }
    }
    return QFrame::eventFilter(o, e);
}

// ────────────────────────────── CommitDelegate ──────────────────────────────

QSize CommitDelegate::sizeHint(const QStyleOptionViewItem &opt, const QModelIndex &) const
{
    const QFontMetrics fm(opt.font);
    return QSize(200, fm.height() * 2 + 20);
}

namespace {
// Draws the lines of the branch graph; returns the width it takes (0 without a graph).
int paintGraph(QPainter *p, const QModelIndex &idx, const QRect &area)
{
    const QVariant v = idx.data(CommitDelegate::GraphRole);
    if (!v.isValid())
        return 0;
    constexpr int kStep = 12;
    constexpr int kMaxLanes = 10; // further lanes are drawn on top of the last one
    const GraphRow row = v.value<GraphRow>();
    const ThemeColors &c = Theme::colors();
    const QColor palette[] = {c.accent, c.success, c.warning, c.danger, c.dark ? QColor(0xb8, 0x9b, 0xf2) : QColor(0x7b, 0x58, 0xcf), c.muted};
    auto color = [&palette](int i) { return palette[i % int(std::size(palette))]; };
    auto x = [&area](int lane) { return area.left() + 4 + qMin(lane, kMaxLanes - 1) * kStep; };
    const qreal top = area.top(), bottom = area.top() + area.height(), mid = (top + bottom) / 2;
    p->setBrush(Qt::NoBrush);
    for (const GraphRow::Line &l : row.lines) {
        p->setPen(QPen(color(l.color), 1.8));
        const qreal y1 = l.part == GraphRow::Line::OutOfCommit ? mid : top;
        const qreal y2 = l.part == GraphRow::Line::IntoCommit ? mid : bottom;
        const QPointF a(x(l.from), y1), b(x(l.to), y2);
        if (l.from == l.to) {
            p->drawLine(a, b);
        } else {
            QPainterPath path(a);
            path.cubicTo(QPointF(a.x(), (y1 + y2) / 2), QPointF(b.x(), (y1 + y2) / 2), b);
            p->drawPath(path);
        }
    }
    p->setPen(QPen(color(row.color), 2));
    p->setBrush(row.merge ? c.panel : color(row.color)); // merges are hollow
    p->drawEllipse(QPointF(x(row.lane), mid), 3.6, 3.6);
    return qMin(row.width, kMaxLanes) * kStep + 4;
}
} // namespace

QListWidgetItem *makeCommitItem(const CommitInfo &c)
{
    auto *item = new QListWidgetItem(c.subject);
    item->setData(CommitDelegate::ShaRole, c.sha);
    item->setData(CommitDelegate::AuthorRole, c.author);
    item->setData(CommitDelegate::DateRole, c.date);
    item->setData(CommitDelegate::TimeRole, GitParse::dateTime(c.date));
    item->setData(CommitDelegate::ShortShaRole, c.shortSha);
    item->setData(CommitDelegate::RefsRole, c.refs);
    item->setToolTip(QStringLiteral("%1\n%2 <%3>\n%4").arg(c.sha, c.author, c.email, c.date));
    return item;
}

void CommitDelegate::paint(QPainter *p, const QStyleOptionViewItem &opt, const QModelIndex &idx) const
{
    const ThemeColors &c = Theme::colors();
    p->save();
    p->setRenderHint(QPainter::Antialiasing);
    const QRect r = opt.rect.adjusted(6, 0, -6, 0);
    const QRectF card = QRectF(r).adjusted(0, 2, 0, -2);
    p->setPen(Qt::NoPen);
    if (opt.state & QStyle::State_Selected) {
        p->setBrush(c.selection);
        p->drawRoundedRect(card, 12, 12);
    } else if (opt.state & QStyle::State_MouseOver) {
        p->setBrush(c.hover);
        p->drawRoundedRect(card, 12, 12);
    }

    const QString subject = idx.data(Qt::DisplayRole).toString();
    const QString author = idx.data(AuthorRole).toString();
    const QString time = idx.data(TimeRole).toString();
    const QString sha = idx.data(ShortShaRole).toString();

    QFont subjectFont = opt.font;
    subjectFont.setWeight(QFont::DemiBold);
    QFont metaFont = opt.font;
    metaFont.setPointSizeF(opt.font.pointSizeF() * 0.9);
    QFont shaFont(QStringLiteral("Consolas"));
    shaFont.setStyleHint(QFont::Monospace);
    shaFont.setPointSizeF(opt.font.pointSizeF() * 0.85);

    const QFontMetrics fmSub(subjectFont), fmMeta(metaFont), fmSha(shaFont);
    const int pad = 12;
    const int left = r.left() + pad + paintGraph(p, idx, QRect(r.left() + pad, opt.rect.top(), 0, opt.rect.height()));
    const int shaW = fmSha.horizontalAdvance(sha) + 12;
    const int top = r.top() + 9;

    // SHA chip
    const QRect chip(r.right() - pad - shaW, top + (fmSub.height() - fmSha.height() - 4) / 2, shaW, fmSha.height() + 4);
    QColor chipBg = c.border;
    chipBg.setAlpha(c.dark ? 170 : 140);
    p->setPen(Qt::NoPen);
    p->setBrush(chipBg);
    p->drawRoundedRect(chip, chip.height() / 2.0, chip.height() / 2.0);
    p->setFont(shaFont);
    p->setPen(c.muted);
    p->drawText(chip, Qt::AlignCenter, sha);

    const int textW = chip.left() - left - 8;
    p->setFont(subjectFont);
    p->setPen(c.text);
    p->drawText(QRect(left, top, textW, fmSub.height()), Qt::AlignLeft | Qt::AlignVCenter,
                fmSub.elidedText(subject, Qt::ElideRight, textW));

    // Branch / tag chips, right-aligned on the second line; they shrink before they cover the date.
    const int timeW = fmMeta.horizontalAdvance(time);
    const QStringList refs = idx.data(RefsRole).toStringList();
    int chipsLeft = r.right() - pad;
    const int line2 = top + fmSub.height() + 3;
    p->setFont(metaFont);
    for (auto it = refs.crbegin(); it != refs.crend(); ++it) {
        QString ref = *it;
        const bool isTag = ref.startsWith(QLatin1String("tag: "));
        if (isTag)
            ref = ref.mid(5);
        ref.remove(QStringLiteral("HEAD -> "));
        if (ref == QLatin1String("HEAD"))
            continue;
        const int room = chipsLeft - (left + timeW + 8);
        const int wanted = qMin(fmMeta.horizontalAdvance(ref) + 12, 160);
        const int w = qMin(wanted, room);
        if (w < qMin(wanted, 40))
            break;
        const QRect refChip(chipsLeft - w, line2, w, fmMeta.height());
        QColor bg = isTag ? c.warning : c.accentContainer;
        if (isTag)
            bg.setAlpha(c.dark ? 50 : 40);
        p->setPen(Qt::NoPen);
        p->setBrush(bg);
        p->drawRoundedRect(refChip, refChip.height() / 2.0, refChip.height() / 2.0);
        p->setPen(isTag ? c.warning : c.onAccentContainer);
        p->drawText(refChip, Qt::AlignCenter, fmMeta.elidedText(ref, Qt::ElideMiddle, w - 8));
        chipsLeft = refChip.left() - 4;
    }

    p->setFont(metaFont);
    p->setPen(c.muted);
    const int metaW = chipsLeft - left - 4;
    // A long author name is shortened, the date is always shown in full.
    const QString sep = QStringLiteral("  \u2022  ");
    const int authorW = metaW - timeW - fmMeta.horizontalAdvance(sep) - 2;
    const QString who = fmMeta.elidedText(author, Qt::ElideRight, qMax(0, authorW));
    const QString meta = who.size() > 1 ? who + sep + time : time;
    p->drawText(QRect(left, top + fmSub.height() + 3, metaW, fmMeta.height()), Qt::AlignLeft | Qt::AlignVCenter,
                fmMeta.elidedText(meta, Qt::ElideRight, metaW));
    p->restore();
}

// ────────────────────────────── ChangeDelegate ──────────────────────────────

QSize ChangeDelegate::sizeHint(const QStyleOptionViewItem &opt, const QModelIndex &idx) const
{
    QSize s = QStyledItemDelegate::sizeHint(opt, idx);
    s.setHeight(qMax(s.height(), QFontMetrics(opt.font).height() + 14));
    return s;
}

namespace {

int indentOf(const QModelIndex &idx)
{
    const QVariant d = idx.data(ChangeDelegate::DepthRole);
    // 16 px for the folder arrows; one level = folder icon + gap, so a child lines up under its parent's name.
    // A row shows a checkbox only when it has a check state (list items are "checkable" by default).
    const bool checkable = idx.data(Qt::CheckStateRole).isValid();
    if (!d.isValid()) // flat list: no arrows; plain rows still line up with the header text
        return checkable ? 0 : 16;
    const int indent = d.toInt() * ChangeDelegate::kIndent + 16;
    // The style already pads the checkbox: take that back so a checkbox sits at the indent, not after it.
    return checkable ? qMax(0, indent - 18) : indent;
}

} // namespace

bool ChangeDelegate::editorEvent(QEvent *e, QAbstractItemModel *model, const QStyleOptionViewItem &opt, const QModelIndex &idx)
{
    QStyleOptionViewItem o(opt);
    o.rect.setLeft(o.rect.left() + indentOf(idx)); // checkbox hit area follows the indentation
    const QString folder = idx.data(KeyRole).toString();
    if (!folder.isEmpty() && (e->type() == QEvent::MouseButtonRelease || e->type() == QEvent::MouseButtonDblClick)) {
        auto *me = static_cast<QMouseEvent *>(e);
        QStyleOptionViewItem co(o);
        initStyleOption(&co, idx);
        const QWidget *w = opt.widget;
        QStyle *style = w ? w->style() : QApplication::style();
        const QRect check = (idx.flags() & Qt::ItemIsUserCheckable)
                                ? style->subElementRect(QStyle::SE_ItemViewItemCheckIndicator, &co, w)
                                : QRect();
        if (me->button() == Qt::LeftButton && !check.contains(me->position().toPoint())) {
            if (e->type() == QEvent::MouseButtonRelease && onFolderToggled)
                onFolderToggled(folder);
            return true;
        }
    }
    return QStyledItemDelegate::editorEvent(e, model, o, idx);
}

void ChangeDelegate::paint(QPainter *p, const QStyleOptionViewItem &opt, const QModelIndex &idx) const
{
    const ThemeColors &c = Theme::colors();
    const QWidget *w = opt.widget;
    QStyle *style = w ? w->style() : QApplication::style();
    const int indent = indentOf(idx);
    if (indent > 0) {
        // Full-width background first, then the indented row on top of it.
        QStyleOptionViewItem bg(opt);
        initStyleOption(&bg, idx);
        style->drawPrimitive(QStyle::PE_PanelItemViewItem, &bg, p, w);
    }
    QStyleOptionViewItem o(opt);
    initStyleOption(&o, idx);
    o.rect.setLeft(o.rect.left() + indent);
    const QIcon statusIcon = o.icon;
    const QString text = o.text;
    o.text.clear();
    o.icon = QIcon();
    o.features &= ~QStyleOptionViewItem::HasDecoration;
    const bool checkable = o.features & QStyleOptionViewItem::HasCheckIndicator;

    style->drawControl(QStyle::CE_ItemViewItem, &o, p, w); // background + checkbox

    const QString listHeader = idx.data(ListHeaderRole).toString();
    const QString folder = idx.data(KeyRole).toString();
    if (!folder.isEmpty()) {
        // Folder row: arrow, folder icon, name, file count. Changelist row: arrow, bold name, count.
        const bool collapsed = idx.data(CollapsedRole).toBool();
        p->save();
        p->setRenderHint(QPainter::Antialiasing);

        const QRect check = checkable ? style->subElementRect(QStyle::SE_ItemViewItemCheckIndicator, &o, w)
                                      : QRect(o.rect.left(), o.rect.top(), 0, o.rect.height());
        const QPointF a((checkable ? check.left() : o.rect.left()) - 9, o.rect.center().y() + 0.5);
        QPolygonF tri;
        if (collapsed)
            tri << a + QPointF(-2.5, -4.5) << a + QPointF(2.5, 0) << a + QPointF(-2.5, 4.5);
        else
            tri << a + QPointF(-4.5, -2.5) << a + QPointF(4.5, -2.5) << a + QPointF(0, 2.5);
        p->setPen(Qt::NoPen);
        p->setBrush(c.muted);
        p->drawPolygon(tri);
        QRect iconRect(checkable ? check.right() + 8 : o.rect.left(), o.rect.center().y() - 8, 16, 16);
        if (listHeader.isEmpty())
            Icons::get(Icons::Folder, c.warning.isValid() ? c.warning : c.muted).paint(p, iconRect);
        else
            iconRect.setWidth(0);
        QFont nameFont = o.font;
        if (!listHeader.isEmpty())
            nameFont.setBold(true);
        const QFontMetrics fm(o.font);
        const QString count = QString::number(idx.data(CountRole).toInt());
        const int countW = fm.horizontalAdvance(count);
        const QRect countRect(o.rect.right() - countW - 12, o.rect.top(), countW + 2, o.rect.height());
        const QRect nameRect(iconRect.right() + 6, o.rect.top(), countRect.left() - iconRect.right() - 14, o.rect.height());
        p->setFont(nameFont);
        p->setPen(c.text);
        const QFontMetrics nfm(nameFont);
        const QString shown = nfm.elidedText(text, Qt::ElideMiddle, nameRect.width());
        p->drawText(nameRect, Qt::AlignLeft | Qt::AlignVCenter, shown);
        if (!listHeader.isEmpty() && idx.data(ActiveRole).toBool()) {
            const int x = nameRect.left() + nfm.horizontalAdvance(shown) + 8;
            p->setFont(o.font);
            p->setPen(c.accent);
            p->drawText(QRect(x, o.rect.top(), qMax(0, countRect.left() - x), o.rect.height()), Qt::AlignLeft | Qt::AlignVCenter,
                        QCoreApplication::translate("ChangeDelegate", "active"));
        }
        p->setFont(o.font);
        p->setPen(c.muted);
        p->drawText(countRect, Qt::AlignRight | Qt::AlignVCenter, count);
        p->restore();
        return;
    }

    const QRect check = checkable ? style->subElementRect(QStyle::SE_ItemViewItemCheckIndicator, &o, w)
                                  : QRect(o.rect.left(), o.rect.top(), 0, o.rect.height());
    const int iconSize = 16;
    const QRect iconRect(o.rect.right() - iconSize - 10, o.rect.center().y() - iconSize / 2, iconSize, iconSize);
    statusIcon.paint(p, iconRect);

    const int textLeft = checkable ? check.right() + 8 : o.rect.left(); // no checkbox: text starts at the indent
    const QRect textRect(textLeft, o.rect.top(), iconRect.left() - textLeft - 8, o.rect.height());
    p->save();
    p->setFont(o.font);
    const QFontMetrics fm(o.font);
    QString dir, name = text;
    const bool grouped = idx.data(DepthRole).isValid(); // the folder row above already names the folder
    if (grouped && !text.contains(QChar(0x2192))) {
        name = text.mid(text.lastIndexOf(QLatin1Char('/')) + 1);
    } else if (!text.contains(QChar(0x2192))) {
        const int slash = text.lastIndexOf(QLatin1Char('/'));
        if (slash >= 0) {
            dir = text.left(slash + 1);
            name = text.mid(slash + 1);
        }
    }
    const int nameW = fm.horizontalAdvance(name);
    if (nameW >= textRect.width() || dir.isEmpty()) {
        p->setPen(c.text);
        p->drawText(textRect, Qt::AlignLeft | Qt::AlignVCenter, fm.elidedText(dir + name, Qt::ElideMiddle, textRect.width()));
    } else {
        const QString d = fm.elidedText(dir, Qt::ElideMiddle, textRect.width() - nameW);
        const int dW = fm.horizontalAdvance(d);
        p->setPen(c.muted);
        p->drawText(QRect(textRect.left(), textRect.top(), dW, textRect.height()), Qt::AlignLeft | Qt::AlignVCenter, d);
        p->setPen(c.text);
        p->drawText(QRect(textRect.left() + dW, textRect.top(), nameW + 2, textRect.height()), Qt::AlignLeft | Qt::AlignVCenter, name);
    }
    p->restore();
}

ChangesListWidget::ChangesListWidget(QWidget *parent)
    : QListWidget(parent)
{
    setDragEnabled(true);
    setAcceptDrops(true);
    setDragDropMode(QAbstractItemView::DragDrop);
    setDefaultDropAction(Qt::CopyAction); // the list is rebuilt after a drop; never let Qt remove rows
    setDropIndicatorShown(false);
}

QString ChangesListWidget::targetList(const QPoint &pos) const
{
    const QListWidgetItem *it = itemAt(pos);
    return it ? it->data(ChangeDelegate::ListRole).toString() : QString();
}

void ChangesListWidget::dragEnterEvent(QDragEnterEvent *e)
{
    if (e->source() == this) {
        e->setDropAction(Qt::CopyAction);
        e->accept();
    } else {
        e->ignore();
    }
}

void ChangesListWidget::dragMoveEvent(QDragMoveEvent *e)
{
    const QString list = e->source() == this ? targetList(e->position().toPoint()) : QString();
    if (list.isEmpty()) {
        e->ignore();
        return;
    }
    // Highlight the target list's header while hovering over any of its rows.
    for (int i = 0; i < count(); ++i) {
        QListWidgetItem *it = item(i);
        if (!it->data(ChangeDelegate::ListHeaderRole).toString().isEmpty())
            it->setData(Qt::BackgroundRole, it->data(ChangeDelegate::ListHeaderRole).toString() == list
                                                ? QVariant(palette().color(QPalette::Highlight))
                                                : QVariant());
    }
    e->setDropAction(Qt::CopyAction);
    e->accept();
}

void ChangesListWidget::dropEvent(QDropEvent *e)
{
    for (int i = 0; i < count(); ++i)
        item(i)->setData(Qt::BackgroundRole, QVariant());
    const QString list = e->source() == this ? targetList(e->position().toPoint()) : QString();
    QStringList paths;
    for (QListWidgetItem *it : selectedItems())
        if (const QString p = it->data(ChangeDelegate::PathRole).toString(); !p.isEmpty())
            paths << p;
    e->setDropAction(Qt::CopyAction);
    e->accept();
    if (!list.isEmpty() && !paths.isEmpty())
        emit filesDropped(paths, list); // receivers rebuild the list later, not inside the drag
}

// ───────────────────────────── Material tabs ─────────────────────────────

MaterialTabBar::MaterialTabBar(QWidget *parent)
    : QTabBar(parent)
{
    setDrawBase(false);
    setExpanding(true);
    setDocumentMode(true);
    setMouseTracking(true);
    setCursor(Qt::PointingHandCursor);
    m_anim = new QVariantAnimation(this);
    m_anim->setDuration(180);
    m_anim->setEasingCurve(QEasingCurve::OutCubic);
    connect(m_anim, &QVariantAnimation::valueChanged, this, [this](const QVariant &v) {
        m_indicator = v.toRectF();
        update();
    });
    connect(this, &QTabBar::currentChanged, this, [this](int i) {
        const QRectF target = indicatorRect(i);
        if (m_indicator.isNull() || !isVisible()) {
            m_indicator = target;
            update();
            return;
        }
        m_anim->stop();
        m_anim->setStartValue(m_indicator);
        m_anim->setEndValue(target);
        m_anim->start();
    });
}

void MaterialTabBar::splitLabel(const QString &text, QString *label, QString *badge) const
{
    static const QRegularExpression re(QStringLiteral("^(.*\\S)\\s*\\((\\d+)\\)$"));
    const auto m = re.match(text);
    *label = m.hasMatch() ? m.captured(1) : text;
    *badge = m.hasMatch() ? m.captured(2) : QString();
}

QSize MaterialTabBar::tabSizeHint(int index) const
{
    QString label, badge;
    splitLabel(tabText(index), &label, &badge);
    QFont f = font();
    f.setWeight(QFont::DemiBold);
    const QFontMetrics fm(f);
    int w = fm.horizontalAdvance(label) + 48;
    if (!badge.isEmpty())
        w += fm.horizontalAdvance(badge) + 18;
    return QSize(w, 46);
}

QSize MaterialTabBar::minimumTabSizeHint(int index) const
{
    return tabSizeHint(index);
}

QRectF MaterialTabBar::indicatorRect(int index) const
{
    if (index < 0 || index >= count())
        return {};
    const QRect r = tabRect(index);
    QString label, badge;
    splitLabel(tabText(index), &label, &badge);
    QFont f = font();
    f.setWeight(QFont::DemiBold);
    const QFontMetrics fm(f);
    qreal w = fm.horizontalAdvance(label);
    if (!badge.isEmpty())
        w += fm.horizontalAdvance(badge) + 18;
    w = qMax<qreal>(w, 24);
    return QRectF(r.center().x() - w / 2 + 0.5, r.bottom() - 2, w, 3);
}

void MaterialTabBar::paintEvent(QPaintEvent *)
{
    const ThemeColors &c = Theme::colors();
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing);
    p.fillRect(rect(), c.panel);

    QFont f = font();
    f.setWeight(QFont::DemiBold);
    QFont badgeFont = font();
    badgeFont.setPointSizeF(font().pointSizeF() * 0.82);
    badgeFont.setWeight(QFont::DemiBold);
    const QFontMetrics fm(f), bfm(badgeFont);

    for (int i = 0; i < count(); ++i) {
        const QRect r = tabRect(i);
        const bool active = i == currentIndex();
        if (i == m_hover && isTabEnabled(i)) {
            QColor layer = active ? c.accent : c.text;
            layer.setAlpha(20); // 8 % state layer
            p.fillRect(r, layer);
        }
        QString label, badge;
        splitLabel(tabText(i), &label, &badge);
        const int labelW = fm.horizontalAdvance(label);
        const int badgeW = badge.isEmpty() ? 0 : qMax(bfm.horizontalAdvance(badge) + 10, bfm.height() + 2);
        const int total = labelW + (badge.isEmpty() ? 0 : badgeW + 8);
        const int x = r.center().x() - total / 2;
        p.setFont(f);
        p.setPen(!isTabEnabled(i) ? c.border : active ? c.accent : c.muted);
        p.drawText(QRect(x, r.top(), labelW + 2, r.height() - 2), Qt::AlignLeft | Qt::AlignVCenter, label);
        if (!badge.isEmpty()) {
            const QRectF b(x + labelW + 8, r.center().y() - (bfm.height() + 2) / 2.0 - 1, badgeW, bfm.height() + 2);
            p.setPen(Qt::NoPen);
            p.setBrush(active ? c.accent : c.selection);
            p.drawRoundedRect(b, b.height() / 2, b.height() / 2);
            p.setFont(badgeFont);
            p.setPen(active ? c.accentText : c.text);
            p.drawText(b, Qt::AlignCenter, badge);
        }
    }

    // Divider under the whole bar, then the active indicator on top of it.
    p.fillRect(QRect(0, height() - 1, width(), 1), c.border);
    QRectF ind = m_indicator.isNull() || m_anim->state() != QAbstractAnimation::Running ? indicatorRect(currentIndex()) : m_indicator;
    if (!ind.isNull()) {
        QPainterPath path;
        path.addRoundedRect(ind.adjusted(0, 0, 0, 3), 3, 3); // only the top corners show
        p.save();
        p.setClipRect(QRectF(ind.left() - 1, ind.top(), ind.width() + 2, ind.height()));
        p.fillPath(path, c.accent);
        p.restore();
    }
}

void MaterialTabBar::mouseMoveEvent(QMouseEvent *e)
{
    const int h = tabAt(e->position().toPoint());
    if (h != m_hover) {
        m_hover = h;
        update();
    }
    QTabBar::mouseMoveEvent(e);
}

void MaterialTabBar::leaveEvent(QEvent *e)
{
    m_hover = -1;
    update();
    QTabBar::leaveEvent(e);
}

MaterialTabWidget::MaterialTabWidget(QWidget *parent)
    : QTabWidget(parent)
{
    setTabBar(new MaterialTabBar(this));
    setDocumentMode(true);
}
