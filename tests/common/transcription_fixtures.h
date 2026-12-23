#pragma once

#include "test_doubles.h"

#include "core/SettingsStore.h"
#include "providers/ProviderRegistry.h"
#include "transcribe/FileTranscriptionSession.h"

#include <QFile>
#include <QTemporaryDir>
#include <QTest>
#include <QThread>
#include <QtMath>

#include <cmath>
#include <functional>
#include <memory>
#include <optional>

namespace speecher::test {

// What the scripted transcribers saw. Owned by the test, because the session
// deletes each file's transcriber once the file is done.
struct Script {
    bool expireFirstStream = false;
    // What the first stream received before it ended, with expireFirstStream.
    qsizetype firstStreamBytes = 0;
    int attempts = 0;
    qsizetype bytes = 0;
    QStringList vocabulary;
    QString language;
    TranscriptTiming timing = TranscriptTiming::None;
    std::optional<SpeechCleanup> cleanup;
    // Sent with each finished input, timed from the start of its attempt.
    QList<TranscriptSegment> segments;
    // Called with each chunk of audio sent.
    std::function<void()> audioSent;
    // How long each preparation takes on the worker.
    int prepareDelayMs = 0;
    // Each attempt connects as it starts, as the Custom Endpoint's does.
    bool connects = false;
};

// Answers a finished input with how many bytes of audio it received, and can
// end its first stream early the way a Codex session expires mid-file.
class ScriptedTranscriber final : public SpeechTranscriber {
public:
    ScriptedTranscriber(Script *script, QObject *parent)
        : SpeechTranscriber(parent)
        , m_script(script)
    {
    }

    bool requiresRefresh(const SpeechSettings &, const AccountSettings &) const override { return false; }
    std::optional<ProviderFailure> prepare(const SpeechSettings &, const AccountSettings &) override
    {
        return std::nullopt;
    }
    std::optional<PreparationJob> createPrepareJob(const SpeechSettings &, const AccountSettings &) override
    {
        if (m_script->prepareDelayMs == 0) {
            return std::nullopt;
        }
        return PreparationJob{.run = [ms = m_script->prepareDelayMs]() -> std::optional<ProviderFailure> {
            QThread::msleep(ms);
            return std::nullopt;
        }};
    }

    void startAttempt(quint64 attemptId, const SpeechSettings &settings, const SpeechAttemptOptions &options) override
    {
        m_attemptId = attemptId;
        ++m_script->attempts;
        m_script->vocabulary = settings.vocabulary;
        m_script->language = settings.language;
        m_script->timing = options.timing;
        m_script->cleanup = options.cleanup;
        m_bytes = 0;
        if (m_script->connects) {
            emit attemptConnected(attemptId);
        }
    }

    // Audio for an attempt this transcriber is not on goes nowhere.
    void sendAudio(quint64 attemptId, const QByteArray &pcm) override
    {
        if (attemptId != m_attemptId) {
            return;
        }
        m_script->bytes += pcm.size();
        m_bytes += pcm.size();
        if (m_script->audioSent) {
            m_script->audioSent();
        }
        if (m_script->expireFirstStream && m_script->attempts == 1) {
            m_script->firstStreamBytes += pcm.size();
            emit finalTranscript(attemptId, QStringLiteral("before"));
            emit attemptCompleted(attemptId);
        }
    }

    void finishInput(quint64 attemptId) override
    {
        if (!m_script->segments.isEmpty()) {
            emit attemptSegments(attemptId, m_script->segments);
        }
        emit finalTranscript(attemptId, m_script->cleanup ? QStringLiteral("Cleaned words.")
                                                        : QStringLiteral("heard %1").arg(m_bytes));
        emit attemptCompleted(attemptId);
    }

    void cancelAttempt(quint64) override {}

private:
    Script *m_script;
    quint64 m_attemptId = 0;
    qsizetype m_bytes = 0;
};

// A 440 Hz tone, half a second unless ms says, as 44.1 kHz stereo s16, so
// the file has to be downmixed and resampled on its way to the provider.
inline void writeWav(const QString &path, int ms = 500)
{
    constexpr int rate = 44100;
    constexpr int channels = 2;
    QByteArray data;
    for (int i = 0; i < rate * ms / 1000; ++i) {
        const auto sample = qint16(8000 * std::sin(2 * M_PI * 440 * i / rate));
        for (int c = 0; c < channels; ++c) {
            data.append(reinterpret_cast<const char *>(&sample), 2);
        }
    }
    QFile file(path);
    QVERIFY(file.open(QIODevice::WriteOnly));
    file.write(wavBytes(data, rate, channels));
}

// 100 ms of 16 kHz mono s16 at one level, as a microphone delivers it: 0 is
// silence, 8000 is well above Skip silence's default threshold.
inline QByteArray microphoneChunk(qint16 level)
{
    QByteArray chunk;
    for (int i = 0; i < 1600; ++i) {
        chunk.append(reinterpret_cast<const char *>(&level), 2);
    }
    return chunk;
}

inline QString readFile(const QString &path)
{
    QFile file(path);
    return file.open(QIODevice::ReadOnly) ? QString::fromUtf8(file.readAll()).trimmed() : QString();
}

// A suite whose speech provider, claude, answers from m_script and whose
// refiner, openai, notes what it was asked.
class TranscriptionSuite : public QObject {
protected:
    // Clears the settings and starts over with those two providers.
    void resetProviders()
    {
        SettingsStore().raw().clear();
        QVERIFY(m_dir.isValid());
        m_registry = std::make_unique<ProviderRegistry>();
        m_script = {};
        m_registry->registerSpeechProvider({QStringLiteral("claude"), QStringLiteral("Scripted")},
                                           [this](QObject *parent) {
                                               return new ScriptedTranscriber(&m_script, parent);
                                           });
        m_refinedWith.clear();
        m_refinedVocabulary.clear();
        m_refinedLanguage.clear();
        m_registry->registerRefinementProvider({QStringLiteral("openai"), QStringLiteral("Fake")},
                                               [this](QObject *parent) {
                                                   auto *refiner = new FakeRefiner(parent);
                                                   connect(refiner, &TranscriptRefiner::completed, this, [this, refiner] {
                                                       m_refinedWith = {refiner->lastStyle, refiner->lastTone};
                                                       m_refinedVocabulary = refiner->lastVocabulary;
                                                       m_refinedLanguage = refiner->lastContext.spokenLanguage;
                                                   });
                                                   refiner->autoComplete = true;
                                                   refiner->autoCompleteText = QStringLiteral("Heard it.");
                                                   return refiner;
                                               });
    }

    // A batch that hears with service and refines nothing, under the Other
    // profile with no cleanup level or tone.
    static RunOverrides speechOnly(const QString &service = QStringLiteral("claude"))
    {
        RunOverrides run;
        run.writingProfile = WritingProfile::Other;
        run.cleanupLevel = QStringLiteral("none");
        run.tone = QStringLiteral("none");
        run.speech = ServiceChoice{service};
        run.refinement = ServiceChoice{kNoRefinementProvider};
        return run;
    }

    QTemporaryDir m_dir;
    std::unique_ptr<ProviderRegistry> m_registry;
    Script m_script;
    // Style and tone the last refinement ran with.
    QStringList m_refinedWith;
    QStringList m_refinedVocabulary;
    // The Spoken Language the last refinement was told.
    QString m_refinedLanguage;
};

// Both sides of a call as its audio file has them: speech at level for each
// stretch, in milliseconds, and silence between.
struct Said {
    int side;
    int startMs;
    int endMs;
    qint16 level = 8000;
};
inline void writeCall(const QString &path, int ms, const QList<Said> &said)
{
    QByteArray frames(qsizetype(ms) * 16 * 4, '\0');
    auto *samples = reinterpret_cast<qint16 *>(frames.data());
    for (const Said &part : said) {
        for (qsizetype frame = part.startMs * 16; frame < part.endMs * 16; ++frame) {
            samples[frame * 2 + part.side] = part.level;
        }
    }
    QFile file(path);
    QVERIFY(file.open(QIODevice::WriteOnly));
    file.write(wavBytes(frames, 16000, 2));
}

} // namespace speecher::test
