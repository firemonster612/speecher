#pragma once

// Goes over finished Recordings again, one at a time and the oldest first,
// whenever History says one waits: after each call, after Try again, and when
// Speecher starts. It gives way to dictation and to a Recording that runs, and
// waits for a Local Model that isn't downloaded. The voices in the call are
// listened to first, and again once its words are written, while its audio is
// there.

#include "core/history/HistoryEntry.h"

#include <QObject>

#include <functional>
#include <memory>

namespace speecher {

class DictationSession;
class HistoryStore;
class LocalModelStore;
class MeetingVoices;
class ProviderRegistry;
class RecordingSession;
class SecondPass;
class SettingsStore;

class SecondPasses : public QObject {
    Q_OBJECT

public:
    SecondPasses(HistoryStore &history, SettingsStore &settings, ProviderRegistry &providers,
                 LocalModelStore &localModels, DictationSession &dictation, RecordingSession &recording,
                 MeetingVoices &voices, QObject *parent = nullptr);
    ~SecondPasses() override;

    // The Recording it is on, 0 for none, and how much is written, 0 to 1.
    qint64 current() const;
    double progress() const;

signals:
    void progressChanged();

private:
    void followHistory();
    // Listens to m_current's voices, then goes on with it, unless it ended.
    void listenThen(std::function<void()> next);
    void run();
    void end(const HistorySecondPass &left);
    void giveWay();

    HistoryStore &m_history;
    SettingsStore &m_settings;
    ProviderRegistry &m_providers;
    LocalModelStore &m_localModels;
    DictationSession &m_dictation;
    RecordingSession &m_recording;
    MeetingVoices &m_voices;
    qint64 m_current = 0;
    // How the History Entry had it when the pass began, so a change ends it.
    HistorySecondPass m_asked;
    std::unique_ptr<SecondPass, void (*)(SecondPass *)> m_pass;
};

} // namespace speecher
