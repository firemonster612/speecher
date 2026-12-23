#pragma once

#include "platform/MicrophoneUsers.h"

#include <QSet>
#include <QTimer>

#include <functional>

struct pa_context;
struct pa_threaded_mainloop;

namespace speecher {

// The programs recording from a microphone, as the sound server lists them:
// its source outputs, except paused (corked) ones and those that record what
// the speakers play. Speaks the PulseAudio protocol, as
// PulseSystemAudioInput does, and only listens for the server's events.
class PulseMicrophoneUsers final : public MicrophoneUsers {
public:
    explicit PulseMicrophoneUsers(QObject *parent = nullptr);
    ~PulseMicrophoneUsers() override;

    void setWatching(bool watching) override;
    QList<MicrophoneUser> users() const override { return m_users; }
    QStringList windowTitles(const MicrophoneUser &user) const override;

private:
    void open();
    void close();
    // These run on the PulseAudio thread.
    void contextChanged();
    void query();
    void queryOutputs();
    void queried();
    void post(std::function<void()> report);

    pa_threaded_mainloop *m_mainloop = nullptr;
    pa_context *m_context = nullptr;
    QList<MicrophoneUser> m_users;
    // Bumped by every close, so what the PulseAudio thread queued before it
    // is dropped.
    quint64 m_generation = 0;
    // Connects again after the sound server went, or wasn't there.
    QTimer m_reopen;

    // The query under way, on the PulseAudio thread.
    bool m_querying = false;
    // Something changed since it began.
    bool m_outdated = false;
    QSet<uint32_t> m_monitors;
    QList<MicrophoneUser> m_found;
};

} // namespace speecher
