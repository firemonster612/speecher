#pragma once

// History's Try again: transcribes and refines the audio of dictations that
// never got their words, one at a time, as a dictation into no app with the
// Writing Profile it had. The words go into the entry, and nowhere else.

#include <QList>
#include <QObject>

namespace speecher {

class FileTranscriptionSession;
class HistoryStore;
class ProviderRegistry;
class SettingsStore;

class TranscribeSaved : public QObject {
    Q_OBJECT

public:
    TranscribeSaved(HistoryStore &history, SettingsStore &settings, ProviderRegistry &providers,
                    QObject *parent = nullptr);

    // After those already asked for.
    void transcribe(qint64 id);
    // Whether id waits its turn or has it.
    bool has(qint64 id) const { return m_ids.contains(id); }

signals:
    void changed();

private:
    void next();

    HistoryStore &m_history;
    SettingsStore &m_settings;
    FileTranscriptionSession *m_session;
    // The one running first, and its audio: once deleted, its number may be
    // another entry's.
    QList<qint64> m_ids;
    QString m_audio;
};

} // namespace speecher
