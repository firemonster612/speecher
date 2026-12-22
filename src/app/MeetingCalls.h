#pragma once

#include <functional>

namespace speecher {

class ApplicationController;
class CallDetector;
class PlatformComposition;
class SettingsStore;
struct Notification;

// What noticing a call sets off in the app.
struct CallActions {
    // Records with the saved settings and no name, then says whether it does.
    std::function<void(std::function<void(bool recording)>)> start;
    std::function<void()> openMeetings;
    // Says it without buttons, where the system took no notification with them.
    std::function<void(const Notification &)> notify;
};

// Watches for calls on platform and asks to record them, as a child of
// controller; null where the platform can't tell who holds the microphone. It
// watches nothing before followCallSettings.
CallDetector *createCallDetector(ApplicationController *controller, const PlatformComposition &platform,
                                 CallActions actions);
// Watches as the saved settings say, now and as they change, once setup, which
// says what Speecher does, has finished.
void followCallSettings(CallDetector *calls, SettingsStore *settings);

} // namespace speecher
