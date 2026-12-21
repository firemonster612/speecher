#pragma once

#include <QStringView>

#import <ApplicationServices/ApplicationServices.h>
#import <Foundation/Foundation.h>

namespace speecher::mac {

// Secure Event Input is session-wide. loginwindow can keep it enabled while
// an unrelated editor has focus. A password field, an unknown control and
// an element owned by a different process must still fail closed.
inline bool ordinaryEditor(QStringView role, QStringView subrole, bool editable, pid_t owner, pid_t frontmost)
{
    return frontmost > 0 && owner == frontmost && editable && role == u"AXTextArea"
        && subrole != u"AXSecureTextField";
}

// The label is localized. AXMenuItemCmdModifiers omits Command and
// includes every extra key, so zero means exactly Command.
inline bool pasteCommand(NSString *key, NSNumber *modifiers, NSNumber *enabled)
{
    return [key.uppercaseString isEqualToString:@"V"]
        && [modifiers isEqualToNumber:@(kAXMenuItemModifierNone)] && enabled.boolValue;
}

} // namespace speecher::mac
