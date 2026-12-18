#pragma once

#include "Icons.h"

#include <QAbstractButton>
#include <QFrame>
#include <QStyledItemDelegate>

class QLineEdit;
class QListWidget;
class QLabel;
class QVBoxLayout;

// Big two-line button used in the top bar ("Current branch / main").
class HeaderButton : public QAbstractButton
{
    Q_OBJECT
public:
    explicit HeaderButton(Icons::Kind icon, QWidget *parent = nullptr);

    void setIconKind(Icons::Kind k);
    void setTitle(const QString &t);
    void setSubtitle(const QString &s);
    void setSubtitleOnTop(bool top) { m_subtitleOnTop = top; update(); }
    void setShowArrow(bool show) { m_showArrow = show; update(); }

    QSize sizeHint() const override;

protected:
    void paintEvent(QPaintEvent *) override;
    void enterEvent(QEnterEvent *) override { update(); }
    void leaveEvent(QEvent *) override { update(); }

private:
    Icons::Kind m_icon;
    QString m_title;
    QString m_subtitle;
    bool m_subtitleOnTop = true;
    bool m_showArrow = true;
};

// Popup with a filter box and a list (repository / branch pickers).
class PopupList : public QFrame
{
    Q_OBJECT
public:
    struct Item
    {
        QString text;
        QString data;
        QString tooltip;
        bool current = false;
    };

    explicit PopupList(const QString &title, QWidget *parent = nullptr);

    void setItems(const QList<Item> &items);
    void addFooterButton(const QString &text, Icons::Kind icon, std::function<void()> fn);
    void popup(QWidget *anchor);

signals:
    void activated(const QString &data);

protected:
    bool eventFilter(QObject *o, QEvent *e) override;

private:
    void applyFilter();
    void activateRow(int row);

    QLabel *m_title = nullptr;
    QLineEdit *m_filter = nullptr;
    QListWidget *m_list = nullptr;
    QVBoxLayout *m_footer = nullptr;
};

// History list: subject on top, author · time below, short SHA on the right.
class CommitDelegate : public QStyledItemDelegate
{
public:
    enum Roles { ShaRole = Qt::UserRole, AuthorRole = Qt::UserRole + 2, TimeRole, ShortShaRole, RefsRole = Qt::UserRole + 8 };
    using QStyledItemDelegate::QStyledItemDelegate;
    void paint(QPainter *p, const QStyleOptionViewItem &opt, const QModelIndex &idx) const override;
    QSize sizeHint(const QStyleOptionViewItem &opt, const QModelIndex &idx) const override;
};

// Changed-file rows: checkbox, dimmed directory + file name, status badge on the right.
class ChangeDelegate : public QStyledItemDelegate
{
public:
    enum Roles { StatusIconRole = Qt::UserRole + 5 };
    using QStyledItemDelegate::QStyledItemDelegate;
    void paint(QPainter *p, const QStyleOptionViewItem &opt, const QModelIndex &idx) const override;
    QSize sizeHint(const QStyleOptionViewItem &opt, const QModelIndex &idx) const override;
};
