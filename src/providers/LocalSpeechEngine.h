#pragma once

#include "core/AppSettings.h"
#include "core/SpeakerTurns.h"
#include "providers/SpeechTranscriber.h"

#include <QByteArray>
#include <QList>
#include <QString>

#include <functional>
#include <memory>
#include <optional>
#include <vector>

namespace speecher {

// Resolve a raw final hypothesis against the stream's committed text.
QString finalStreamText(const QString &committed, const QString &rawFinal);

// A Local Model loaded once, with a session of its own for each use of it, and
// unloaded with the engine. create() is transcribe.cpp behind Speecher's own
// types: its pre-1.0 ABI stops here. Every call blocks. Sessions may open and
// run on different threads, but only one call runs at a time on all of an
// engine's sessions; LocalSpeechWorker sees to that.
class LocalSpeechEngine {
public:
    struct Device {
        enum class Type {
            Cpu,
            Gpu,
            IntegratedGpu,
            Accelerator,
        };
        // Stable hardware id (the PCI bus id), empty when the backend has none.
        QString id;
        // What a person would call it, e.g. "Apple M4 Max".
        QString description;
        // cpu, metal, vulkan, cuda, ...
        QString kind;
        Type type = Type::Cpu;
        quint64 memoryTotalBytes = 0;
        // The same as the total for the CPU on macOS, where ggml doesn't say.
        quint64 memoryFreeBytes = 0;
    };

    // The devices inference can run on. The first call loads the backends.
    static QList<Device> devices();

    struct StreamText {
        // Append-only while the stream runs.
        QString committed;
        QString tentative;
    };

    // One stream or run's state on the loaded model, which several sessions
    // share. A session goes before the engine it was opened on.
    class Session {
    public:
        virtual ~Session() = default;
        // Audio is 16 kHz mono signed 16-bit PCM. spokenLanguage is a
        // SpeechSettings::language: the model's hint, or none for Automatic,
        // which the model detects. A call that fails without setting error
        // was aborted.
        virtual std::optional<QString> transcribe(const QByteArray &pcm16, const QString &spokenLanguage,
                                                  QString *error) = 0;
        // The same, and when each part of the text was spoken. segments stays
        // empty unless the model gives timing: Whisper-style models time
        // whole segments, Parakeet and Cohere Transcribe 2 words.
        virtual std::optional<QString> transcribeTimed(const QByteArray &pcm16, const QString &spokenLanguage,
                                                       TranscriptTiming timing,
                                                       QList<TranscriptSegment> *segments, QString *error) = 0;
        // Ends any stream before.
        virtual bool beginStream(const QString &spokenLanguage, QString *error) = 0;
        virtual bool feed(const QByteArray &pcm16, StreamText *text, QString *error) = 0;
        // The whole final transcript, preserving committed text if the raw
        // hypothesis shrank below it.
        virtual std::optional<QString> finalize(QString *error) = 0;
    };

    // The one that runs modelPath: transcribe.cpp's, or the NPU's for a file
    // made for it.
    static std::unique_ptr<LocalSpeechEngine> createFor(const QString &modelPath);
    virtual ~LocalSpeechEngine() = default;

    // Who has spoken in a run of audio so far.
    struct Speakers {
        // In no particular order. An open one ends at settledMs.
        QList<SpeakerTurn> turns;
        // How far into the audio the turns are certain.
        qint64 settledMs = 0;
    };

    // A stream that tells speakers apart, on a diarization model. It goes
    // before the engine it was opened on.
    class SpeakerSession {
    public:
        virtual ~SpeakerSession() = default;
        // Starts the audio over. Live, the turns settle about a second behind
        // it; otherwise 30 s behind, for a little more accuracy and a
        // fraction of the work. As in Session, a call that fails without
        // setting error was aborted, and either way the stream is over.
        virtual bool begin(bool live, QString *error) = 0;
        // Every turn since begin(), after pcm16 more audio.
        virtual bool feed(const QByteArray &pcm16, Speakers *speakers, QString *error) = 0;
        // Settles the rest and ends the stream.
        virtual bool finish(Speakers *speakers, QString *error) = 0;
    };

    enum class LoadResult { Loaded, OutOfMemory, Failed };
    // Once. An explicit backend or card that cannot take the model fails the
    // load rather than falling back to another.
    virtual LoadResult load(const QString &modelPath, const LocalRunsOn &runsOn, QString *error) = 0;
    // Whether the memory free where the model would run takes it.
    virtual bool hasRoomFor(const QString &modelPath, const LocalRunsOn &runsOn) const = 0;
    // Where the loaded model runs, e.g. "NVIDIA GeForce RTX 3060 (CUDA)";
    // empty while none is loaded.
    virtual QString runsOnDescription() const = 0;
    virtual bool streams() const = 0;
    // A session on the loaded model; shouldAbort is polled during its calls,
    // and returning true makes the running one stop. Null with error set when
    // it can't open.
    virtual std::unique_ptr<Session> openSession(std::function<bool()> shouldAbort, QString *error) = 0;
    // The same on a diarization model.
    virtual std::unique_ptr<SpeakerSession> openSpeakerSession(std::function<bool()> shouldAbort, QString *error) = 0;
};

// pcm16 as samples in [-1, 1].
std::vector<float> floatPcm(const QByteArray &pcm16);

// The Speed Test: seconds the session's model takes for 10 s of speech,
// measured on a bundled clip after one untimed run of it.
std::optional<double> speedTestSeconds(LocalSpeechEngine::Session &session, QString *error);

} // namespace speecher
