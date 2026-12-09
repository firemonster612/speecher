#pragma once

#include <QObject>
#include <QQmlEngine>
#include <QQuickItem>

namespace speecher {

// For a list's row the list keeps to reuse, and reuses for another entry.
//   ListView.onPooled: Reuse.pooled(row)
//   ListView.onReused: Reuse.reused(row)
class Reuse : public QObject {
    Q_OBJECT
    QML_ELEMENT
    QML_SINGLETON

public:
    using QObject::QObject;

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
