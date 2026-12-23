#pragma once

#include "core/AppSettings.h"
#include "core/SpeakerTurns.h"
#include "core/VoicePrint.h"
#include "dictation/DictationPlan.h"
#include "recording/RecordingStatus.h"
#include "recording/RecordingTranscript.h"

#include <QDeadlineTimer>
#include <QElapsedTimer>
#include <QHash>
#include <QObject>
#include <QPointer>
#include <QTimer>

#include <functional>
#include <memory>
#include <optional>

namespace speecher {

class AudioInput;
class EchoCanceller;
class ProviderRegistry;
class RecordingAudio;
class RecordingMicrophone;
class RecordingStream;
class RecordingSystemAudio;
class SpeakerAudio;
class SettingsStore;

// Whether one of providers' speech services streams final text, for
// planRecording.
StreamsFinalText streamsFinalText(ProviderRegistry &providers);

// What one recording is started with; the rest comes from RecordingSettings.
struct RecordingRequest {
    // The file to write (meetings start --to), or empty for one in the
    // recordings folder named by title and the time.
    QString path{};
    // The name the person gave it, which also names its file; may be empty.
    QString title{};
    // Terms for this recording alone, ahead of the saved ones (--vocab-file).
    QStringList vocabulary{};
    // meetings start --mic-only, over RecordingSettings::systemAudio.
    bool microphoneOnly = false;
    // Everyone is in one room and heard by the microphone, which is nobody's
    // own: its speakers are told apart, and nothing else is recorded.
    bool room = false;
    // One Speecher closed during goes on, in its files: its History Entry, how
    // far it had come, and the highest number a speaker has in it.
    struct GoesOn {
        qint64 historyId = 0;
        qint64 atMs = 0;
        int speakers = 0;
    };
    std::optional<GoesOn> goesOn{};
};

// Someone in the recording, as its lines name them, and when they spoke, in
// milliseconds from the recording's start.
struct RecordingSpeaker {
    QString speaker;
    QList<SpeakerTurn> turns;
};

// Records a call into a transcript file until stop(), with its own inputs
// and providers, beside any dictation: the microphone as "me" and, where the
// platform captures it, system audio as "them", or as "Speaker 1" and so on
// where this computer can tell them apart, each with its own speech
// stream, their lines appended to the one file as they come. Each final text
// a speech provider streams becomes a line, timed from the recording's start;
// partials are never written, except the one a dropped stream leaves. A line
// carries the time its text was finalised, as streamed finals come with no
// timings, so the two streams' lines can arrive slightly out of order. The
// recording ends an utterance itself at a pause or once it runs long, and
// again at a stop, so a provider that finalizes only when asked (Codex) or
// uploads each utterance on its own (the speech server) still writes lines
// while it runs. It starts once the microphone's stream connects and system
// audio's connects or fails; a stream that drops after that reconnects until
// the recording stops, and one that stops leaves the other recording. Once
// neither stream has heard speech for RecordingSettings::autoStopMinutes, it
// stops itself.
class RecordingSession : public QObject {
    Q_OBJECT

public:
    // Starting: from start() until both streams have settled. Stopping: from
    // stop() until the last utterances are written.
    enum class Phase { Off, Starting, Recording, Stopping };

    using InputFactory = std::function<AudioInput *(QObject *parent)>;
    // Takes why echo cancellation is off, when it is.
    using EchoCancellerFactory = std::function<std::unique_ptr<EchoCanceller>(QString *warning)>;
    // Takes why a recording could not start, or nothing once it runs.
    using StartDone = std::function<void(const QString &error)>;

    // Without createSystemAudio, or when it makes none, a recording takes the
    // microphone alone. createEchoCanceller is asked for one only beside
    // system audio; with one, the microphone is told to keep silence.
    RecordingSession(SettingsStore *settings,
                     ProviderRegistry *providers,
                     InputFactory createMicrophone,
                     InputFactory createSystemAudio = {},
                     EchoCancellerFactory createEchoCanceller = {},
                     QObject *parent = nullptr);
    ~RecordingSession() override;

    // From the start's done until stopped is emitted.
    bool isRecording() const;
    // Whether one microphone hears everyone, from the start on.
    bool inRoom() const { return m_room; }
    // Whether it leaves the call's audio alone, from the start on.
    bool microphoneOnly() const { return m_microphoneOnly; }
    Phase phase() const;
    RecordingStatus status() const;
    // Who has spoken, the microphone first, even before it has: the call as
    // one until its speakers are told apart. Empty while none records.
    QList<RecordingSpeaker> speakers() const;
    // Starts recording as request asks. Calls done once, perhaps before
    // returning: when the recording runs, or with why it cannot (already
    // recording or starting, a speech provider that does not stream final
    // text, a file that cannot be created, a microphone that cannot start, no
    // provider that connects for the microphone), in which case no file is
    // left.
    void start(const RecordingRequest &request, StartDone done);
    // Stops the inputs; the last utterances, and the audio's file, are still
    // written before stopped is emitted. While starting, cancels the start:
    // its done takes recordingCancelledText() and no file is left.
    void stop();
    // Ends the recording at once and removes its file, for a start whose
    // caller stopped waiting and so took it for a failure.
    void discard();
    // Names the recording running; its file keeps the name it started with.
    void setTitle(const QString &title);
    // Names someone on the call, in the lines written and those to come. A name
    // someone else has makes the two one person.
    void renameSpeaker(const QString &from, const QString &to);
    // While a dictation holds the microphone, the microphone's stream sends
    // silence and shows paused; system audio records on.
    void setDictating(bool dictating);
    // While paused nothing is heard, and the recording's clock runs on. Nothing
    // unless one records; its stop ends it.
    void setPaused(bool paused);
    bool isPaused() const { return m_paused; }
    // The recording that went on as this one, if any.
    const std::optional<RecordingRequest::GoesOn> &goesOn() const { return m_goesOn; }
    // While a dictation listens, pauses and all. Each one that listens while
    // the recording runs, or already did when it started, writes one line
    // saying so.
    void setDictationListening(bool listening);

    // How long one minute of Stop after silence lasts, for tests.
    static void setAutoStopMinuteMs(int ms);

signals:
    void recordingChanged(bool recording);
    void phaseChanged();
    void titleChanged();
    void speakerRenamed(const QString &from, const QString &to);
    // The recording runs, writing to path; title is its name, or empty.
    void started(const QString &path, const QString &title);
    // A line the file took.
    void lineWritten(const speecher::HistoryLine &line);
    void pausedChanged();
    // Someone began, went on or stopped speaking.
    void speakersChanged();
    // How one of the speakers told apart sounds, once they have said enough.
    void voiceHeard(const QString &speaker, const speecher::VoicePrint &print);
    // A stream's input level, 0 to 1, at most 20 times a second each.
    void levelChanged(const QString &speaker, float level);
    // While recording, a stream reconnects, connects again, stops on its
    // own, pauses for a dictation or resumes, misses an utterance or starts
    // losing audio, echo cancellation turns off as system audio stops, or the
    // file first fails to take a line. Not for more audio lost or more lines
    // missed, which can come with every chunk or line.
    void problemChanged();
    // The finished recording's last status, its audio file's with it.
    void stopped(const speecher::RecordingStatus &status);

private:
    // One input, its speech stream and the utterances the recording cuts.
    struct Stream {
        RecordingStream *speech = nullptr;
        RecordingStreamStatus status;
        // From the start until the stream first connects or fails.
        bool connecting = false;
        bool utteranceOpen = false;
        // Runs from the latest speech until a pause ends the utterance, but for
        // a call whose speakers are told apart, which comes in bursts: there
        // the quiet audio since then is counted.
        QTimer pauseTimer;
        qsizetype quietBytes = 0;
        // When someone was heard talking in it, for speakers(): at once, before
        // the audio waits for the tracker.
        QList<SpeakerTurn> turns;
        // Where in the audio it hears each utterance began, and when that was.
        struct Begin {
            qint64 audioMs;
            qint64 atMs;
            // Where in the audio its speech ended, once it did.
            std::optional<qint64> spokenUntilMs{};
        };
        QList<Begin> begins;
        qsizetype heardBytes = 0;
        // Audio heard since the open utterance began.
        qsizetype utteranceBytes = 0;
        // Where it began, on m_speakers' clock.
        qint64 utteranceStartMs = 0;
        // Since the level was last reported.
        QElapsedTimer levelReported;
        // How loud its latest audio was, for as long as says what its
        // background is, and whether the last of it may be quiet speech.
        QList<float> levels;
        bool maybeSpeech = false;
        // How loud its source is now, and how much audio came from it.
        float sourceLevel = 0;
        qsizetype sourceBytes = 0;
    };

    void connectStream(Stream &stream);
    // The stream hears input, which source feeds: the same, or the source with
    // its speakers told apart.
    void startStream(Stream &stream, AudioInput *source, AudioInput *input, const AppSettings &settings);
    QString speakerOf(const Stream &stream, qint64 startMs, qint64 endMs) const;
    QString nameOf(int speaker) const;
    // Once somebody is told apart, gives them what the call had as one: its
    // name, where the person gave it one, or else its lines.
    void nameFirstSpeaker();
    void handleStreamConnected(Stream &stream);
    void finishStartOnceSettled();
    void stopSystemAudio();
    void listeningFinished(Stream &stream);
    // Whether the stream hears several people: the call, or everyone in a room.
    bool isShared(const Stream &stream) const;
    void silenceInputs();
    void markDictation();
    void trackUtterance(Stream &stream, const QByteArray &pcm);
    // The stream's latest audio, ms of it up to endMs, has someone talking or
    // not.
    void noteTalking(Stream &stream, bool talking, qint64 endMs, qint64 ms);
    bool hearsQuietSpeech(Stream &stream, float level) const;
    void endUtterance(Stream &stream);
    void forgetUtterance(Stream &stream);
    void extendStop();
    // startMs and endMs: when it was spoken, for a line someone did.
    void writeLine(const QString &speaker, const QString &text, qint64 startMs = -1, qint64 endMs = -1);
    // When the audio a stream heard at audioMs was spoken.
    static qint64 spokenAt(const Stream &stream, qint64 audioMs);
    // Where in the audio the speech from startMs to endMs ends, less the pause
    // that ended its utterance.
    static qint64 spokenUntil(const Stream &stream, qint64 startMs, qint64 endMs);
    void handleStreamFinished(Stream &stream, const QString &error);
    void handleSystemAudioFailed();
    void stopCancellingEcho();
    // The state a live stream shows: the microphone's pauses for a dictation.
    RecordingStreamStatus::State liveState(const Stream &stream) const;
    void releaseInputs();
    void abandon(const QString &error);
    void finish();
    void settle(const RecordingStatus &last);
    void setPhase(Phase phase);
    // Since the recording started, less the time Speecher was closed.
    qint64 elapsedMs() const;
    // Takes back the files of a recording that didn't start.
    void removeFiles();

    SettingsStore *m_settings;
    ProviderRegistry *m_providers;
    InputFactory m_createMicrophone;
    InputFactory m_createSystemAudio;
    EchoCancellerFactory m_createEchoCanceller;
    // The pending start's done.
    StartDone m_startDone;
    Stream m_me;
    Stream m_them;
    // What the microphone's stream reads.
    QPointer<RecordingMicrophone> m_microphone;
    // What system audio's stream reads, when the recording takes it.
    QPointer<RecordingSystemAudio> m_systemAudio;
    bool m_room = false;
    bool m_microphoneOnly = false;
    // The shared stream's audio with who speaks in it, where this computer can
    // tell.
    QPointer<SpeakerAudio> m_speakers;
    // When that audio began, which its speakers' turns count from; -1 before.
    qint64 m_callStartMs = -1;
    // The names given to its speakers, by number, and to them all as one.
    QHash<int, QString> m_names;
    QString m_callName;
    // Somebody was, since when each has a name of their own.
    bool m_toldApart = false;
    // Why Speecher's echo canceller is off: it could not start, or system
    // audio stopped.
    QString m_echoCancellationWarning;
    bool m_dictating = false;
    bool m_paused = false;
    // Whether the dictation listens, and whether its line is written.
    bool m_dictationListening = false;
    bool m_dictationMarked = false;
    RecordingTranscript m_transcript;
    QString m_title;
    // Both sides' audio, where the person keeps it or a second pass hears it.
    RecordingAudio *m_audio = nullptr;
    // Runs from the last speech either stream heard until it stops the
    // recording.
    QTimer m_silence;
    QElapsedTimer m_clock;
    std::optional<RecordingRequest::GoesOn> m_goesOn;
    Phase m_phase = Phase::Off;
    // Ends a stop the provider never finishes.
    QTimer m_stopDeadline;
    // When a stop gives up on the provider, however much it still answers.
    QDeadlineTimer m_stopLimit;
    // How long a stop waits for each utterance left, as long as the provider
    // may take to answer one.
    int m_utteranceAnswerTimeoutMs = 0;
    // Skip silence's threshold, which says what audio is speech.
    int m_voiceThreshold = 0;
    // Lines the file did not take, and why the first did not.
    int m_unwrittenLines = 0;
    QString m_writeError;
    bool m_stoppedAfterSilence = false;
    // From finish() until stopped.
    bool m_finishing = false;
};

} // namespace speecher
