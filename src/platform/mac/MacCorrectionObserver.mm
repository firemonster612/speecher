#include "platform/mac/MacCorrectionObserver.h"

#import <ApplicationServices/ApplicationServices.h>

#include <utility>

namespace speecher::mac {
namespace {

void notificationReceived(AXObserverRef, AXUIElementRef, CFStringRef notification, void *refcon)
{
    auto *observer = static_cast<CorrectionObserver *>(refcon);
    if (!observer || !notification) {
        return;
    }
    if (CFStringCompare(notification, kAXUIElementDestroyedNotification, 0) == kCFCompareEqualTo) {
        observer->elementDestroyed();
        return;
    }
    observer->valueChanged();
}

} // namespace

CorrectionObserver::~CorrectionObserver()
{
    cancel();
}

void CorrectionObserver::observe(void *element,
                                 qint64 processId,
                                 CorrectionWindow window,
                                 CorrectionTracker::Observed observed)
{
    begin(std::move(window), std::move(observed),
          [this, element, processId] { return subscribe(element, processId); });
}

bool CorrectionObserver::subscribe(void *element, qint64 processId)
{
    // Without the Accessibility grant there are no notifications to subscribe
    // to; learning is optional, so this stays quiet rather than reporting it.
    if (!element || processId <= 0 || !AXIsProcessTrusted()) {
        return false;
    }

    AXObserverRef observer = nullptr;
    if (AXObserverCreate(static_cast<pid_t>(processId), notificationReceived, &observer)
            != kAXErrorSuccess
        || !observer) {
        return false;
    }

    AXUIElementRef target = static_cast<AXUIElementRef>(element);
    // The observation outlives the provider's own reference, which the next
    // capture releases, so it holds one of its own.
    CFRetain(target);
    m_element = element;
    m_observer = observer;

    if (AXObserverAddNotification(observer, target, kAXValueChangedNotification, this)
        != kAXErrorSuccess) {
        return false;
    }
    // Best effort: without it the observation still ends at the deadline, it
    // just cannot end early when the control goes away.
    AXObserverAddNotification(observer, target, kAXUIElementDestroyedNotification, this);
    CFRunLoopAddSource(CFRunLoopGetMain(), AXObserverGetRunLoopSource(observer),
                       kCFRunLoopDefaultMode);
    return true;
}

QString CorrectionObserver::readText() const
{
    AXUIElementRef element = static_cast<AXUIElementRef>(m_element);
    if (!element) {
        return {};
    }
    CFTypeRef value = nullptr;
    if (AXUIElementCopyAttributeValue(element, kAXValueAttribute, &value) != kAXErrorSuccess
        || !value) {
        return {};
    }
    QString text;
    if (CFGetTypeID(value) == CFStringGetTypeID()) {
        text = QString::fromCFString(static_cast<CFStringRef>(value));
    }
    CFRelease(value);
    return text;
}

void CorrectionObserver::unsubscribe()
{
    if (m_observer) {
        AXObserverRef observer = static_cast<AXObserverRef>(m_observer);
        if (m_element) {
            AXUIElementRef target = static_cast<AXUIElementRef>(m_element);
            AXObserverRemoveNotification(observer, target, kAXValueChangedNotification);
            AXObserverRemoveNotification(observer, target, kAXUIElementDestroyedNotification);
        }
        CFRunLoopRemoveSource(CFRunLoopGetMain(), AXObserverGetRunLoopSource(observer),
                              kCFRunLoopDefaultMode);
        // The run-loop source belongs to the observer, so releasing the observer
        // is what frees it; releasing the source too would over-release.
        CFRelease(observer);
        m_observer = nullptr;
    }
    if (m_element) {
        CFRelease(static_cast<AXUIElementRef>(m_element));
        m_element = nullptr;
    }
}

} // namespace speecher::mac
