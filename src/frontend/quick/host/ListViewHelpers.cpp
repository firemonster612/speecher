#include "ListViewHelpers.h"

#include <QAbstractItemModel>

#include <algorithm>

namespace speecher {

void Reuse::layOut(QQuickItem *row)
{
    for (QQuickItem *child : row->childItems()) {
        layOut(child);
    }
    if (row->inherits("QQuickBasePositioner")) {
        row->ensurePolished();
    }
}

void Reuse::pooled(QQuickItem *row)
{
    row->setVisible(false);
}

void Reuse::reused(QQuickItem *row)
{
    row->setVisible(true);
}

void ShownOrder::setList(QQuickItem *list)
{
    if (list == m_list) {
        return;
    }
    for (const QMetaObject::Connection &connection : std::as_const(m_following)) {
        disconnect(connection);
    }
    m_following.clear();
    disconnect(m_model);
    m_list = list;
    auto *content = list ? list->property("contentItem").value<QQuickItem *>() : nullptr;
    if (content) {
        m_following = {
            connect(content, &QQuickItem::childrenChanged, this, &ShownOrder::schedule),
            connect(content, &QQuickItem::visibleChildrenChanged, this, &ShownOrder::schedule),
            connect(list, SIGNAL(modelChanged()), this, SLOT(followModel())),
        };
        followModel();
        schedule();
    }
    emit listChanged();
}

void ShownOrder::followModel()
{
    disconnect(m_model);
    auto *model = m_list ? qobject_cast<QAbstractItemModel *>(m_list->property("model").value<QObject *>()) : nullptr;
    if (model) {
        m_model = connect(model, &QAbstractItemModel::rowsMoved, this, &ShownOrder::schedule);
    }
}

void ShownOrder::schedule()
{
    if (!m_scheduled) {
        m_scheduled = true;
        QMetaObject::invokeMethod(this, &ShownOrder::restack, Qt::QueuedConnection);
    }
}

void ShownOrder::restack()
{
    m_scheduled = false;
    auto *content = m_list ? m_list->property("contentItem").value<QQuickItem *>() : nullptr;
    if (!content) {
        return;
    }
    auto *header = m_list->property("headerItem").value<QQuickItem *>();
    auto *footer = m_list->property("footerItem").value<QQuickItem *>();
    QList<std::pair<int, QQuickItem *>> rows;
    for (QQuickItem *child : content->childItems()) {
        if (child->isVisible() && child != header && child != footer) {
            rows.append({child->property("index").toInt(), child});
        }
    }
    std::ranges::stable_sort(rows, {}, &std::pair<int, QQuickItem *>::first);

    QList<QQuickItem *> shown;
    if (header) {
        shown.append(header);
    }
    for (const auto &[index, row] : std::as_const(rows)) {
        shown.append(row);
    }
    if (footer) {
        shown.append(footer);
    }
    // Each goes after the one before it where it is stacked below it.
    for (qsizetype i = 1; i < shown.size(); ++i) {
        const QList<QQuickItem *> stacked = content->childItems();
        if (stacked.indexOf(shown.at(i)) < stacked.indexOf(shown.at(i - 1))) {
            shown.at(i)->stackAfter(shown.at(i - 1));
        }
    }
}

} // namespace speecher
