#pragma once

#include <QByteArray>
#include <QGuiApplication>
#include <QQuickItem>
#include <QQuickWindow>

namespace speecher::test {

// Long enough for a page to load and its entrance animations to finish.
inline constexpr int kSettleMs = 400;

// The open window whose QML type's name starts with typeName.
inline QQuickWindow *openWindow(const QByteArray &typeName)
{
    for (QWindow *window : QGuiApplication::topLevelWindows()) {
        if (window->isVisible() && QByteArray(window->metaObject()->className()).startsWith(typeName)) {
            return qobject_cast<QQuickWindow *>(window);
        }
    }
    return nullptr;
}

// The item named name under root, by the visual tree, which also holds
// what a Repeater made.
inline QQuickItem *findItem(QQuickItem *root, const QString &name)
{
    for (QQuickItem *child : root->childItems()) {
        if (child->objectName() == name) {
            return child;
        }
        if (QQuickItem *found = findItem(child, name)) {
            return found;
        }
    }
    return nullptr;
}

} // namespace speecher::test
