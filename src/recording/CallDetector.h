#pragma once

#include "core/AppSettings.h"
#include "platform/Notifier.h"

#include <QDateTime>
#include <QList>
#include <QObject>
#include <QTimer>

#include <functional>
#include <optional>

namespace speecher {

class MicrophoneUsers;
struct MicrophoneUser;

// Notices calls by which app holds the microphone, asks whether to record
// them or records them by itself, and sees to the recording when they end.
// A call starts once its app has held the microphone for 3 seconds and ends
// once it has let go for 10, so muting or switching device doesn't end it.
class CallDetector final : public QObject {
    Q_OBJECT

public:
    // What records.
    struct Recorder {
        // Whether a recording runs, or is starting or stopping.
        std::function<bool()> active;
        // started gets whether it records, perhaps long after.
        std::function<void(std::function<void(bool recording)> started)> start;
        std::function<void()> stop;
    };
    struct Call {
        // A callApps() id.
        QString app;
        // "Slack huddle".
        QString name;
        QDateTime startedAt;

        bool operator==(const Call &other) const = default;
    };

    // nowMs is a clock that never goes back.
    CallDetector(MicrophoneUsers *users, Notifier *notifier, Recorder recorder, std::function<qint64()> nowMs,
                 QObject *parent = nullptr);

    void applySettings(const RecordingSettings &settings);
    // Recorder::active may have changed.
    void recorderChanged();
    // Looks at the microphone and does what is due. It runs by itself
    // whenever either changes; tests that pass a clock call it.
    void update();
    // The call going on now; the first to start, where there are several.
    std::optional<Call> call() const;

signals:
    void callChanged();
    // The person asked for the Meetings page.
    void meetingsRequested();

private:
    enum class Phase {
        // Its app took the microphone moments ago.
        Starting,
        On,
        // Over, while its recording waits to stop or for an answer.
        Ended,
    };
    struct TrackedCall {
        int id;
        const CallApp *app;
        // The program that holds the microphone (MicrophoneUser::id).
        QString program;
        qint64 heldSinceMs;
        std::optional<qint64> letGoMs{};
        std::optional<qint64> stopAtMs{};
        Phase phase = Phase::Starting;
        QDateTime startedAt{};
        // The recording running started during this call.
        bool recorded = false;
        // Asked about, or recorded by itself.
        bool offered = false;
    };

    const CallApp *appOf(const MicrophoneUser &user);
    TrackedCall *find(int id);
    void remove(int id);
    void start(int id);
    void offer(int id);
    void end(int id);
    void notify(const Notification &notification);
    void pressed(int id, const QString &button);
    void publish();
    void schedule();

    MicrophoneUsers *m_users;
    Notifier *m_notifier;
    Recorder m_recorder;
    std::function<qint64()> m_nowMs;
    RecordingSettings m_settings;
    QList<TrackedCall> m_calls;
    int m_lastId = 0;
    bool m_recording = false;
    // The recording is stopping because its call ended.
    bool m_stoppingEndedCall = false;
    // A browser holds the microphone and shows no call so far.
    bool m_browserUnclear = false;
    std::optional<Call> m_published;
    QTimer m_due;
};

} // namespace speecher
