#include "Reuse.h"

#include <QQmlProperty>

namespace speecher {

namespace {

// Ends behavior's ease, if it runs, at the value it eases to. A Behavior
// runs its own copy of its animation, which complete() on the animation
// does not reach; writing the value again while it is disabled stops it.
// The write goes through QObject::setProperty, which keeps the property's
// binding, as QQmlProperty::write would not.
void endEase(QObject *behavior)
{
    const auto *ease = behavior->property("animation").value<QObject *>();
    const auto target = behavior->property("targetProperty").value<QQmlProperty>();
    const QByteArray name = target.name().toUtf8();
    QObject *object = target.object();
    if (!ease || !ease->property("running").toBool() || !object || object->metaObject()->indexOfProperty(name) < 0) {
        return;
    }
    const QVariant enabled = behavior->property("enabled");
    behavior->setProperty("enabled", false);
    object->setProperty(name, behavior->property("targetValue"));
    behavior->setProperty("enabled", enabled);
}

void snapWithin(QQuickItem *item)
{
    for (QObject *child : item->children()) {
        if (child->inherits("QQuickBehavior")) {
            endEase(child);
        }
    }
    for (QQuickItem *child : item->childItems()) {
        if (child->metaObject()->indexOfMethod("snap()") >= 0) {
            QMetaObject::invokeMethod(child, "snap");
        }
        snapWithin(child);
    }
}

} // namespace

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
    snapWithin(row);
}

} // namespace speecher
