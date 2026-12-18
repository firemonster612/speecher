#pragma once

#include <QByteArray>
#include <QGuiApplication>
#include <QQuickItem>
#include <QQuickWindow>
#include <QSignalSpy>
#include <QTest>

namespace speecher::test {

// Long enough for a page to load and its entrance animations to finish.
inline constexpr int kSettleMs = 400;

// Waits for two frames from each window showing, so what a change set off
// has been laid out and drawn.
inline void drawFrames()
{
    for (QWindow *window : QGuiApplication::topLevelWindows()) {
        auto *quick = qobject_cast<QQuickWindow *>(window);
        for (int frame = 0; quick && quick->isExposed() && frame < 2; ++frame) {
            QSignalSpy drawn(quick, &QQuickWindow::frameSwapped);
            quick->update();
            if (!drawn.wait(1000)) {
                break;
            }
        }
    }
}

// Waits for what shows to come to rest: the time its eases take, then
// drawFrames. An ease moves on with the frames, and a slow machine can go
// longer than the eases take without drawing one.
inline void letSettle()
{
    QTest::qWait(kSettleMs);
    drawFrames();
}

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
