#include "recording/CallDetector.h"

#include "platform/MicrophoneUsers.h"

#include <QHash>

#include <algorithm>
#include <utility>

namespace speecher {
namespace {

constexpr qint64 startsAfterMs = 3000;
constexpr qint64 endsAfterMs = 10000;
constexpr qint64 stopsAfterMs = 15000;
// A window's title changes without the sound system saying so.
constexpr qint64 titleCheckMs = 5000;

const QString startButton = QStringLiteral("start");
const QString notNowButton = QStringLiteral("notNow");
const QString stopButton = QStringLiteral("stop");
const QString keepButton = QStringLiteral("keep");
const QString openButton = QStringLiteral("open");

} // namespace

CallDetector::CallDetector(MicrophoneUsers *users, Notifier *notifier, Recorder recorder,
                           std::function<qint64()> nowMs, QObject *parent)
    : QObject(parent)
    , m_users(users)
    , m_notifier(notifier)
    , m_recorder(std::move(recorder))
    , m_nowMs(std::move(nowMs))
{
    m_due.setSingleShot(true);
    connect(&m_due, &QTimer::timeout, this, &CallDetector::update);
    connect(users, &MicrophoneUsers::changed, this, &CallDetector::update);
    connect(notifier, &Notifier::pressed, this, &CallDetector::pressed);
}

void CallDetector::applySettings(const RecordingSettings &settings)
{
    m_settings = settings;
    m_users->setWatching(settings.detectCalls);
    update();
}

std::optional<CallDetector::Call> CallDetector::call() const
{
    const auto on = std::ranges::find(m_calls, Phase::On, &TrackedCall::phase);
    return on == m_calls.end() ? std::nullopt : std::optional(Call{on->app->id, on->app->callName, on->startedAt});
}

// The call app user is, or null. A browser that shows a call stays in it
// until it lets go of the microphone, whichever tab it shows meanwhile.
const CallApp *CallDetector::appOf(const MicrophoneUser &user)
{
    if (const CallApp *app = callAppFor(user.id)) {
        return app;
    }
    if (!isBrowserProgram(user.id)) {
        return nullptr;
    }
    const bool inCall = std::ranges::any_of(m_calls, [&user](const TrackedCall &call) {
        return call.program == user.id && call.phase != Phase::Ended;
    });
    if (inCall || showsMeetCall(m_users->windowTitles(user))) {
        return &googleMeet();
    }
    m_browserUnclear = true;
    return nullptr;
}

void CallDetector::update()
{
    const qint64 now = m_nowMs();
    m_browserUnclear = false;
    QHash<QString, QString> programs;
    if (m_settings.detectCalls) {
        for (const MicrophoneUser &user : m_users->users()) {
            if (const CallApp *app = appOf(user)) {
                programs.insert(app->id, user.id);
            }
        }
    }

    QList<int> gone;
    QList<int> started;
    QList<int> ended;
    bool stop = false;
    for (TrackedCall &call : m_calls) {
        const bool held = programs.contains(call.app->id);
        if (!m_settings.detectCalls || m_settings.callApps.value(call.app->id) == CallAppChoice::Ignore) {
            gone.append(call.id);
        } else if (held) {
            call.program = programs.value(call.app->id);
            call.letGoMs.reset();
            if (call.phase == Phase::Ended) {
                call.phase = Phase::On;
                call.stopAtMs.reset();
                m_notifier->withdraw(call.id);
            } else if (call.phase == Phase::Starting && now - call.heldSinceMs >= startsAfterMs) {
                started.append(call.id);
            }
        } else if (call.phase == Phase::Starting) {
            gone.append(call.id);
        } else if (call.phase == Phase::On) {
            if (!call.letGoMs) {
                call.letGoMs = now;
            } else if (now - *call.letGoMs >= endsAfterMs) {
                ended.append(call.id);
            }
        } else if (call.stopAtMs && now >= *call.stopAtMs) {
            gone.append(call.id);
            stop = true;
        }
        programs.remove(call.app->id);
    }
    for (auto it = programs.cbegin(); it != programs.cend(); ++it) {
        if (m_settings.callApps.value(it.key()) != CallAppChoice::Ignore) {
            m_calls.append({.id = ++m_lastId,
                            .app = &*std::ranges::find(callApps(), it.key(), &CallApp::id),
                            .program = it.value(),
                            .heldSinceMs = now});
        }
    }

    // Each of these may come back here through the recorder, so they go by id.
    std::ranges::for_each(gone, [this](int id) { remove(id); });
    if (stop) {
        m_stoppingEndedCall = true;
        m_recorder.stop();
    }
    std::ranges::for_each(started, [this](int id) { start(id); });
    std::ranges::for_each(ended, [this](int id) { end(id); });
    publish();
    schedule();
}

void CallDetector::recorderChanged()
{
    const bool recording = m_recorder.active();
    if (recording == m_recording) {
        return;
    }
    m_recording = recording;
    // What each notification asks or offers is settled now.
    for (const TrackedCall &call : std::as_const(m_calls)) {
        m_notifier->withdraw(call.id);
    }
    m_calls.removeIf([](const TrackedCall &call) { return call.phase == Phase::Ended; });
    QList<int> waiting;
    for (TrackedCall &call : m_calls) {
        call.recorded = recording;
        if (call.phase == Phase::On && !call.offered) {
            waiting.append(call.id);
        }
    }
    // A call that began while the one before it was still being recorded.
    if (!recording && std::exchange(m_stoppingEndedCall, false)) {
        std::ranges::for_each(waiting, [this](int id) { offer(id); });
    }
}

CallDetector::TrackedCall *CallDetector::find(int id)
{
    const auto call = std::ranges::find(m_calls, id, &TrackedCall::id);
    return call == m_calls.end() ? nullptr : &*call;
}

void CallDetector::remove(int id)
{
    m_notifier->withdraw(id);
    m_calls.removeIf([id](const TrackedCall &call) { return call.id == id; });
}

void CallDetector::start(int id)
{
    TrackedCall *call = find(id);
    if (!call) {
        return;
    }
    call->phase = Phase::On;
    call->startedAt = QDateTime::currentDateTime().addMSecs(call->heldSinceMs - m_nowMs());
    if (!m_recorder.active()) {
        offer(id);
    }
}

void CallDetector::offer(int id)
{
    TrackedCall *call = find(id);
    if (!call) {
        return;
    }
    call->offered = true;
    if (m_settings.callApps.value(call->app->id) == CallAppChoice::Ask) {
        notify({id, QStringLiteral("%1 started").arg(call->app->callName),
                QStringLiteral("Record it and see who says what."),
                {{startButton, QStringLiteral("Start meeting recording")}, {notNowButton, QStringLiteral("Not now")}}});
        return;
    }
    m_recorder.start([this, id](bool recording) {
        const TrackedCall *started = find(id);
        if (recording && started && started->phase == Phase::On) {
            notify({id, QStringLiteral("Recording your %1").arg(started->app->callName), {},
                    {{stopButton, QStringLiteral("Stop")}, {openButton, QStringLiteral("Open"), true}}, false});
        }
    });
}

void CallDetector::end(int id)
{
    TrackedCall *call = find(id);
    if (!call) {
        return;
    }
    // A recording of two calls at once goes on until the last of them ends.
    const bool recordsAnother = std::ranges::any_of(m_calls, [id](const TrackedCall &other) {
        return other.id != id && other.phase == Phase::On && other.recorded;
    });
    if (!call->recorded || recordsAnother || m_settings.callEnd == CallEndChoice::Keep) {
        remove(id);
        return;
    }
    call->phase = Phase::Ended;
    const QString title = QStringLiteral("%1 ended").arg(call->app->callName);
    const NotificationButton keep{keepButton, QStringLiteral("Keep recording")};
    if (m_settings.callEnd == CallEndChoice::Stop) {
        call->stopAtMs = m_nowMs() + stopsAfterMs;
        notify({id, title, QStringLiteral("Stopping the recording in 15 seconds."),
                {{stopButton, QStringLiteral("Stop now")}, keep}});
    } else {
        notify({id, title, QStringLiteral("Speecher is still recording."),
                {{stopButton, QStringLiteral("Stop recording")}, keep}});
    }
}

// Each call has one notification at most, under its own id.
void CallDetector::notify(const Notification &notification)
{
    m_notifier->withdraw(notification.id);
    m_notifier->show(notification);
}

void CallDetector::pressed(int id, const QString &button)
{
    if (!button.isEmpty()) {
        // Some desktops leave an answered notification up.
        m_notifier->withdraw(id);
    }
    if (button.isEmpty() || button == openButton) {
        emit meetingsRequested();
        return;
    }
    // One left on screen after its call went is no longer about anything.
    const TrackedCall *call = find(id);
    if (!call) {
        return;
    }
    if (button == startButton) {
        m_recorder.start([](bool) {});
    } else if (button == stopButton) {
        m_stoppingEndedCall = call->phase == Phase::Ended;
        m_recorder.stop();
    } else if (button == keepButton) {
        remove(id);
        schedule();
    }
}

void CallDetector::publish()
{
    if (const std::optional<Call> now = call(); now != m_published) {
        m_published = now;
        emit callChanged();
    }
}

void CallDetector::schedule()
{
    const qint64 now = m_nowMs();
    std::optional<qint64> due;
    const auto at = [&due](qint64 ms) { due = due ? qMin(*due, ms) : ms; };
    if (m_browserUnclear) {
        at(now + titleCheckMs);
    }
    for (const TrackedCall &call : std::as_const(m_calls)) {
        if (call.phase == Phase::Starting) {
            at(call.heldSinceMs + startsAfterMs);
        } else if (call.phase == Phase::On && call.letGoMs) {
            at(*call.letGoMs + endsAfterMs);
        } else if (call.stopAtMs) {
            at(*call.stopAtMs);
        }
    }
    due ? m_due.start(int(qMax<qint64>(0, *due - now))) : m_due.stop();
}

} // namespace speecher
