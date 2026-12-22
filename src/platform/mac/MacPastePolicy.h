#pragma once

#import <AppKit/AppKit.h>
#import <ApplicationServices/ApplicationServices.h>
#import <Carbon/Carbon.h>
#import <IOKit/IOKitLib.h>

namespace speecher::mac {

// On macOS 26 CGSessionCopyCurrentDictionary can report whichever app is
// frontmost as the secure input owner. The IORegistry console record keeps
// the actual holder across focus changes. Never use another login's record.
inline bool frontAppOrUnknown(NSDictionary *session, NSArray *users, pid_t front)
{
    NSString *uuid = session[@"CGSSessionUniqueSessionUUID"];
    if (front <= 0 || ![uuid isKindOfClass:NSString.class] || !uuid.length
        || ![users isKindOfClass:NSArray.class]) return true;

    for (NSDictionary *user in users) {
        if (![user isKindOfClass:NSDictionary.class]
            || ![uuid isEqual:user[@"CGSSessionUniqueSessionUUID"]]) continue;
        if (![user[@"kCGSSessionOnConsoleKey"] isEqual:@YES]
            || [user[@"CGSSessionScreenIsLocked"] boolValue]) return true;
        NSNumber *owner = user[@"kCGSSessionSecureInputPID"];
        if (![owner isKindOfClass:NSNumber.class] || owner.longLongValue <= 0
            || owner.longLongValue > INT_MAX) return true;
        return owner.intValue == front;
    }
    return true;
}

inline bool frontAppHoldsSecureInput()
{
    if (!IsSecureEventInputEnabled()) return false;
    const io_registry_entry_t root = IORegistryGetRootEntry(kIOMainPortDefault);
    if (!root) return true;
    CFTypeRef users = IORegistryEntryCreateCFProperty(root, CFSTR("IOConsoleUsers"), kCFAllocatorDefault, 0);
    IOObjectRelease(root);
    CFDictionaryRef session = CGSessionCopyCurrentDictionary();
    const bool blocked = frontAppOrUnknown((__bridge NSDictionary *)session, (__bridge NSArray *)users,
                                          NSWorkspace.sharedWorkspace.frontmostApplication.processIdentifier);
    if (session) CFRelease(session);
    if (users) CFRelease(users);
    return blocked;
}

// The label is localized. AXMenuItemCmdModifiers omits Command and
// includes every extra key, so zero means exactly Command.
inline bool pasteCommand(NSString *key, NSNumber *modifiers, NSNumber *enabled)
{
    return [key.uppercaseString isEqualToString:@"V"]
        && [modifiers isEqualToNumber:@(kAXMenuItemModifierNone)] && enabled.boolValue;
}

} // namespace speecher::mac
