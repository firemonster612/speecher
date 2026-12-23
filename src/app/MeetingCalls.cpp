#include "app/MeetingCalls.h"

#include "app/ApplicationController.h"
#include "app/PlatformComposition.h"
#include "core/SettingsStore.h"
#include "platform/MicrophoneUsers.h"
#include "platform/Notifier.h"
#include "recording/CallDetector.h"
#include "recording/RecordingSession.h"

#include <QElapsedTimer>

#include <utility>

namespace speecher {

CallDetector *createCallDetector(ApplicationController *controller, const PlatformComposition &platform,
                                 CallActions actions)
{
    MicrophoneUsers *users = platform.createMicrophoneUsers(controller);
    if (!users) {
        return nullptr;
    }
    Notifier *notifier = platform.createNotifier(controller);
    QElapsedTimer clock;
    clock.start();
    auto *calls = new CallDetector(
        users, notifier,
        {.active =
             [controller] {
                 return controller->recordingStartPending()
                     || controller->recording()->phase() != RecordingSession::Phase::Off;
             },
         .start = std::move(actions.start),
         .stop = [controller] { controller->stopRecording(); }},
        [clock] { return clock.elapsed(); }, controller);
    QObject::connect(controller, &ApplicationController::recordingStartPendingChanged, calls,
                     &CallDetector::recorderChanged);
    QObject::connect(controller->recording(), &RecordingSession::phaseChanged, calls, &CallDetector::recorderChanged);
    QObject::connect(calls, &CallDetector::meetingsRequested, controller, std::move(actions.openMeetings));
    QObject::connect(notifier, &Notifier::failed, controller, std::move(actions.notify));
    return calls;
}

void followCallSettings(CallDetector *calls, SettingsStore *settings)
{
    const auto follow = [calls, settings] {
        const AppSettings saved = settings->dictationSnapshot();
        RecordingSettings recording = saved.recording;
        recording.detectCalls = recording.detectCalls && saved.setupCompleted;
        calls->applySettings(recording);
    };
    QObject::connect(settings, &SettingsStore::snapshotApplied, calls, follow);
    follow();
}

} // namespace speecher
