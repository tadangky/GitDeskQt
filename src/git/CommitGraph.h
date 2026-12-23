#pragma once

#include "git/GitTypes.h"

#include <QMetaType>
#include <QVector>

// One row of the branch graph drawn next to the commits of the History list.
struct GraphRow
{
    struct Line
    {
        int from = 0;     // lane at the top edge (or of the commit, for lines that start at it)
        int to = 0;       // lane of the commit (lines that end at it) or at the bottom edge
        int color = 0;    // index into the palette, wraps around
        enum Part : quint8 { Through, IntoCommit, OutOfCommit } part = Through;
    };
    int lane = 0;         // where the commit's dot is
    int color = 0;
    int width = 1;        // lanes in use on this row
    bool merge = false;
    QVector<Line> lines;
};
Q_DECLARE_METATYPE(GraphRow)

// Lays out the lanes for a newest-first commit list. A line history gets one lane.
// Returns one row per commit; *lanes is the largest width.
QVector<GraphRow> buildCommitGraph(const QVector<CommitInfo> &commits, int *lanes = nullptr);
