#pragma once

#import <AppKit/AppKit.h>
#import <ApplicationServices/ApplicationServices.h>
#import <Carbon/Carbon.h>

namespace speecher::mac {

// Secure Event Input is session-wide: loginwindow can hold it while an
// unrelated editor is in front. Only the app that holds it is typing a
// secret. An unknown holder counts as the front app.
inline bool frontAppHoldsSecureInput()
{
    if (!IsSecureEventInputEnabled()) return false;
    CFDictionaryRef session = CGSessionCopyCurrentDictionary();
    if (!session) return true;
    const auto holder = static_cast<CFNumberRef>(
        CFDictionaryGetValue(session, CFSTR("kCGSSessionSecureInputPID")));
    pid_t pid = 0;
    const bool known = holder && CFNumberGetValue(holder, kCFNumberIntType, &pid);
    CFRelease(session);
    return !known || pid == NSWorkspace.sharedWorkspace.frontmostApplication.processIdentifier;
}

// The label is localized. AXMenuItemCmdModifiers omits Command and
// includes every extra key, so zero means exactly Command.
inline bool pasteCommand(NSString *key, NSNumber *modifiers, NSNumber *enabled)
{
    return [key.uppercaseString isEqualToString:@"V"]
        && [modifiers isEqualToNumber:@(kAXMenuItemModifierNone)] && enabled.boolValue;
}

} // namespace speecher::mac
