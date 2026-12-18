#include "Widgets.h"

#include "Theme.h"

#include <QApplication>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QMimeData>
#include <QMouseEvent>
#include <QListWidget>
#include <QPainter>
#include <QPushButton>
#include <QScreen>
#include <QVBoxLayout>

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
    if (isDown() || isChecked())
        p.fillRect(rect(), c.selection);
    else if (hot)
        p.fillRect(rect(), c.hover);
    p.fillRect(QRect(width() - 1, 0, 1, height()), c.border);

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

PopupList::PopupList(const QString &title, QWidget *parent)
    : QFrame(parent, Qt::Popup)
{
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
}

void PopupList::setItems(const QList<Item> &items)
{
    m_list->clear();
    const ThemeColors &c = Theme::colors();
    for (const Item &i : items) {
        auto *it = new QListWidgetItem(i.text, m_list);
        it->setData(Qt::UserRole, i.data);
        it->setToolTip(i.tooltip);
        if (i.current) {
            QFont f = it->font();
            f.setBold(true);
            it->setFont(f);
            it->setIcon(Icons::get(Icons::Check, c.accent));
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
    const int rowH = m_list->sizeHintForRow(0) > 0 ? m_list->sizeHintForRow(0) : 30;
    m_list->setFixedHeight(rows * rowH + 6);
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
        if (m_list->item(i)->font().bold()) {
            m_list->setCurrentRow(i);
            m_list->scrollToItem(m_list->item(i), QAbstractItemView::PositionAtCenter);
        }
}

void PopupList::applyFilter()
{
    const QString f = m_filter->text().trimmed();
    int firstVisible = -1;
    for (int i = 0; i < m_list->count(); ++i) {
        QListWidgetItem *it = m_list->item(i);
        const bool show = f.isEmpty() || it->text().contains(f, Qt::CaseInsensitive);
        it->setHidden(!show);
        if (show && firstVisible < 0)
            firstVisible = i;
    }
    if (!f.isEmpty() && firstVisible >= 0)
        m_list->setCurrentRow(firstVisible);
}

void PopupList::activateRow(int row)
{
    QListWidgetItem *it = m_list->item(row);
    if (!it || it->isHidden())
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

void CommitDelegate::paint(QPainter *p, const QStyleOptionViewItem &opt, const QModelIndex &idx) const
{
    const ThemeColors &c = Theme::colors();
    p->save();
    p->setRenderHint(QPainter::Antialiasing);
    const QRect r = opt.rect;
    if (opt.state & QStyle::State_Selected)
        p->fillRect(r, c.selection);
    else if (opt.state & QStyle::State_MouseOver)
        p->fillRect(r, c.hover);
    p->fillRect(QRect(r.left(), r.bottom(), r.width(), 1), c.border);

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
    const int shaW = fmSha.horizontalAdvance(sha) + 12;
    const int top = r.top() + 9;

    // SHA chip
    const QRect chip(r.right() - pad - shaW, top + (fmSub.height() - fmSha.height() - 4) / 2, shaW, fmSha.height() + 4);
    QColor chipBg = c.border;
    chipBg.setAlpha(c.dark ? 160 : 110);
    p->setPen(Qt::NoPen);
    p->setBrush(chipBg);
    p->drawRoundedRect(chip, 4, 4);
    p->setFont(shaFont);
    p->setPen(c.muted);
    p->drawText(chip, Qt::AlignCenter, sha);

    const int textW = chip.left() - r.left() - pad - 8;
    p->setFont(subjectFont);
    p->setPen(c.text);
    p->drawText(QRect(r.left() + pad, top, textW, fmSub.height()), Qt::AlignLeft | Qt::AlignVCenter,
                fmSub.elidedText(subject, Qt::ElideRight, textW));

    // Branch / tag chips, right-aligned on the second line.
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
        const int w = qMin(fmMeta.horizontalAdvance(ref) + 12, 160);
        if (chipsLeft - w < r.left() + pad + 80)
            break;
        const QRect refChip(chipsLeft - w, line2, w, fmMeta.height());
        QColor bg = isTag ? c.warning : c.accent;
        bg.setAlpha(c.dark ? 60 : 40);
        p->setPen(Qt::NoPen);
        p->setBrush(bg);
        p->drawRoundedRect(refChip, 4, 4);
        p->setPen(isTag ? c.warning : c.accent);
        p->drawText(refChip, Qt::AlignCenter, fmMeta.elidedText(ref, Qt::ElideMiddle, w - 8));
        chipsLeft = refChip.left() - 4;
    }

    p->setFont(metaFont);
    p->setPen(c.muted);
    const QString meta = author + QStringLiteral("  \u2022  ") + time;
    const int metaW = chipsLeft - r.left() - pad - 4;
    p->drawText(QRect(r.left() + pad, top + fmSub.height() + 3, metaW, fmMeta.height()), Qt::AlignLeft | Qt::AlignVCenter,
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
    return d.isValid() ? d.toInt() * ChangeDelegate::kIndent + 14 : 0; // +14: room for the folder arrows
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
        const QPointF a(o.rect.left() - 8, o.rect.center().y() + 0.5);
        QPolygonF tri;
        if (collapsed)
            tri << a + QPointF(-2.5, -4.5) << a + QPointF(2.5, 0) << a + QPointF(-2.5, 4.5);
        else
            tri << a + QPointF(-4.5, -2.5) << a + QPointF(4.5, -2.5) << a + QPointF(0, 2.5);
        p->setPen(Qt::NoPen);
        p->setBrush(c.muted);
        p->drawPolygon(tri);
        const QRect check = checkable ? style->subElementRect(QStyle::SE_ItemViewItemCheckIndicator, &o, w)
                                      : QRect(o.rect.left(), o.rect.top(), 0, o.rect.height());
        QRect iconRect(check.right() + (checkable ? 8 : 4), o.rect.center().y() - 8, 16, 16);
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

    const QRect textRect(check.right() + 8, o.rect.top(), iconRect.left() - check.right() - 16, o.rect.height());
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
