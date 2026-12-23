#include "mainwindow/MainWindowShared.h"

#include "ui/Widgets.h"

#include <QFile>
#include <QListWidget>
#include <QSet>
#include <algorithm>

void fillFileList(QListWidget *list, const QStringList &paths, bool grouped, const QSet<QString> &collapsed,
                  bool checkableFolders, const std::function<QListWidgetItem *(int)> &makeItem,
                  const QString &scope, int baseDepth, bool hiddenBase)
{
    const QString scopeKey = scope.isEmpty() ? QString() : QStringLiteral("\x01%1\x01").arg(scope);
    auto tag = [&](QListWidgetItem *item) {
        if (!scope.isEmpty())
            item->setData(ChangeDelegate::ListRole, scope);
    };
    if (!grouped) {
        for (int i = 0; i < paths.size(); ++i) {
            QListWidgetItem *item = makeItem(i);
            tag(item);
            if (baseDepth >= 0) {
                item->setData(kRoleDepth, baseDepth + 1);
                item->setData(kRoleParent, scopeKey);
            }
            list->addItem(item);
            item->setHidden(hiddenBase);
        }
        return;
    }
    struct Node
    {
        QMap<QString, Node> dirs;
        QVector<int> files;
        int total = 0;
    };
    Node root;
    for (int i = 0; i < paths.size(); ++i) {
        QStringList parts = paths[i].split(QLatin1Char('/'), Qt::SkipEmptyParts);
        if (!parts.isEmpty())
            parts.removeLast();
        Node *n = &root;
        ++n->total;
        for (const QString &part : std::as_const(parts)) {
            n = &n->dirs[part];
            ++n->total;
        }
        n->files.append(i);
    }
    std::function<void(Node &)> sortFiles = [&](Node &n) {
        std::sort(n.files.begin(), n.files.end(),
                  [&](int a, int b) { return paths[a].compare(paths[b], Qt::CaseInsensitive) < 0; });
        for (Node &d : n.dirs)
            sortFiles(d);
    };
    sortFiles(root);
    std::function<void(const Node &, const QString &, int, bool)> emitNode = [&](const Node &node, const QString &prefix,
                                                                                    int depth, bool hidden) {
        const QString parentKey = prefix.isEmpty() ? scopeKey : scopeKey + prefix;
        for (auto it = node.dirs.cbegin(); it != node.dirs.cend(); ++it) {
            QString name = it.key();
            const Node *child = &it.value();
            while (child->files.isEmpty() && child->dirs.size() == 1) { // compact single-child chains
                name += QLatin1Char('/') + child->dirs.firstKey();
                child = &child->dirs.first();
            }
            const QString path = prefix.isEmpty() ? name : prefix + QLatin1Char('/') + name;
            const QString key = scopeKey + path;
            const bool isCollapsed = collapsed.contains(key);
            auto *row = new QListWidgetItem(name);
            row->setData(kRoleIndex, -1);
            row->setData(kRoleFolder, path);
            row->setData(ChangeDelegate::KeyRole, key);
            row->setData(kRoleDepth, depth);
            row->setData(kRoleParent, parentKey);
            row->setData(ChangeDelegate::CountRole, child->total);
            row->setData(ChangeDelegate::CollapsedRole, isCollapsed);
            row->setToolTip(path + QLatin1Char('/'));
            row->setFlags(Qt::ItemIsEnabled | (checkableFolders ? Qt::ItemIsUserCheckable : Qt::NoItemFlags));
            if (checkableFolders)
                row->setCheckState(Qt::Checked);
            tag(row);
            list->addItem(row);
            row->setHidden(hidden);
            emitNode(*child, path, depth + 1, hidden || isCollapsed);
        }
        for (int i : node.files) {
            QListWidgetItem *item = makeItem(i);
            item->setData(kRoleDepth, depth);
            item->setData(kRoleParent, parentKey);
            tag(item);
            list->addItem(item);
            item->setHidden(hidden);
        }
    };
    emitNode(root, QString(), baseDepth + 1, hiddenBase);
}

void applyCollapsed(QListWidget *list, const QSet<QString> &collapsed)
{
    auto under = [&](const QString &parent) {
        for (const QString &f : collapsed) {
            if (parent == f || parent.startsWith(f + QLatin1Char('/')))
                return true;
            if (f.endsWith(QChar(1)) && parent.startsWith(f)) // a collapsed changelist hides all of it
                return true;
        }
        return false;
    };
    for (int i = 0; i < list->count(); ++i) {
        QListWidgetItem *it = list->item(i);
        if (!it->data(kRoleDepth).isValid())
            continue;
        if (it->data(ChangeDelegate::ListHeaderRole).toString().isEmpty())
            it->setHidden(under(it->data(kRoleParent).toString()));
        const QString key = it->data(ChangeDelegate::KeyRole).toString();
        if (!key.isEmpty())
            it->setData(ChangeDelegate::CollapsedRole, collapsed.contains(key));
    }
}

static constexpr qint64 kMaxUntrackedPreview = 2 * 1024 * 1024;

QString displayPath(const FileChange &c)
{
    if (!c.origPath.isEmpty())
        return c.origPath + QStringLiteral("  \u2192  ") + c.path;
    return c.path;
}

QString untrackedAsDiff(const QString &absPath, const QString &relPath)
{
    QFile f(absPath);
    if (!f.open(QIODevice::ReadOnly))
        return QObject::tr("new file: %1\n\n(cannot read file)").arg(relPath);
    if (f.size() > kMaxUntrackedPreview)
        return QObject::tr("new file: %1\n\n(file too large to preview: %2 KB)").arg(relPath).arg(f.size() / 1024);
    const QByteArray data = f.readAll();
    if (data.left(8000).contains('\0'))
        return QObject::tr("new file: %1\n\nBinary file").arg(relPath);
    QString text = QString::fromUtf8(data);
    text.replace(QStringLiteral("\r\n"), QStringLiteral("\n"));
    QStringList lines = text.split(QLatin1Char('\n'));
    if (!lines.isEmpty() && lines.last().isEmpty())
        lines.removeLast();
    QString out = QStringLiteral("new file: %1\n@@ -0,0 +1,%2 @@\n").arg(relPath).arg(lines.size());
    out.reserve(out.size() + text.size() + lines.size() + 16);
    for (const QString &l : lines) {
        out += QLatin1Char('+');
        out += l;
        out += QLatin1Char('\n');
    }
    return out;
}

bool optionLike(const QString &name)
{
    return name.startsWith(QLatin1Char('-'));
}

QString conflictAsDiff(const QString &absPath, const QString &relPath, bool rebase)
{
    QFile f(absPath);
    if (!f.exists())
        return QObject::tr("diff --cc %1\n\n(the file was deleted on one side; right-click it to choose a version)").arg(relPath);
    if (!f.open(QIODevice::ReadOnly))
        return QObject::tr("diff --cc %1\n\n(cannot read file)").arg(relPath);
    if (f.size() > kMaxUntrackedPreview)
        return QObject::tr("diff --cc %1\n\n(file too large to preview)").arg(relPath);
    QString text = QString::fromUtf8(f.readAll());
    text.replace(QStringLiteral("\r\n"), QStringLiteral("\n"));
    QStringList lines = text.split(QLatin1Char('\n'));
    if (!lines.isEmpty() && lines.last().isEmpty())
        lines.removeLast();
    enum { Normal, Ours, Base, Theirs } state = Normal;
    QString body;
    int oldCount = 0, newCount = 0;
    for (const QString &l : std::as_const(lines)) {
        QChar prefix = QLatin1Char(' ');
        if (l.startsWith(QLatin1String("<<<<<<<"))) {
            state = Ours;
        } else if (l.startsWith(QLatin1String("|||||||")) && state == Ours) {
            state = Base;
        } else if (l.startsWith(QLatin1String("=======")) && state != Normal) {
            state = Theirs;
        } else if (l.startsWith(QLatin1String(">>>>>>>")) && state == Theirs) {
            state = Normal;
        } else if (state == Ours) {
            prefix = QLatin1Char('-');
        } else if (state == Theirs) {
            prefix = QLatin1Char('+');
        }
        if (prefix != QLatin1Char('+'))
            ++oldCount;
        if (prefix != QLatin1Char('-'))
            ++newCount;
        body += prefix + l + QLatin1Char('\n');
    }
    const QString legend = rebase ? QObject::tr("red = upstream (ours), green = commit being applied (theirs)")
                                  : QObject::tr("red = current branch (ours), green = incoming (theirs)");
    return QStringLiteral("diff --cc %1\n@@ -1,%2 +1,%3 @@ conflict: %4\n").arg(relPath).arg(oldCount).arg(newCount).arg(legend) + body;
}

QString fileManagerName()
{
#if defined(Q_OS_WIN)
    return QObject::tr("Show in Explorer");
#elif defined(Q_OS_MACOS)
    return QObject::tr("Show in Finder");
#else
    return QObject::tr("Open in file manager");
#endif
}

QString shellQuote(const QString &s)
{
    QString q = s;
    q.replace(QLatin1Char('\''), QLatin1String("'\\''"));
    return QLatin1Char('\'') + q + QLatin1Char('\'');
}

QStringList splitMessage(const QString &msg)
{
    const QString m = msg.trimmed();
    const qsizetype nl = m.indexOf(QLatin1Char('\n'));
    if (nl < 0)
        return {m, QString()};
    return {m.left(nl).trimmed(), m.mid(nl + 1).trimmed()};
}
