#include "git/CommitGraph.h"

#include <QSet>

QVector<GraphRow> buildCommitGraph(const QVector<CommitInfo> &commits, int *lanes)
{
    struct Lane
    {
        QString sha; // the commit this line leads to; empty = free
        int color = 0;
    };
    QVector<Lane> open;
    QVector<GraphRow> rows;
    rows.reserve(commits.size());
    QSet<QString> seen;
    int nextColor = 0;
    int widest = 0;

    auto freeLane = [&open] {
        for (int i = 0; i < open.size(); ++i)
            if (open[i].sha.isEmpty())
                return i;
        open.append(Lane());
        return int(open.size()) - 1;
    };
    auto laneOf = [&open](const QString &sha) {
        for (int i = 0; i < open.size(); ++i)
            if (open[i].sha == sha)
                return i;
        return -1;
    };

    for (const CommitInfo &c : commits) {
        GraphRow row;
        row.merge = c.parents.size() > 1;
        row.lane = laneOf(c.sha);
        const bool tip = row.lane < 0; // nothing above leads here
        if (tip) {
            row.lane = freeLane();
            open[row.lane].color = nextColor++;
        }
        row.color = open[row.lane].color;
        int last = row.lane;
        for (int i = 0; i < open.size(); ++i) {
            if (open[i].sha.isEmpty())
                continue;
            last = qMax(last, i);
            if (open[i].sha == c.sha) {
                row.lines.append({i, row.lane, open[i].color, GraphRow::Line::IntoCommit});
                open[i].sha.clear();
            } else {
                row.lines.append({i, i, open[i].color, GraphRow::Line::Through});
            }
        }
        seen.insert(c.sha);
        bool laneTaken = false; // the first new parent goes on straight below the commit
        for (const QString &parent : c.parents) {
            if (seen.contains(parent))
                continue; // out of order (clock skew): it is already drawn above
            int to = laneOf(parent);
            if (to < 0) {
                if (!laneTaken) {
                    to = row.lane;
                    laneTaken = true;
                    open[to] = {parent, row.color};
                } else {
                    to = freeLane();
                    open[to] = {parent, nextColor++};
                }
            }
            last = qMax(last, to);
            row.lines.append({row.lane, to, to == row.lane ? row.color : open[to].color, GraphRow::Line::OutOfCommit});
        }
        while (!open.isEmpty() && open.last().sha.isEmpty())
            open.removeLast();
        row.width = last + 1;
        widest = qMax(widest, row.width);
        rows.append(row);
    }
    if (lanes)
        *lanes = widest;
    return rows;
}
