#include "output/mac/MacPasteDelivery.h"
#include "platform/mac/MacKeyCode.h"
#include "platform/mac/MacPastePolicy.h"

#import <ApplicationServices/ApplicationServices.h>
#import <Carbon/Carbon.h>

namespace speecher {
namespace {

QString accessibilityRequiredMessage()
{
    return QStringLiteral(
        "Grant Speecher Accessibility access in System Settings before it can send keystrokes");
}

id attribute(AXUIElementRef element, CFStringRef name)
{
    CFTypeRef value = nullptr;
    if (!element || AXUIElementCopyAttributeValue(element, name, &value) != kAXErrorSuccess) {
        return nil;
    }
    return [(id)value autorelease];
}

AXUIElementRef pasteItem(pid_t pid)
{
    AXUIElementRef app = AXUIElementCreateApplication(pid);
    if (!app) return nullptr;
    auto bar = (AXUIElementRef)attribute(app, kAXMenuBarAttribute);
    CFRelease(app);
    for (id heading in attribute(bar, kAXChildrenAttribute)) {
        for (id menu in attribute((AXUIElementRef)heading, kAXChildrenAttribute)) {
            for (id item in attribute((AXUIElementRef)menu, kAXChildrenAttribute)) {
                auto command = (AXUIElementRef)item;
                NSString *key = attribute(command, kAXMenuItemCmdCharAttribute);
                if (!key.length) continue;
                if (mac::pasteCommand(key, attribute(command, kAXMenuItemCmdModifiersAttribute),
                                      attribute(command, kAXEnabledAttribute))) {
                    return command;
                }
            }
        }
    }
    return nullptr;
}

bool postKeyStroke(CGKeyCode keyCode, CGEventFlags flags, QString *error)
{
    CGEventSourceRef source = CGEventSourceCreate(kCGEventSourceStateHIDSystemState);
    CGEventRef keyDown = CGEventCreateKeyboardEvent(source, keyCode, true);
    CGEventRef keyUp = CGEventCreateKeyboardEvent(source, keyCode, false);
    if (source) {
        CFRelease(source);
    }
    if (!keyDown || !keyUp) {
        if (keyDown) {
            CFRelease(keyDown);
        }
        if (keyUp) {
            CFRelease(keyUp);
        }
        if (error) {
            *error = QStringLiteral("Could not create the paste keystroke");
        }
        return false;
    }

    CGEventSetFlags(keyDown, flags);
    CGEventSetFlags(keyUp, flags);
    CGEventPost(kCGHIDEventTap, keyDown);
    CGEventPost(kCGHIDEventTap, keyUp);
    CFRelease(keyDown);
    CFRelease(keyUp);
    return true;
}

} // namespace

bool MacPasteDelivery::isAvailable()
{
    return AXIsProcessTrusted();
}

bool MacPasteDelivery::paste(const std::function<bool()> &clearToInject, QString *error,
                             bool *inputSent)
{
    if (inputSent) *inputSent = false;
    if (!isAvailable()) {
        if (error) {
            *error = accessibilityRequiredMessage();
        }
        return false;
    }
    if (IsSecureEventInputEnabled()) {
        // Never post keys under Secure Event Input. When another app holds it,
        // ask the front app to paste through its own menu instead.
        const pid_t pid = NSWorkspace.sharedWorkspace.frontmostApplication.processIdentifier;
        AXUIElementRef item = mac::frontAppHoldsSecureInput() ? nullptr : pasteItem(pid);
        if (!item) {
            if (error) *error = QStringLiteral("Could not paste because secure input is active");
            return false;
        }
        if (clearToInject && !clearToInject()) {
            if (error) *error = QStringLiteral("The active window changed or could not be verified");
            return false;
        }
        // An unanswered press may still have pasted.
        const AXError result = AXUIElementPerformAction(item, kAXPressAction);
        if (inputSent) *inputSent = result == kAXErrorSuccess || result == kAXErrorCannotComplete;
        if (result != kAXErrorSuccess && error) *error = QStringLiteral("The app's Paste command did not answer");
        return result == kAXErrorSuccess;
    }
    // macOS has one paste chord: Terminal.app and every other terminal take
    // Cmd+V, so PasteKeyCombo::WithShift needs no keystroke of its own here.
    const auto keyCode = mac::keyCodeForCharacter(QLatin1Char('V'), Qt::ControlModifier);
    if (!keyCode) {
        if (error) *error = QStringLiteral("Could not find the paste key in the current keyboard layout");
        return false;
    }
    // The frontmost app can have changed since the focus check before this
    // call. Last check before the keystroke, because a paste into the wrong
    // window cannot be undone.
    if (clearToInject && !clearToInject()) {
        if (error) {
            *error = QStringLiteral("The active window changed or could not be verified");
        }
        return false;
    }
    const bool posted = postKeyStroke(*keyCode, kCGEventFlagMaskCommand, error);
    if (inputSent) *inputSent = posted;
    return posted;
}

} // namespace speecher
