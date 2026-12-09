#pragma once

#include <QList>
#include <QObject>
#include <QPointer>
#include <QQmlEngine>
#include <QQuickItem>

namespace speecher {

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
