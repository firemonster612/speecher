#pragma once

// Controls' two C++ types for a ListView: Reuse, for the rows it reuses, and
// ShownOrder, which stacks what it builds in the order it shows it.

#include <QList>
#include <QObject>
#include <QPointer>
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

// Keeps what a ListView has built stacked in the order it shows it: its
// header, its rows by index, then its footer. Tab goes through an item's
// children in their stacking order, and a ListView stacks what it builds in
// the order it builds it: a page's list can build its first rows before its
// header, and a row it reuses stays where it was first built. It restacks
// once the list has built, shown, hidden or moved rows; a row the list keeps
// to reuse, hidden, stays where it is.
//   ShownOrder { list: listView }
class ShownOrder : public QObject {
    Q_OBJECT
    QML_ELEMENT
    Q_PROPERTY(QQuickItem *list READ list WRITE setList NOTIFY listChanged)

public:
    using QObject::QObject;

    QQuickItem *list() const { return m_list; }
    void setList(QQuickItem *list);

signals:
    void listChanged();

private slots:
    void followModel();

private:
    void schedule();
    void restack();

    QPointer<QQuickItem> m_list;
    QList<QMetaObject::Connection> m_following;
    QMetaObject::Connection m_model;
    bool m_scheduled = false;
};

} // namespace speecher
