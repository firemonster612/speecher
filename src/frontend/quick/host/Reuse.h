#pragma once

#include <QObject>
#include <QQmlEngine>
#include <QQuickItem>

namespace speecher {

// For a list's row: laid out as the list builds it, and kept to reuse and
// reused for another entry.
//   Component.onCompleted: Reuse.layOut(row)
//   ListView.onPooled: Reuse.pooled(row)
//   ListView.onReused: Reuse.reused(row)
class Reuse : public QObject {
    Q_OBJECT
    QML_ELEMENT
    QML_SINGLETON

public:
    using QObject::QObject;

    // Places what the Columns and Rows under row hold, innermost first, so
    // row has its own height as the list places it. A positioner places its
    // children only as the window polishes, after the list has placed the
    // row by the height it had then: rows that look short at first have the
    // list build many more than it shows.
    Q_INVOKABLE void layOut(QQuickItem *row);
    // Sets row aside while the list keeps it to reuse: hidden, so Tab passes
    // it by. Qt 6.11's ListView only culls a pooled row, which leaves it in
    // the Tab order where it was.
    Q_INVOKABLE void pooled(QQuickItem *row);
    // Shows row again for the entry it shows now, everything under it
    // straight to its state for that entry, with no animation: each item
    // with a snap() function, such as a Reveal, snaps, and each Behavior,
    // such as a colour's ease, ends at its value. Only C++ reaches a
    // Behavior, which is no item and no entry of an item's data.
    Q_INVOKABLE void reused(QQuickItem *row);
};

} // namespace speecher
