#pragma once

#include "platform/PopupPositioner.h"

#include <QQuickItem>
#include <QQuickWindow>

namespace speecher::test {

// Says where the popup went and leaves it there.
class RecordingPositioner final : public PopupPositioner {
public:
    using PopupPositioner::PopupPositioner;

    void configurePopup(PopupSurface &) override { ++configured; }
    void positionBottomCenter(PopupSurface &) override { ++positioned; }

    int configured = 0;
    int positioned = 0;
};

inline QQuickItem *capsuleOf(QQuickWindow *window)
{
    return window->findChild<QQuickItem *>(QStringLiteral("capsule"));
}

// The size the capsule settles at for the popup's phase; a receipt's hugs
// its words, which each platform's fonts set.
inline QSizeF settledSize(QQuickItem *capsule)
{
    // The capsule's slot is the popup's.
    return capsule->parentItem()->parentItem()->property("target").toSizeF();
}

} // namespace speecher::test
