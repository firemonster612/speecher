#pragma once

#include <QString>

#include <functional>

namespace speecher {

class MacTargetProvider;

// Uses the focused editor's Paste menu during Secure Event Input, otherwise
// synthesises keystrokes with CGEvent. macOS drops posted events silently when
// the process is not trusted for Accessibility, so every entry point refuses up
// front rather than letting delivery report a "Sent to the app" receipt it cannot
// back up.
class MacPasteDelivery {
public:
    static bool isAvailable();
    // Check focus immediately before sending either action. inputSent also
    // covers a menu action whose reply timed out after it may have run.
    bool paste(const std::function<bool()> &clearToInject = {}, QString *error = nullptr,
               MacTargetProvider *provider = nullptr, bool *inputSent = nullptr);
};

} // namespace speecher
