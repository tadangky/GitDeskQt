#pragma once

#include "ui/Icons.h"

#include <QAbstractButton>
#include <QFrame>
#include <QListWidget>
#include <QTabBar>
#include <QTabWidget>
#include <QStyledItemDelegate>

#include <functional>
#include <optional>

class QLineEdit;
class QListWidget;
class QLabel;
class QMessageBox;
class QVBoxLayout;

// Shows git / server output in a message box as plain text. Long output is shortened, with the full text
// under "Show Details…", so the box and its buttons always fit on the screen.
void setOutputText(QMessageBox &box, const QString &text, const QString &intro = QString());

// Big two-line button used in the top bar ("Current branch / main").
class HeaderButton : public QAbstractButton
{
    Q_OBJECT
public:
    explicit HeaderButton(Icons::Kind icon, QWidget *parent = nullptr);

    void setIconKind(Icons::Kind k);
    void setTitle(const QString &t);
    QString title() const { return m_title; }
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
        QString note = {};                      // muted, on the right
        std::optional<Icons::Kind> icon = {};   // the current item shows a check mark instead
        bool header = false;                    // title of a group: cannot be picked, hidden when the filter empties the group
    };

    explicit PopupList(const QString &title, QWidget *parent = nullptr);

    void setItems(const QList<Item> &items);
    void addFooterButton(const QString &text, Icons::Kind icon, std::function<void()> fn);
    void popup(QWidget *anchor);

signals:
    void activated(const QString &data);
    void itemMenuRequested(const QString &data, const QPoint &globalPos); // right-click on a row; the popup stays open

protected:
    void paintEvent(QPaintEvent *e) override;
    bool eventFilter(QObject *o, QEvent *e) override;

private:
    void applyFilter();
    void activateRow(int row);

    QLabel *m_title = nullptr;
    QLineEdit *m_filter = nullptr;
    QListWidget *m_list = nullptr;
    QVBoxLayout *m_footer = nullptr;
};

struct CommitInfo;
QListWidgetItem *makeCommitItem(const CommitInfo &c); // a row for CommitDelegate, not in a list yet

// History list: subject on top, author · date and time below, short SHA on the right; the branch graph
// (GraphRole) on the left when the history has more than one line.
class CommitDelegate : public QStyledItemDelegate
{
public:
    enum Roles { ShaRole = Qt::UserRole, AuthorRole = Qt::UserRole + 2, TimeRole, ShortShaRole, RefsRole = Qt::UserRole + 8, DateRole, GraphRole };
    using QStyledItemDelegate::QStyledItemDelegate;
    void paint(QPainter *p, const QStyleOptionViewItem &opt, const QModelIndex &idx) const override;
    QSize sizeHint(const QStyleOptionViewItem &opt, const QModelIndex &idx) const override;
};

// Changed-file rows: checkbox, dimmed directory + file name, status badge on the right.
// File rows (status icon on the right, folder part muted) and, in the "group by folder" view,
// collapsible folder rows. Rows are indented by DepthRole; a flat list leaves it unset.
class ChangeDelegate : public QStyledItemDelegate
{
public:
    enum Roles {
        StatusIconRole = Qt::UserRole + 5,
        FolderRole = Qt::UserRole + 20,    // folder rows: the folder path ("src/ui")
        DepthRole = Qt::UserRole + 21,     // indentation level; unset = flat list
        ParentRole = Qt::UserRole + 22,    // grouped rows: path of the folder row they sit under
        CountRole = Qt::UserRole + 23,     // folder rows: number of files below
        CollapsedRole = Qt::UserRole + 24, // folder rows: children hidden
        KeyRole = Qt::UserRole + 25,       // group rows (folder or changelist): unique collapse key
        ListRole = Qt::UserRole + 26,      // changelist the row belongs to (when changelists are shown)
        ListHeaderRole = Qt::UserRole + 27, // changelist header rows: the list's name
        ActiveRole = Qt::UserRole + 28,    // changelist header rows: the active list
        PathRole = Qt::UserRole + 29,      // file rows of the changes list: the file path
    };
    static constexpr int kIndent = 22;
    using QStyledItemDelegate::QStyledItemDelegate;
    void paint(QPainter *p, const QStyleOptionViewItem &opt, const QModelIndex &idx) const override;
    QSize sizeHint(const QStyleOptionViewItem &opt, const QModelIndex &idx) const override;
    bool editorEvent(QEvent *e, QAbstractItemModel *model, const QStyleOptionViewItem &opt, const QModelIndex &idx) override;

    std::function<void(const QString &key)> onFolderToggled; // click on a group row (not its checkbox)
};

// The changes list: files can be dragged onto another changelist (any row of that list).
class ChangesListWidget : public QListWidget
{
    Q_OBJECT
public:
    explicit ChangesListWidget(QWidget *parent = nullptr);

signals:
    void filesDropped(const QStringList &paths, const QString &list);

protected:
    void dragEnterEvent(QDragEnterEvent *e) override;
    void dragMoveEvent(QDragMoveEvent *e) override;
    void dropEvent(QDropEvent *e) override;

private:
    QString targetList(const QPoint &pos) const;
};

// Material 3 primary tabs: fixed, equal-width tabs; label in primary when active; a 3 px indicator as
// wide as the label (rounded top corners) that slides between tabs; full-tab hover state layer; a thin
// divider under the bar. A trailing "(n)" in a tab's text is drawn as a count badge.
class MaterialTabBar : public QTabBar
{
    Q_OBJECT
public:
    explicit MaterialTabBar(QWidget *parent = nullptr);

protected:
    QSize tabSizeHint(int index) const override;
    QSize minimumTabSizeHint(int index) const override;
    void paintEvent(QPaintEvent *e) override;
    void mouseMoveEvent(QMouseEvent *e) override;
    void leaveEvent(QEvent *e) override;

private:
    QRectF indicatorRect(int index) const;
    void splitLabel(const QString &text, QString *label, QString *badge) const;

    int m_hover = -1;
    QRectF m_indicator; // animated
    class QVariantAnimation *m_anim = nullptr;
};

class MaterialTabWidget : public QTabWidget
{
    Q_OBJECT
public:
    explicit MaterialTabWidget(QWidget *parent = nullptr);
};
