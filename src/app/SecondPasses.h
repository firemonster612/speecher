#pragma once

// Goes over finished Recordings again, one at a time and the oldest first,
// whenever History says one waits: after each call, after Try again, and when
// Speecher starts. It gives way to dictation and to a Recording that runs, and
// waits for a Local Model that isn't downloaded. The voices in the call are
// listened to first, and again once its words are written, while its audio is
// there. Where the person wants meetings cleaned up, that comes last.

#include "core/history/HistoryEntry.h"

#include <QObject>

#include <functional>
#include <memory>

namespace speecher {

class DictationSession;
class HistoryStore;
class LocalModelStore;
class MeetingCleanup;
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

    // The Recording it is on, 0 for none, and how much of it is written, or
    // cleaned up, 0 to 1.
    qint64 current() const;
    double progress() const;
    // Lets go of entry id's audio, which Windows won't delete while it is open.
    // What is left to do for it starts anew.
    void letGoOf(qint64 id);

signals:
    void progressChanged();

private:
    void followHistory();
    // Listens to m_current's voices, then goes on with it, unless it ended.
    void listenThen(std::function<void()> next);
    // Whether what it needs is here: one that waits for a model keeps no other
    // waiting.
    bool canGoOn(const HistorySecondPass &pass) const;
    void run();
    // Gives m_current lines, unless the person edited its file, which then is
    // theirs. False when they couldn't be saved, which ended it.
    bool replaceLines(const QList<HistoryLine> &lines);
    void cleanUp();
    void end(const HistorySecondPass &left);
    // The words are written, so only cleaning them up may be left.
    void endWords();
    void fail(const QString &message);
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
    std::unique_ptr<SecondPass, void (*)(QObject *)> m_pass;
    std::unique_ptr<MeetingCleanup, void (*)(QObject *)> m_cleanup;
};

} // namespace speecher
