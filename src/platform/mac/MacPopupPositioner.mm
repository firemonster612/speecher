#include "platform/mac/MacPopupPositioner.h"

#include "platform/PopupSurface.h"

#include <QDebug>
#include <QGuiApplication>
#include <QPlatformSurfaceEvent>
#include <QScreen>
#include <QWindow>

#import <AppKit/AppKit.h>

#include <algorithm>

namespace speecher {

namespace {

void harden(QWindow *handle)
{
    NSView *view = reinterpret_cast<NSView *>(handle->winId());
    NSWindow *window = view.window;
    if (!window) {
        return;
    }

    // Qt::Tool backs the popup with an NSPanel, and only a panel accepts the
    // non-activating style mask that keeps the dictation target focused.
    if ([window isKindOfClass:[NSPanel class]]) {
        window.styleMask |= NSWindowStyleMaskNonactivatingPanel;
    } else {
        qWarning().noquote()
            << "The dictation popup is not an NSPanel, so it cannot take the "
               "non-activating style mask: showing it will pull focus away from "
               "the app being dictated into.";
    }
    // Qt hides tool windows while their app is inactive, and Speecher is
    // never the active app while someone dictates into another.
    window.hidesOnDeactivate = NO;
    // Hide (including Hide Others) is separate from deactivation. It can
    // order the panel out while QWindow still considers it visible, so a
    // subsequent show() does nothing. Only the settings window should hide.
    window.canHide = NO;
    window.level = NSStatusWindowLevel;
    // Qt tool windows arrive with MoveToActiveSpace, which AppKit rejects in
    // combination with CanJoinAllSpaces — clear it before joining all spaces.
    window.collectionBehavior = (window.collectionBehavior
                                 & ~NSWindowCollectionBehaviorMoveToActiveSpace)
        | NSWindowCollectionBehaviorCanJoinAllSpaces
        | NSWindowCollectionBehaviorFullScreenAuxiliary
        | NSWindowCollectionBehaviorStationary;
    window.animationBehavior = NSWindowAnimationBehaviorNone;
}

// Each time Qt makes the window's native window again, the new NSPanel comes
// with Qt's defaults: hidden whenever Speecher isn't the active app, and
// taking focus when shown. What makes Qt do this on real Macs is not known
// yet; the log lines are there to find out.
class Rehardener final : public QObject {
public:
    using QObject::QObject;

    bool eventFilter(QObject *watched, QEvent *event) override
    {
        if (event->type() != QEvent::PlatformSurface) {
            return false;
        }
        switch (static_cast<QPlatformSurfaceEvent *>(event)->surfaceEventType()) {
        case QPlatformSurfaceEvent::SurfaceAboutToBeDestroyed:
            qInfo().noquote() << "The dictation popup's native window is going away.";
            break;
        case QPlatformSurfaceEvent::SurfaceCreated:
            qInfo().noquote() << "The dictation popup has a new native window; hardening it again.";
            harden(static_cast<QWindow *>(watched));
            break;
        }
        return false;
    }
};

#if QT_VERSION >= QT_VERSION_CHECK(6, 11, 0) // QNativeInterface::QCocoaScreen

// Whether the screen's display is gone: AppKit no longer lists it, or
// CGDisplayIsOnline calls it offline (0) or disconnected (-1), the rule
// QCocoaScreen::isOnline draws by.
bool isGone(QScreen *screen)
{
    // Null under the offscreen platform (tests).
    auto *cocoa = screen->nativeInterface<QNativeInterface::QCocoaScreen>();
    if (!cocoa) {
        return false;
    }
    NSScreen *native = cocoa->nativeScreen();
    if (!native) {
        return true;
    }
    const boolean_t online = CGDisplayIsOnline([native.deviceDescription[@"NSScreenNumber"] unsignedIntValue]);
    return !online || online == boolean_t(-1);
}

// While a Mac sleeps, macOS swaps its displays for a temporary one, and at
// wake Qt can miss that display going away. Qt then keeps a screen whose
// display is gone, and defers every draw of a window on it ("Display
// requested for non-online display"), so the popup shows but stays empty
// until Speecher restarts. Qt rereads the displays on this notification and
// moves windows off the ones that are gone.
void rereadScreensIfOneIsGone()
{
    if (std::ranges::none_of(QGuiApplication::screens(), isGone)) {
        return;
    }
    // With no display online, rereading would leave Qt no screen at all, and
    // Qt crashes showing a window then.
    uint32_t online = 0;
    if (CGGetOnlineDisplayList(0, nullptr, &online) != kCGErrorSuccess || online == 0) {
        return;
    }
    qWarning().noquote() << "Qt still lists a display that is gone, so the dictation popup "
                            "would not draw; rereading the displays.";
    [NSNotificationCenter.defaultCenter postNotificationName:NSApplicationDidChangeScreenParametersNotification
                                                      object:NSApp];
}

#endif

} // namespace

MacPopupPositioner::MacPopupPositioner(QObject *parent)
    : FallbackPopupPositioner(parent)
{
}

void MacPopupPositioner::configurePopup(PopupSurface &surface)
{
    // winId() only yields an NSView on the cocoa platform; under the offscreen
    // platform (tests) the handle is a foreign type and casting it crashes.
    if (QGuiApplication::platformName() != QLatin1String("cocoa")) {
        return;
    }

    // nativeWindow() forces the native window into existence; before that there
    // is no NSWindow to harden.
    QWindow *handle = surface.nativeWindow();
    if (!handle) {
        return;
    }
    harden(handle);
    handle->installEventFilter(new Rehardener(handle));
}

void MacPopupPositioner::positionBottomCenter(PopupSurface &surface)
{
#if QT_VERSION >= QT_VERSION_CHECK(6, 11, 0)
    rereadScreensIfOneIsGone();
#endif
    FallbackPopupPositioner::positionBottomCenter(surface);
    if (QGuiApplication::platformName() != QLatin1String("cocoa")) {
        return;
    }

    // Placement runs just before show(), including when Qt thinks the popup
    // is already up. Check the actual panel after Qt has ordered it in.
    QWindow *handle = surface.nativeWindow();
    if (!handle) {
        return;
    }
    QMetaObject::invokeMethod(handle, [handle] {
        if (!handle->isVisible() || !handle->handle()) {
            return;
        }
        NSView *view = reinterpret_cast<NSView *>(handle->winId());
        NSWindow *window = view.window;
        if (!window || (window.visible && window.onActiveSpace
                        && (window.collectionBehavior & NSWindowCollectionBehaviorCanJoinAllSpaces))) {
            return;
        }
        qWarning() << "Restoring the dictation popup: visible" << bool(window.visible)
                   << "on active Space" << bool(window.onActiveSpace)
                   << "collection behavior" << window.collectionBehavior;
        // Rejoin even if AppKit still reports CanJoinAllSpaces. Ordering
        // front without making the panel key keeps the target app focused.
        if (!window.onActiveSpace) {
            window.collectionBehavior &= ~NSWindowCollectionBehaviorCanJoinAllSpaces;
        }
        harden(handle);
        [window orderFrontRegardless];
    }, Qt::QueuedConnection);
}

} // namespace speecher
