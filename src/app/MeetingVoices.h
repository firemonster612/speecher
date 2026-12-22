#pragma once

// Knows the people in meetings by their voices: it learns whoever the person
// names, from the meeting's audio once it is over, and names them in later
// ones, as it is recorded and after, learning more of them from each. A voice
// that only may be theirs is a question until the person answers. All of it on
// this computer.

#include "app/VoiceStore.h"

#include <QObject>
#include <QPointer>
#include <QSet>
#include <QString>

#include <functional>

namespace speecher {

class HistoryKeeper;
class HistoryStore;
class ProviderRegistry;
class RecordingSession;
class SettingsStore;
class VoicesInFile;

class MeetingVoices final : public QObject {
    Q_OBJECT

public:
    // file: where it remembers them; empty for as long as this lives.
    MeetingVoices(HistoryStore &history, HistoryKeeper &keeper, SettingsStore &settings, ProviderRegistry &providers,
                  RecordingSession &recording, const QString &file, QObject *parent = nullptr);

    // Whether this Speecher can, and whether the person lets it.
    bool available() const;
    bool on() const;
    const VoiceMemory &memory() const;

    // Gives a meeting's lines by from, running or finished, to to; the same
    // name says it is them. With remember, to is known in later meetings too.
    // False when the meeting's file refused it.
    bool nameSpeaker(qint64 meeting, const QString &from, const QString &to, bool remember);
    // The person changed who said some of a meeting's lines, so what it
    // taught is learned again.
    void linesChanged(qint64 meeting);
    // speaker in the meeting isn't who they sound like. Returns their name
    // now, a number again where Speecher had named them.
    QString decline(qint64 meeting, const QString &speaker);
    void forget(const QString &name);

    // Learns and names the voices in a finished meeting's audio, unless it has
    // since its lines changed, then calls done, if context still lives. At
    // once where there is nothing to do.
    void listen(qint64 meeting, const QObject *context, std::function<void()> done);

signals:
    void changed();

private:
    struct Waiting {
        qint64 meeting;
        QPointer<const QObject> context;
        std::function<void()> done;
    };
    // A meeting is deleted: what it taught stays, as no meeting's.
    void outlive(qint64 meeting);
    // What was heard in it so far no longer counts.
    void stopListeningTo(qint64 meeting);
    void listenNext();
    // Whether there is anything to listen to in it, which then is under way.
    bool start(qint64 meeting);
    void learn(qint64 meeting, const QMap<QString, VoicePrint> &voices);
    void recognize(qint64 meeting, const QString &speaker, const VoicePrint &print);

    HistoryStore &m_history;
    HistoryKeeper &m_keeper;
    SettingsStore &m_settings;
    ProviderRegistry &m_providers;
    VoiceStore m_store;
    QList<Waiting> m_waiting;
    // The meetings listened to since their lines changed.
    QSet<qint64> m_listened;
    // What it listens to, the first waiting.
    VoicesInFile *m_file = nullptr;
};

} // namespace speecher
