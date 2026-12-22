#include "common/test_suites.h"
#include "common/test_http.h"
#include "common/transcription_fixtures.h"

#include "core/EchoCanceller.h"
#include "core/settings/SettingsKeys.h"
#include "providers/EndpointSpeechTranscriber.h"
#include "providers/SpeechChain.h"
#include "recording/RecordingPresentation.h"
#include "recording/RecordingSession.h"
#include "recording/SystemAudioPresentation.h"

#include <QFileInfo>
#include <QPointer>
#include <QRegularExpression>
#include <QScopeGuard>
#include <QSignalSpy>

#include <algorithm>
#include <utility>
#ifdef Q_OS_UNIX
#include <csignal>
#include <sys/resource.h>
#endif

using namespace speecher;
using namespace speecher::test;

namespace {

qsizetype byteCount(const QList<QByteArray> &chunks)
{
    qsizetype bytes = 0;
    for (const QByteArray &chunk : chunks) {
        bytes += chunk.size();
    }
    return bytes;
}

// The text of each "[hh:mm:ss] me: text" line of a recording; a line in any
// other shape is kept whole, so a comparison shows it.
QStringList recordedTexts(const QString &path)
{
    static const QRegularExpression line(QStringLiteral("^\\[\\d\\d:\\d\\d:\\d\\d\\] me: (.+)$"));
    QStringList texts;
    for (const QString &written : readFile(path).split(QLatin1Char('\n'), Qt::SkipEmptyParts)) {
        const QRegularExpressionMatch match = line.match(written);
        texts << (match.hasMatch() ? match.captured(1) : written);
    }
    return texts;
}

// Each line of a recording as "speaker: text", without its time.
QStringList recordedLines(const QString &path)
{
    QStringList lines = readFile(path).split(QLatin1Char('\n'), Qt::SkipEmptyParts);
    for (QString &line : lines) {
        line.remove(QRegularExpression(QStringLiteral("^\\[\\d\\d:\\d\\d:\\d\\d\\] ")));
    }
    return lines;
}

// What a FakeEchoCanceller was given, kept by the test, as the recording
// destroys the canceller once it is flushed.
struct EchoCancellerLog {
    QList<QByteArray> references;
    int flushes = 0;
};

// Holds the microphone's last delayBytes back, as a canceller holds audio
// until the system audio it echoes has arrived, and logs the rest.
class FakeEchoCanceller final : public EchoCanceller {
public:
    explicit FakeEchoCanceller(EchoCancellerLog *log, qsizetype delayBytes = 0)
        : m_log(log)
        , m_delayBytes(delayBytes)
    {
    }

    void addReference(const QByteArray &pcm) override { m_log->references << pcm; }
    QByteArray process(const QByteArray &microphonePcm) override
    {
        m_held += microphonePcm;
        const QByteArray released = m_held.left(std::max<qsizetype>(0, m_held.size() - m_delayBytes));
        m_held.remove(0, released.size());
        return released;
    }
    QByteArray flush() override
    {
        ++m_log->flushes;
        return std::exchange(m_held, {});
    }

private:
    EchoCancellerLog *m_log;
    qsizetype m_delayBytes;
    QByteArray m_held;
};

} // namespace

class RecordingSessionTests : public TranscriptionSuite {
    Q_OBJECT

private slots:
    void init()
    {
        resetProviders();
        m_codexes.clear();
    }

    // Each final is written as it arrives, and so is the partial a stream
    // leaves when the provider ends it; the next stream carries on, and
    // stopping writes the last one.
    void aRecordingAppendsFinalsInOrderThroughARollover()
    {
        SpeechAttemptPolicy::setStableAttemptMs(0);
        const auto restore = qScopeGuard([] { SpeechAttemptPolicy::setStableAttemptMs(10000); });
        registerStreamingCodex();
        SettingsStore settings;
        settings.edit([](AppSettings &draft) { draft.recording.first = ServiceChoice{QStringLiteral("codex")}; return true; });
        QPointer<FakeAudioInput> microphone;
        bool microphoneStopped = false;
        RecordingSession recording(&settings, m_registry.get(), [&](QObject *parent) {
            microphone = new FakeAudioInput(parent);
            microphone->onStop = [&microphoneStopped] { microphoneStopped = true; };
            return microphone.data();
        });
        QSignalSpy stopped(&recording, &RecordingSession::stopped);

        QString error;
        const QString path = startRecording(recording, QString(), &error);
        QVERIFY2(!path.isEmpty(), qPrintable(error));
        QVERIFY(path.startsWith(m_dir.filePath(QStringLiteral("recordings/"))));
        QVERIFY(recording.isRecording());
        microphone->pushAudio(microphoneChunk(8000));
        QTRY_VERIFY_WITH_TIMEOUT(!m_codex->audioChunks.isEmpty(), 10000);
        m_codex->emitPartialText(QStringLiteral("Can you"));
        m_codex->emitFinalText(QStringLiteral("Can you look at the retry logic?"));
        QCOMPARE(recordedTexts(path), QStringList{QStringLiteral("Can you look at the retry logic?")});

        m_codex->emitPartialText(QStringLiteral("I'll check"));
        m_codex->emitCompletion();
        QCOMPARE(m_codex->startCalls, 2);
        microphone->pushAudio(microphoneChunk(8000));
        m_codex->emitFinalText(QStringLiteral("it today."));
        m_codex->emitPartialText(QStringLiteral("Bye"));
        // The provider finishes the last utterance once the input ends.
        m_codex->autoCompleteOnFinish = false;
        recording.stop();
        QTRY_VERIFY(microphoneStopped);
        QTRY_COMPARE_WITH_TIMEOUT(m_codex->stopCalls, 1, 10000);
        QCOMPARE(stopped.count(), 0);
        m_codex->emitFinalText(QStringLiteral("Bye."));
        m_codex->emitCompletion();
        QTRY_COMPARE_WITH_TIMEOUT(stopped.count(), 1, 10000);

        QVERIFY(!recording.isRecording());
        QCOMPARE(stopped.first().first().value<RecordingStatus>().path, path);
        QCOMPARE(recordedTexts(path), QStringList({QStringLiteral("Can you look at the retry logic?"),
                                                   QStringLiteral("I'll check"), QStringLiteral("it today."),
                                                   QStringLiteral("Bye.")}));
    }

    // Without --to, a recording is named by its name and when it started, in
    // the folder and format the settings choose, and says so as it starts and
    // as each line goes in.
    void aRecordingNamesItsFileAndReportsItsLines()
    {
        registerStreamingCodex();
        SettingsStore settings;
        const QString folder = m_dir.filePath(QStringLiteral("calls"));
        settings.edit([&folder](AppSettings &draft) {
            draft.recording.first = ServiceChoice{QStringLiteral("codex")};
            draft.recording.folder = folder;
            draft.recording.format = RecordingFormat::PlainText;
            return true;
        });
        RecordingSession recording(&settings, m_registry.get(), [](QObject *parent) {
            return new FakeAudioInput(parent);
        });
        QSignalSpy started(&recording, &RecordingSession::started);
        QSignalSpy lines(&recording, &RecordingSession::lineWritten);
        std::optional<QString> outcome;
        recording.start({{}, QStringLiteral("Weekly sync")}, [&outcome](const QString &error) { outcome = error; });
        QTRY_VERIFY_WITH_TIMEOUT(outcome.has_value(), 10000);
        QCOMPARE(*outcome, QString());
        const QString path = recording.status().path;
        QVERIFY2(path.startsWith(folder + QStringLiteral("/weekly-sync-")) && path.endsWith(QStringLiteral(".txt")),
                 qPrintable(path));
        QCOMPARE(recording.status().title, QStringLiteral("Weekly sync"));
        QCOMPARE(started.size(), 1);
        QCOMPARE(started.first(), (QVariantList{path, QStringLiteral("Weekly sync")}));

        m_codex->emitFinalText(QStringLiteral("  Can you\nhear me?  "));
        QCOMPARE(lines.size(), 1);
        const auto line = lines.first().first().value<HistoryLine>();
        QCOMPARE(line.speaker, QStringLiteral("me"));
        QCOMPARE(line.text, QStringLiteral("Can you hear me?"));
        QCOMPARE(recordedTexts(path), QStringList{QStringLiteral("Can you hear me?")});
    }

    // Once neither side has spoken for Stop after silence, the recording
    // stops itself; speech puts that off.
    void aRecordingStopsAfterSilence()
    {
        RecordingSession::setAutoStopMinuteMs(1000);
        const auto restore = qScopeGuard([] { RecordingSession::setAutoStopMinuteMs(60000); });
        registerStreamingCodex();
        SettingsStore settings;
        settings.edit([](AppSettings &draft) {
            draft.recording.first = ServiceChoice{QStringLiteral("codex")};
            draft.recording.autoStopMinutes = 1;
            return true;
        });
        QPointer<FakeAudioInput> microphone;
        RecordingSession recording(&settings, m_registry.get(), [&](QObject *parent) {
            microphone = new FakeAudioInput(parent);
            return microphone.data();
        });
        QSignalSpy stopped(&recording, &RecordingSession::stopped);
        QString error;
        QVERIFY2(!startRecording(recording, QString(), &error).isEmpty(), qPrintable(error));
        for (int i = 0; i < 8; ++i) {
            QTest::qWait(150);
            microphone->pushAudio(microphoneChunk(8000));
        }
        QVERIFY(recording.isRecording());
        QCOMPARE(stopped.count(), 0);
        QTRY_COMPARE_WITH_TIMEOUT(stopped.count(), 1, 5000);
        QCOMPARE(recordingEnd(stopped.first().first().value<RecordingStatus>()).reason, RecordingEnd::Reason::Silence);
    }

    // meetings start --vocab-file's terms reach the speech provider ahead of the
    // saved ones, for this recording only.
    void aRecordingAddsItsTermsToTheVocabulary()
    {
        registerStreamingCodex();
        SettingsStore settings;
        settings.edit([](AppSettings &draft) {
            draft.recording.first = ServiceChoice{QStringLiteral("codex")};
            draft.vocabulary = {{QStringLiteral("Speecher")}};
            return true;
        });
        const QList<VocabularyEntry> saved = settings.dictationSnapshot().vocabulary;
        RecordingSession recording(&settings, m_registry.get(), [](QObject *parent) {
            return new FakeAudioInput(parent);
        });
        QString error;
        QVERIFY2(!startRecording(recording, QString(), &error, {QStringLiteral("readSharedChoice")}).isEmpty(),
                 qPrintable(error));
        QTRY_VERIFY_WITH_TIMEOUT(m_codex && m_codex->startCalls == 1, 10000);
        QCOMPARE(m_codex->lastVocabulary, QStringList({QStringLiteral("readSharedChoice"), QStringLiteral("Speecher")}));
        QCOMPARE(settings.dictationSnapshot().vocabulary, saved);
    }

    // A provider that finalizes only when asked, as Codex does, still writes
    // each utterance while the recording runs: a pause after speech ends it,
    // once, and quiet audio does not start another.
    void aRecordingEndsAnUtteranceAtAPause()
    {
        registerStreamingCodex();
        SettingsStore settings;
        settings.edit([](AppSettings &draft) { draft.recording.first = ServiceChoice{QStringLiteral("codex")}; return true; });
        QPointer<FakeAudioInput> microphone;
        RecordingSession recording(&settings, m_registry.get(), [&](QObject *parent) {
            microphone = new FakeAudioInput(parent);
            return microphone.data();
        });
        QString error;
        const QString path = startRecording(recording, QString(), &error);
        QVERIFY2(!path.isEmpty(), qPrintable(error));
        QTRY_VERIFY_WITH_TIMEOUT(m_codex && m_codex->startCalls == 1, 10000);
        const QStringList utterances{QStringLiteral("Can you look at the retry logic?"),
                                     QStringLiteral("It drops the last chunk.")};
        int ends = 0;
        m_codex->onEndUtterance = [&] { m_codex->emitFinalText(utterances.value(ends++)); };

        microphone->pushAudio(microphoneChunk(8000));
        microphone->pushAudio(microphoneChunk(0));
        QCOMPARE(ends, 0);
        QTRY_COMPARE_WITH_TIMEOUT(recordedTexts(path), utterances.mid(0, 1), 2000);
        for (int i = 0; i < 10; ++i) {
            microphone->pushAudio(microphoneChunk(0));
            QTest::qWait(100);
        }
        QCOMPARE(ends, 1);
        microphone->pushAudio(microphoneChunk(8000));
        QTRY_COMPARE_WITH_TIMEOUT(recordedTexts(path), utterances, 2000);
        QCOMPARE(ends, 2);
    }

    // A microphone turned down hears speech far under Skip silence's threshold.
    // A click, one chunk long, is none.
    void aRecordingHearsAQuietMicrophone()
    {
        registerStreamingCodex();
        SettingsStore settings;
        settings.edit([](AppSettings &draft) { draft.recording.first = ServiceChoice{QStringLiteral("codex")}; return true; });
        QPointer<FakeAudioInput> microphone;
        RecordingSession recording(&settings, m_registry.get(), [&](QObject *parent) {
            microphone = new FakeAudioInput(parent);
            return microphone.data();
        });
        QString error;
        const QString path = startRecording(recording, QString(), &error);
        QVERIFY2(!path.isEmpty(), qPrintable(error));
        QTRY_VERIFY_WITH_TIMEOUT(m_codex && m_codex->startCalls == 1, 10000);
        int ends = 0;
        m_codex->onEndUtterance = [&] { m_codex->emitFinalText(QStringLiteral("Quietly.")); ++ends; };
        for (const qint16 level : {13, 13, 13, 200, 13, 13}) {
            microphone->pushAudio(microphoneChunk(level));
        }
        QTest::qWait(1000);
        QCOMPARE(ends, 0);
        for (const qint16 level : {200, 200, 200, 13}) {
            microphone->pushAudio(microphoneChunk(level));
        }
        QTRY_COMPARE_WITH_TIMEOUT(recordedTexts(path), QStringList{QStringLiteral("Quietly.")}, 2000);
        QCOMPARE(ends, 1);
    }

    // Speech with no pause is ended at 25 s of audio, under Codex's 30 s
    // limit, and what follows is the next utterance.
    void aRecordingEndsALongUtteranceAt25Seconds()
    {
        registerStreamingCodex();
        SettingsStore settings;
        settings.edit([](AppSettings &draft) { draft.recording.first = ServiceChoice{QStringLiteral("codex")}; return true; });
        QPointer<FakeAudioInput> microphone;
        RecordingSession recording(&settings, m_registry.get(), [&](QObject *parent) {
            microphone = new FakeAudioInput(parent);
            return microphone.data();
        });
        QString error;
        const QString path = startRecording(recording, QString(), &error);
        QVERIFY2(!path.isEmpty(), qPrintable(error));
        QTRY_VERIFY_WITH_TIMEOUT(m_codex && m_codex->startCalls == 1, 10000);
        // Seconds of audio the provider had when asked each time.
        QList<qsizetype> heardAtEnds;
        m_codex->onEndUtterance = [&] {
            heardAtEnds << byteCount(m_codex->audioChunks) / (16000 * 2);
            m_codex->emitFinalText(QStringLiteral("Part %1.").arg(heardAtEnds.size()));
        };

        // 30 s, in the microphone's 100 ms chunks.
        for (int i = 0; i < 300; ++i) {
            microphone->pushAudio(microphoneChunk(8000));
        }
        // The recording works through all 30 s as fast as the CPU allows: about
        // 10 s on a macOS runner shared with the other suites.
        QTRY_COMPARE_WITH_TIMEOUT(recordedTexts(path), QStringList({QStringLiteral("Part 1."), QStringLiteral("Part 2.")}),
                                  30000);
        QCOMPARE(heardAtEnds, QList<qsizetype>({25, 30}));
    }

    // The Custom Endpoint records too: the pause after each utterance, or
    // the stop, uploads it and its text is a line. One the server fails is
    // missing, status says so while the recording goes on, and the next
    // still goes, with the text before as its prompt.
    void aRecordingWithTheEndpointUploadsEachUtteranceAndReportsOneThatFailed()
    {
        FakeServer server;
        for (const QByteArray &response :
             {httpResponse("200 OK", "application/json", "{\"text\":\"Can you look at the retry logic?\"}"),
              httpResponse("500 Internal Server Error", "application/json", "{\"error\":{\"message\":\"overloaded\"}}"),
              httpResponse("200 OK", "application/json", "{\"text\":\"It drops the last chunk.\"}")}) {
            server.route("POST /v1/audio/transcriptions", response);
        }
        SettingsStore settings;
        useEndpoint(settings, server);
        QPointer<FakeAudioInput> microphone;
        RecordingSession recording(&settings, m_registry.get(), [&](QObject *parent) {
            microphone = new FakeAudioInput(parent);
            return microphone.data();
        });
        QSignalSpy stopped(&recording, &RecordingSession::stopped);
        QString error;
        const QString path = startRecording(recording, QString(), &error);
        QVERIFY2(!path.isEmpty(), qPrintable(error));
        QSignalSpy problems(&recording, &RecordingSession::problemChanged);

        microphone->pushAudio(microphoneChunk(8000));
        QTRY_COMPARE_WITH_TIMEOUT(recordedTexts(path), QStringList{QStringLiteral("Can you look at the retry logic?")},
                                  3000);
        microphone->pushAudio(microphoneChunk(8000));
        QTRY_VERIFY_WITH_TIMEOUT(!recording.status().streams.first().problem.isEmpty(), 3000);
        QCOMPARE(recording.status().streams.first().problem,
                 QStringLiteral("An utterance could not be transcribed: Speech endpoint failed: overloaded"));
        QCOMPARE(problems.count(), 1);
        QCOMPARE(recording.status().streams.first().state, RecordingStreamStatus::State::Recording);

        microphone->pushAudio(microphoneChunk(8000));
        recording.stop();
        QTRY_COMPARE_WITH_TIMEOUT(stopped.count(), 1, 3000);
        QCOMPARE(recordedTexts(path), QStringList({QStringLiteral("Can you look at the retry logic?"),
                                                   QStringLiteral("It drops the last chunk.")}));
        // The stream recovered, but what it missed stays missed.
        const RecordingEnd end = recordingEnd(stopped.first().first().value<RecordingStatus>());
        QCOMPARE(end.missedUtterances, 1);
        QVERIFY(end.missedSpeech());
        QCOMPARE(server.requests.size(), 3);
        QVERIFY(server.requests.at(2).contains("Can you look at the retry logic?\r\n"));
    }

    // A recording that hears no speech uploads nothing and stops with
    // nothing missed.
    void aSilentRecordingWithTheEndpointUploadsNothing()
    {
        FakeServer server;
        SettingsStore settings;
        useEndpoint(settings, server);
        QPointer<FakeAudioInput> microphone;
        RecordingSession recording(&settings, m_registry.get(), [&](QObject *parent) {
            microphone = new FakeAudioInput(parent);
            return microphone.data();
        });
        QSignalSpy stopped(&recording, &RecordingSession::stopped);
        QString error;
        QVERIFY2(!startRecording(recording, QString(), &error).isEmpty(), qPrintable(error));

        for (int i = 0; i < 20; ++i) {
            microphone->pushAudio(microphoneChunk(0));
        }
        recording.stop();
        QTRY_COMPARE_WITH_TIMEOUT(stopped.count(), 1, 3000);
        const RecordingStatus status = stopped.first().first().value<RecordingStatus>();
        QCOMPARE(recordingStreamProblemText(status.streams.first()), QString());
        QCOMPARE(recordingWriteProblemText(status), QString());
        QVERIFY(server.requests.isEmpty());
    }

    // A stop ends the utterance being spoken once the microphone has
    // delivered its post-roll, so the upload carries it.
    void aRecordingStopUploadsTheMicrophonesPostRoll()
    {
        FakeServer server;
        server.route("POST /v1/audio/transcriptions", httpResponse("200 OK", "application/json", "{\"text\":\"Yes.\"}"));
        SettingsStore settings;
        useEndpoint(settings, server);
        QPointer<FakeAudioInput> microphone;
        RecordingSession recording(&settings, m_registry.get(), [&](QObject *parent) {
            microphone = new FakeAudioInput(parent);
            return microphone.data();
        });
        QSignalSpy stopped(&recording, &RecordingSession::stopped);
        QString error;
        const QString path = startRecording(recording, QString(), &error);
        QVERIFY2(!path.isEmpty(), qPrintable(error));

        const QByteArray postRoll = microphoneChunk(1234);
        microphone->pushAudio(microphoneChunk(8000));
        microphone->onStop = [&] { microphone->pushAudio(postRoll); };
        recording.stop();
        QTRY_COMPARE_WITH_TIMEOUT(stopped.count(), 1, 3000);
        QCOMPARE(recordedTexts(path), QStringList{QStringLiteral("Yes.")});
        QCOMPARE(server.requests.size(), 1);
        QVERIFY(server.requests.first().contains(microphoneChunk(8000) + postRoll));
    }

    // A provider that transcribes only once the audio ends cannot record yet,
    // and a microphone that cannot start leaves no file. A stream that fails
    // part way in a way a reconnect cannot mend stops, with the partial it
    // left written; the recording says why until it is stopped, and the
    // stopped recording still says it.
    void aRecordingRefusesWhatCannotRecordAndReportsAStoppedStream()
    {
        SettingsStore settings;
        settings.edit([](AppSettings &draft) { draft.recording.first = ServiceChoice{QStringLiteral("claude")}; return true; });
        bool microphoneStarts = true;
        RecordingSession recording(&settings, m_registry.get(), [&microphoneStarts](QObject *parent) {
            auto *microphone = new FakeAudioInput(parent);
            microphone->startResult = microphoneStarts;
            microphone->startError = QStringLiteral("No microphone was found.");
            return microphone;
        });
        QSignalSpy stopped(&recording, &RecordingSession::stopped);
        QString error;
        const QString refused = m_dir.filePath(QStringLiteral("refused.md"));
        QVERIFY(startRecording(recording, refused, &error).isEmpty());
        QCOMPARE(error, recordingNoServiceText());
        QVERIFY(!QFileInfo::exists(refused));

        registerStreamingCodex();
        settings.edit([](AppSettings &draft) { draft.recording.first = ServiceChoice{QStringLiteral("codex")}; return true; });
        microphoneStarts = false;
        const QString deaf = m_dir.filePath(QStringLiteral("deaf.md"));
        QVERIFY(startRecording(recording, deaf, &error).isEmpty());
        QCOMPARE(error, QStringLiteral("No microphone was found."));
        QVERIFY(!QFileInfo::exists(deaf));
        QVERIFY(!recording.isRecording());

        microphoneStarts = true;
        const QString path = startRecording(recording, m_dir.filePath(QStringLiteral("call.md")), &error);
        QCOMPARE(path, m_dir.filePath(QStringLiteral("call.md")));
        m_codex->emitFinalText(QStringLiteral("Said before."));
        m_codex->emitPartialText(QStringLiteral("And then"));
        m_codex->emitFailure(QStringLiteral("Unsupported audio"), false, SpeechPhase::Streaming,
                             ProviderFailureKind::Other);
        const RecordingStatus status = recording.status();
        QVERIFY(status.recording);
        QCOMPARE(status.path, path);
        QCOMPARE(status.streams.size(), 1);
        QCOMPARE(status.streams.first().speaker, QStringLiteral("me"));
        QCOMPARE(status.streams.first().state, RecordingStreamStatus::State::Stopped);
        QCOMPARE(status.streams.first().problem, QStringLiteral("Unsupported audio"));

        recording.stop();
        QCOMPARE(stopped.count(), 1);
        QVERIFY(!recording.isRecording());
        QCOMPARE(stopped.first().first().value<RecordingStatus>().streams.first().problem, QStringLiteral("Unsupported audio"));
        const QList<RecordingEnd::StreamStop> stops = recordingEnd(stopped.first().first().value<RecordingStatus>()).streamStops;
        QCOMPARE(stops.size(), 1);
        QCOMPARE(stops.first().speaker, QStringLiteral("me"));
        QCOMPARE(stops.first().problem, QStringLiteral("Unsupported audio"));
        QCOMPARE(recordedTexts(path), QStringList({QStringLiteral("Said before."), QStringLiteral("And then")}));
    }

    // The start answers only once a stream is up: when no provider connects
    // (signed out, offline, a second session refused), it fails with the
    // reason and leaves no file.
    void aRecordingThatNeverConnectsFailsToStart()
    {
        registerStreamingCodex(false);
        SettingsStore settings;
        settings.edit([](AppSettings &draft) { draft.recording.first = ServiceChoice{QStringLiteral("codex")}; return true; });
        RecordingSession recording(&settings, m_registry.get(), [](QObject *parent) {
            return new FakeAudioInput(parent);
        });
        const QString path = m_dir.filePath(QStringLiteral("never.md"));
        std::optional<QString> outcome;
        recording.start({path}, [&outcome](const QString &error) { outcome = error; });
        QTRY_VERIFY_WITH_TIMEOUT(m_codex && m_codex->startCalls == 1, 10000);
        QVERIFY(QFileInfo::exists(path));
        QVERIFY(!outcome);
        QVERIFY(!recording.isRecording());

        m_codex->emitFailure(QStringLiteral("Too many sessions"), true, SpeechPhase::Connect,
                             ProviderFailureKind::Network);
        QCOMPARE(outcome, std::optional<QString>(QStringLiteral("Too many sessions")));
        QVERIFY(!QFileInfo::exists(path));
        QVERIFY(!recording.isRecording());
    }

    // Stop while it connects cancels the start: its done hears so once, the
    // provider is let go and no file is left.
    void aRecordingCanBeCancelledWhileItConnects()
    {
        registerStreamingCodex(false);
        SettingsStore settings;
        settings.edit([](AppSettings &draft) { draft.recording.first = ServiceChoice{QStringLiteral("codex")}; return true; });
        QPointer<FakeAudioInput> microphone;
        RecordingSession recording(&settings, m_registry.get(), [&microphone](QObject *parent) {
            microphone = new FakeAudioInput(parent);
            return microphone.data();
        });
        const QString path = m_dir.filePath(QStringLiteral("cancelled.md"));
        QStringList outcomes;
        recording.start({path}, [&outcomes](const QString &error) { outcomes << error; });
        QTRY_VERIFY_WITH_TIMEOUT(m_codex && m_codex->startCalls == 1, 10000);
        int cancels = 0;
        m_codex->onCancelAttempt = [&cancels](quint64) { ++cancels; };
        QCOMPARE(recording.phase(), RecordingSession::Phase::Starting);

        recording.stop();
        QCOMPARE(outcomes, QStringList{recordingCancelledText()});
        QCOMPARE(recording.phase(), RecordingSession::Phase::Off);
        QCOMPARE(cancels, 1);
        QVERIFY(!microphone || !microphone->active);
        QVERIFY(!QFileInfo::exists(path));
        if (m_codex) {
            m_codex->emitConnected();
        }
        QCOMPARE(outcomes.size(), 1);
    }

    // A stream that drops keeps reconnecting, after growing pauses, for as
    // long as the microphone runs, even through failed connects. status says
    // it is reconnecting, the partial it left is written, and the words
    // spoken meanwhile go to the stream that returns.
    void aRecordingReconnectsADroppedStreamAndSendsWhatWaited()
    {
        registerStreamingCodex();
        SettingsStore settings;
        settings.edit([](AppSettings &draft) { draft.recording.first = ServiceChoice{QStringLiteral("codex")}; return true; });
        QPointer<FakeAudioInput> microphone;
        RecordingSession recording(&settings, m_registry.get(), [&](QObject *parent) {
            microphone = new FakeAudioInput(parent);
            return microphone.data();
        });
        QString error;
        const QString path = startRecording(recording, QString(), &error);
        QVERIFY2(!path.isEmpty(), qPrintable(error));
        m_codex->emitPartialText(QStringLiteral("Before the drop"));

        // A connect fails while the network is still down; the next gets
        // through.
        int connects = 0;
        m_codex->onStartAttempt = [this, &connects] {
            if (++connects < 2) {
                m_codex->emitFailure(QStringLiteral("Host unreachable"), true, SpeechPhase::Connect,
                                     ProviderFailureKind::Network);
                return;
            }
            m_codex->emitConnected();
        };
        m_codex->emitFailure(QStringLiteral("Connection reset"), true, SpeechPhase::Streaming,
                             ProviderFailureKind::Network);
        QCOMPARE(recording.status().streams.first().state, RecordingStreamStatus::State::Reconnecting);
        QCOMPARE(recording.status().streams.first().problem, QStringLiteral("Connection reset"));
        QCOMPARE(recordedTexts(path), QStringList{QStringLiteral("Before the drop")});
        m_codex->audioChunks.clear();
        const QByteArray spoken = microphoneChunk(1234);
        microphone->pushAudio(spoken);

        QTRY_COMPARE_WITH_TIMEOUT(recording.status().streams.first().state, RecordingStreamStatus::State::Recording,
                                  10000);
        QCOMPARE(connects, 2);
        QVERIFY(recording.status().streams.first().problem.isEmpty());
        QTRY_VERIFY_WITH_TIMEOUT(m_codex->audioChunks.contains(spoken), 2000);
    }

#ifdef Q_OS_UNIX
    // Lines the file does not take are counted, with why the first was not,
    // and nothing the stream does afterwards clears them: the stopped
    // recording still says so. What part of a line went in is taken back, so
    // the next line starts on its own.
    void aRecordingRemembersTheLinesItCouldNotWrite()
    {
        registerStreamingCodex();
        SettingsStore settings;
        settings.edit([](AppSettings &draft) { draft.recording.first = ServiceChoice{QStringLiteral("codex")}; return true; });
        RecordingSession recording(&settings, m_registry.get(), [](QObject *parent) {
            return new FakeAudioInput(parent);
        });
        QSignalSpy stopped(&recording, &RecordingSession::stopped);
        QSignalSpy problems(&recording, &RecordingSession::problemChanged);
        QString error;
        const QString path = startRecording(recording, QString(), &error);
        QVERIFY2(!path.isEmpty(), qPrintable(error));
        m_codex->emitFinalText(QStringLiteral("Written."));
        {
            // The file can grow by a few bytes more: a line's start is
            // written, then its rest fails with EFBIG.
            rlimit savedLimit{};
            QVERIFY(getrlimit(RLIMIT_FSIZE, &savedLimit) == 0);
            rlimit limit = savedLimit;
            limit.rlim_cur = rlim_t(QFileInfo(path).size() + 5);
            QVERIFY(setrlimit(RLIMIT_FSIZE, &limit) == 0);
            const auto savedXfsz = std::signal(SIGXFSZ, SIG_IGN);
            const auto restore = qScopeGuard([&] {
                std::signal(SIGXFSZ, savedXfsz);
                setrlimit(RLIMIT_FSIZE, &savedLimit);
            });
            m_codex->emitFinalText(QStringLiteral("Lost."));
            m_codex->emitFinalText(QStringLiteral("Lost too."));
        }
        // Once, for the first line the file did not take.
        QCOMPARE(problems.count(), 1);
        m_codex->emitFailure(QStringLiteral("Connection reset"), true, SpeechPhase::Streaming,
                             ProviderFailureKind::Network);
        QTRY_COMPARE_WITH_TIMEOUT(m_codex->startCalls, 2, 5000);
        m_codex->emitFinalText(QStringLiteral("Written again."));
        recording.stop();
        QTRY_COMPARE_WITH_TIMEOUT(stopped.count(), 1, 5000);

        const RecordingStatus last = stopped.first().first().value<RecordingStatus>();
        QCOMPARE(last.unwrittenLines, 2);
        QVERIFY2(last.writeError.startsWith(recordingFileError(path, QString())), qPrintable(last.writeError));
        QVERIFY(last.streams.first().problem.isEmpty());
        QCOMPARE(recordedTexts(path), QStringList({QStringLiteral("Written."), QStringLiteral("Written again.")}));
    }
#endif

    // A start whose caller stopped waiting is discarded: the recording ends at
    // once, with both its inputs and streams, and leaves no file.
    void aDiscardedRecordingLeavesNoFile()
    {
        registerStreamingCodex();
        SettingsStore settings;
        settings.edit([](AppSettings &draft) { draft.recording.first = ServiceChoice{QStringLiteral("codex")}; return true; });
        QPointer<FakeAudioInput> microphone;
        QPointer<FakeAudioInput> systemAudio;
        RecordingSession recording(
            &settings, m_registry.get(),
            [&microphone](QObject *parent) {
                microphone = new FakeAudioInput(parent);
                return microphone.data();
            },
            [&systemAudio](QObject *parent) {
                systemAudio = new FakeAudioInput(parent);
                return systemAudio.data();
            });
        QSignalSpy changed(&recording, &RecordingSession::recordingChanged);
        QString error;
        const QString path = startRecording(recording, QString(), &error);
        QVERIFY2(!path.isEmpty(), qPrintable(error));
        FakeSpeechTranscriber *me = streamingCodexes().at(0);
        FakeSpeechTranscriber *them = streamingCodexes().at(1);
        me->emitFinalText(QStringLiteral("Hello?"));
        them->emitFinalText(QStringLiteral("Hi."));
        int meCancels = 0;
        int themCancels = 0;
        me->onCancelAttempt = [&meCancels](quint64) { ++meCancels; };
        them->onCancelAttempt = [&themCancels](quint64) { ++themCancels; };

        recording.discard();
        QVERIFY(!recording.isRecording());
        // Stopped at once, with no post-roll.
        QVERIFY(!microphone || !microphone->active);
        QVERIFY(!systemAudio || !systemAudio->active);
        QCOMPARE(meCancels, 1);
        QCOMPARE(themCancels, 1);
        QVERIFY(!QFileInfo::exists(path));
        QCOMPARE(changed.count(), 2);
        QCOMPARE(changed.last().first().toBool(), false);
    }

    // A recording outlasts its sign-in. The next stream, after a rollover or a
    // drop, renews it first when the provider says it is due; one the service
    // turns down unforeseen renews once before the stream counts as stopped.
    void aRecordingRenewsItsSignInBeforeTheNextStream()
    {
        SpeechAttemptPolicy::setStableAttemptMs(0);
        const auto restore = qScopeGuard([] { SpeechAttemptPolicy::setStableAttemptMs(10000); });
        registerStreamingCodex();
        SettingsStore settings;
        settings.edit([](AppSettings &draft) { draft.recording.first = ServiceChoice{QStringLiteral("codex")}; return true; });
        RecordingSession recording(&settings, m_registry.get(), [](QObject *parent) {
            return new FakeAudioInput(parent);
        });
        QString error;
        QVERIFY2(!startRecording(recording, QString(), &error).isEmpty(), qPrintable(error));
        QCOMPARE(m_codex->prepareCalls, 1);
        // The token the provider holds works once prepare has run more than
        // this many times. Each stream after the first notes how many it had.
        int expiredUpTo = 1;
        QList<int> preparedAtStarts;
        m_codex->onStartAttempt = [this, &expiredUpTo, &preparedAtStarts] {
            preparedAtStarts << m_codex->prepareCalls;
            if (m_codex->prepareCalls > expiredUpTo) {
                m_codex->emitConnected();
                return;
            }
            m_codex->emitFailure(QStringLiteral("Unauthorized"), false, SpeechPhase::Connect,
                                 ProviderFailureKind::Authentication);
        };
        const auto streamState = [&recording] { return recording.status().streams.first().state; };

        m_codex->refreshRequired = true;
        m_codex->emitCompletion();
        QTRY_COMPARE_WITH_TIMEOUT(preparedAtStarts, QList<int>{2}, 5000);
        QCOMPARE(streamState(), RecordingStreamStatus::State::Recording);

        m_codex->refreshRequired = false;
        expiredUpTo = 2;
        m_codex->emitFailure(QStringLiteral("Unauthorized"), false, SpeechPhase::Streaming,
                             ProviderFailureKind::Authentication);
        QCOMPARE(streamState(), RecordingStreamStatus::State::Reconnecting);
        QTRY_COMPARE_WITH_TIMEOUT(preparedAtStarts, QList<int>({2, 3}), 5000);
        QCOMPARE(streamState(), RecordingStreamStatus::State::Recording);

        // Signed out for good.
        expiredUpTo = 100;
        m_codex->emitFailure(QStringLiteral("Unauthorized"), false, SpeechPhase::Streaming,
                             ProviderFailureKind::Authentication);
        QTRY_COMPARE_WITH_TIMEOUT(streamState(), RecordingStreamStatus::State::Stopped, 5000);
        QCOMPARE(preparedAtStarts, QList<int>({2, 3, 4}));
        QCOMPARE(recording.status().streams.first().problem, QStringLiteral("Unauthorized"));
    }

    // A stop while the stream is down tries once more at once for the audio
    // that waits; when that fails, the stopped recording says why.
    void aRecordingStoppedWhileDownSaysWhatItMissed()
    {
        registerStreamingCodex();
        SettingsStore settings;
        settings.edit([](AppSettings &draft) { draft.recording.first = ServiceChoice{QStringLiteral("codex")}; return true; });
        QPointer<FakeAudioInput> microphone;
        RecordingSession recording(&settings, m_registry.get(), [&](QObject *parent) {
            microphone = new FakeAudioInput(parent);
            return microphone.data();
        });
        QSignalSpy stopped(&recording, &RecordingSession::stopped);
        QString error;
        QVERIFY2(!startRecording(recording, QString(), &error).isEmpty(), qPrintable(error));
        int retries = 0;
        m_codex->onStartAttempt = [this, &retries] {
            ++retries;
            m_codex->emitFailure(QStringLiteral("Host unreachable"), true, SpeechPhase::Connect,
                                 ProviderFailureKind::Network);
        };
        m_codex->emitFailure(QStringLiteral("Connection reset"), true, SpeechPhase::Streaming,
                             ProviderFailureKind::Network);
        microphone->pushAudio(microphoneChunk(8000));

        recording.stop();
        // Counted as it happens: the stream's provider may be gone once the
        // recording has stopped.
        QTRY_COMPARE_WITH_TIMEOUT(stopped.count(), 1, 2000);
        QCOMPARE(retries, 1);
        const RecordingStreamStatus stream = stopped.first().first().value<RecordingStatus>().streams.first();
        QCOMPARE(stream.state, RecordingStreamStatus::State::Stopped);
        QCOMPARE(stream.problem, QStringLiteral("Host unreachable"));
    }

    // The microphone is "me" and system audio "them", each with its own
    // provider session, their lines in the one file in the order their texts
    // were finalised: a reply that comes first is written first, even when
    // the question was asked earlier.
    void aRecordingWritesBothStreamsIntoOneFile()
    {
        registerStreamingCodex();
        SettingsStore settings;
        settings.edit([](AppSettings &draft) { draft.recording.first = ServiceChoice{QStringLiteral("codex")}; return true; });
        QPointer<FakeAudioInput> microphone;
        QPointer<FakeAudioInput> systemAudio;
        RecordingSession recording(
            &settings, m_registry.get(),
            [&](QObject *parent) { return microphone = new FakeAudioInput(parent); },
            [&](QObject *parent) { return systemAudio = new FakeAudioInput(parent); });
        QSignalSpy stopped(&recording, &RecordingSession::stopped);
        QString error;
        const QString path = startRecording(recording, QString(), &error);
        QVERIFY2(!path.isEmpty(), qPrintable(error));
        QCOMPARE(streamingCodexes().size(), 2);
        FakeSpeechTranscriber *me = streamingCodexes().at(0);
        FakeSpeechTranscriber *them = streamingCodexes().at(1);
        QCOMPARE(recording.status().streams.size(), 2);
        QCOMPARE(recording.status().streams.at(1).speaker, QStringLiteral("them"));

        microphone->pushAudio(microphoneChunk(8000));
        systemAudio->pushAudio(microphoneChunk(4000));
        QTRY_VERIFY_WITH_TIMEOUT(!me->audioChunks.isEmpty() && !them->audioChunks.isEmpty(), 5000);
        QCOMPARE(me->audioChunks.first(), microphoneChunk(8000));
        QCOMPARE(them->audioChunks.first(), microphoneChunk(4000));
        them->emitPartialText(QStringLiteral("Can you look"));
        me->emitFinalText(QStringLiteral("Sorry, go on."));
        them->emitFinalText(QStringLiteral("Can you look at the retry logic?"));
        me->emitFinalText(QStringLiteral("Yes, today."));
        recording.stop();
        QTRY_COMPARE_WITH_TIMEOUT(stopped.count(), 1, 5000);
        QCOMPARE(recordedLines(path), QStringList({QStringLiteral("me: Sorry, go on."),
                                                   QStringLiteral("them: Can you look at the retry logic?"),
                                                   QStringLiteral("me: Yes, today.")}));
    }

    // Two people on the call who leave no pause between them get a line each,
    // named apart, as the service is asked for each one's words on their own.
    // The microphone stays "me" and waits for nobody.
    void aRecordingCutsTheCallWhereTheSpeakerChanges()
    {
        registerStreamingCodex();
        QPointer<FakeSpeakerTracker> tracker;
        m_registry->registerSpeakerTracker([&](const LocalRunsOn &, SpeakerTracker::Mode, QObject *parent) {
            return tracker = new FakeSpeakerTracker(parent);
        });
        SettingsStore settings;
        settings.edit([](AppSettings &draft) { draft.recording.first = ServiceChoice{QStringLiteral("codex")}; return true; });
        QPointer<FakeAudioInput> microphone;
        QPointer<FakeAudioInput> systemAudio;
        RecordingSession recording(
            &settings, m_registry.get(),
            [&](QObject *parent) { return microphone = new FakeAudioInput(parent); },
            [&](QObject *parent) { return systemAudio = new FakeAudioInput(parent); });
        QSignalSpy stopped(&recording, &RecordingSession::stopped);
        QSignalSpy lines(&recording, &RecordingSession::lineWritten);
        QString error;
        const QString path = startRecording(recording, QString(), &error);
        QVERIFY2(!path.isEmpty(), qPrintable(error));
        FakeSpeechTranscriber *me = streamingCodexes().at(0);
        FakeSpeechTranscriber *them = streamingCodexes().at(1);
        QList<qsizetype> msAtEnds;
        const QStringList said{QStringLiteral("Who has the release?"), QStringLiteral("I do.")};
        them->onEndUtterance = [&] {
            msAtEnds << byteCount(them->audioChunks) / 32;
            them->emitFinalText(said.value(msAtEnds.size() - 1));
        };

        microphone->pushAudio(microphoneChunk(8000));
        for (int i = 0; i < 40; ++i) {
            systemAudio->pushAudio(microphoneChunk(4000));
        }
        QTRY_VERIFY_WITH_TIMEOUT(!me->audioChunks.isEmpty(), 5000);
        QVERIFY(them->audioChunks.isEmpty());
        tracker->settle({{0, 2000, 1}, {2000, 4000, 2, true}});
        QTRY_COMPARE_WITH_TIMEOUT(recordedLines(path), QStringList{QStringLiteral("Speaker 1: Who has the release?")}, 5000);
        QCOMPARE(msAtEnds, QList<qsizetype>{2000});
        const QList<RecordingSpeaker> speakers = recording.speakers();
        QCOMPARE(speakers.size(), 3);
        QCOMPARE(speakers.at(0).speaker, QStringLiteral("me"));
        QCOMPARE(speakers.at(1).speaker, QStringLiteral("Speaker 1"));
        QVERIFY(!speakers.at(1).turns.last().open);
        QCOMPARE(speakers.at(2).turns.last().endMs - speakers.at(2).turns.last().startMs, 2000);
        QVERIFY(speakers.at(2).turns.last().open);
        // Named while it runs, both of them, one before saying a word.
        recording.renameSpeaker(QStringLiteral("Speaker 1"), QStringLiteral("Priya Raman"));
        recording.renameSpeaker(QStringLiteral("Speaker 2"), QStringLiteral("Tomas"));
        QCOMPARE(recordedLines(path), QStringList{QStringLiteral("Priya Raman: Who has the release?")});
        QCOMPARE(recording.speakers().at(1).speaker, QStringLiteral("Priya Raman"));
        recording.stop();
        QTRY_COMPARE_WITH_TIMEOUT(stopped.count(), 1, 5000);
        QCOMPARE(recordedLines(path), QStringList({QStringLiteral("Priya Raman: Who has the release?"),
                                                   QStringLiteral("Tomas: I do.")}));
        QCOMPARE(msAtEnds, (QList<qsizetype>{2000, 4000}));
        // Each line knows when it was spoken, however late its text came.
        const auto first = lines.at(0).first().value<HistoryLine>();
        const auto second = lines.at(1).first().value<HistoryLine>();
        QCOMPARE(first.startMs, speakers.at(1).turns.first().startMs);
        QCOMPARE(first.endMs - first.startMs, 2000);
        QCOMPARE(second.startMs - first.startMs, 2000);
        QCOMPARE(second.endMs - second.startMs, 2000);
    }

    // In a room one microphone hears everyone: they are told apart in it, nobody
    // is me, and the computer's own sound isn't recorded. Paused, nothing is
    // heard until it goes on.
    void aRoomIsHeardByOneMicrophoneAndPauses()
    {
        registerStreamingCodex();
        QPointer<FakeSpeakerTracker> tracker;
        m_registry->registerSpeakerTracker([&](const LocalRunsOn &, SpeakerTracker::Mode, QObject *parent) {
            return tracker = new FakeSpeakerTracker(parent);
        });
        SettingsStore settings;
        settings.edit([](AppSettings &draft) { draft.recording.first = ServiceChoice{QStringLiteral("codex")}; return true; });
        QPointer<FakeAudioInput> microphone;
        bool heardComputer = false;
        RecordingSession recording(
            &settings, m_registry.get(), [&](QObject *parent) { return microphone = new FakeAudioInput(parent); },
            [&](QObject *parent) { heardComputer = true; return new FakeAudioInput(parent); });
        QSignalSpy stopped(&recording, &RecordingSession::stopped);
        std::optional<QString> outcome;
        const QTemporaryDir folder;
        const QString path = folder.filePath(QStringLiteral("room.md"));
        recording.start({.path = path, .room = true}, [&](const QString &error) { outcome = error; });
        QTRY_VERIFY_WITH_TIMEOUT(outcome.has_value(), 5000);
        QCOMPARE(*outcome, QString());
        QVERIFY(!heardComputer);
        QVERIFY(recording.speakers().isEmpty());
        FakeSpeechTranscriber *room = streamingCodexes().first();
        QList<int> loudest;
        room->onEndUtterance = [&] {
            const QByteArray heard = std::exchange(room->audioChunks, {}).join();
            const auto *samples = reinterpret_cast<const qint16 *>(heard.constData());
            loudest << *std::max_element(samples, samples + heard.size() / 2);
            room->emitFinalText(QStringLiteral("Words %1.").arg(loudest.size()));
        };
        const auto hear = [&](int chunks, qint16 level) {
            for (int i = 0; i < chunks; ++i) {
                microphone->pushAudio(microphoneChunk(level));
            }
        };
        hear(10, 4000);
        hear(10, 0);
        recording.setPaused(true);
        QVERIFY(recording.isPaused());
        hear(20, 9000);
        recording.setPaused(false);
        hear(10, 5000);
        hear(20, 0);
        tracker->settle({{0, 1000, 1}, {4000, 5000, 2}});
        QTRY_COMPARE_WITH_TIMEOUT(loudest, (QList<int>{4000, 5000}), 5000);
        QCOMPARE(recordedLines(path), QStringList({QStringLiteral("Speaker 1: Words 1."), QStringLiteral("Speaker 2: Words 2.")}));
        QCOMPARE(recording.speakers().size(), 2);
        recording.stop();
        QTRY_COMPARE_WITH_TIMEOUT(stopped.count(), 1, 5000);
        QVERIFY(stopped.first().first().value<RecordingStatus>().room);
    }

    // The call comes in bursts, as its speakers are settled, and a wait for the
    // next one is no pause in the speech.
    void aWaitForTheSpeakersDoesNotEndAnUtterance()
    {
        registerStreamingCodex();
        QPointer<FakeSpeakerTracker> tracker;
        m_registry->registerSpeakerTracker([&](const LocalRunsOn &, SpeakerTracker::Mode, QObject *parent) {
            return tracker = new FakeSpeakerTracker(parent);
        });
        SettingsStore settings;
        settings.edit([](AppSettings &draft) { draft.recording.first = ServiceChoice{QStringLiteral("codex")}; return true; });
        QPointer<FakeAudioInput> systemAudio;
        RecordingSession recording(
            &settings, m_registry.get(), [](QObject *parent) { return new FakeAudioInput(parent); },
            [&](QObject *parent) { return systemAudio = new FakeAudioInput(parent); });
        QString error;
        QVERIFY2(!startRecording(recording, QString(), &error).isEmpty(), qPrintable(error));
        FakeSpeechTranscriber *them = streamingCodexes().at(1);
        QList<qsizetype> msAtEnds;
        them->onEndUtterance = [&] { msAtEnds << byteCount(them->audioChunks) / 32; };
        const auto hear = [&](int chunks, qint16 level) {
            for (int i = 0; i < chunks; ++i) {
                systemAudio->pushAudio(microphoneChunk(level));
            }
        };
        hear(20, 4000);
        tracker->settle({{0, 2000, 1, true}});
        QTest::qWait(1200);
        QCOMPARE(msAtEnds, QList<qsizetype>());
        // A pause in the audio ends it, however fast the audio comes.
        hear(10, 4000);
        hear(20, 0);
        tracker->settle({{0, 3000, 1}});
        QTRY_COMPARE_WITH_TIMEOUT(msAtEnds, QList<qsizetype>{3800}, 5000);
        // Someone too quiet to count as voice is heard, as the tracker is sure
        // of them.
        hear(10, 100);
        hear(20, 0);
        tracker->settle({{0, 3000, 1}, {5000, 6000, 2}});
        QTRY_COMPARE_WITH_TIMEOUT(msAtEnds, (QList<qsizetype>{3800, 6800}), 5000);
    }

    // A word too short to tell whose it is belongs to the only other person on
    // the call.
    void aShortWordIsTheOnlyOtherPersons()
    {
        registerStreamingCodex();
        QPointer<FakeSpeakerTracker> tracker;
        m_registry->registerSpeakerTracker([&](const LocalRunsOn &, SpeakerTracker::Mode, QObject *parent) {
            return tracker = new FakeSpeakerTracker(parent);
        });
        SettingsStore settings;
        settings.edit([](AppSettings &draft) { draft.recording.first = ServiceChoice{QStringLiteral("codex")}; return true; });
        QPointer<FakeAudioInput> systemAudio;
        RecordingSession recording(
            &settings, m_registry.get(), [](QObject *parent) { return new FakeAudioInput(parent); },
            [&](QObject *parent) { return systemAudio = new FakeAudioInput(parent); });
        QString error;
        const QString path = startRecording(recording, QString(), &error);
        QVERIFY2(!path.isEmpty(), qPrintable(error));
        FakeSpeechTranscriber *them = streamingCodexes().at(1);
        them->onEndUtterance = [&] { them->emitFinalText(QStringLiteral("Words.")); };
        for (const auto &[chunks, level] : {std::pair(20, 4000), {20, 0}, {1, 4000}, {20, 0}}) {
            for (int i = 0; i < chunks; ++i) {
                systemAudio->pushAudio(microphoneChunk(qint16(level)));
            }
        }
        tracker->settle({{0, 2000, 1}});
        tracker->settle({{0, 2000, 1}, {20000, 20000, 1}});
        QTRY_COMPARE_WITH_TIMEOUT(recordedLines(path),
                                  QStringList({QStringLiteral("Speaker 1: Words."), QStringLiteral("Speaker 1: Words.")}), 5000);
    }

    // A computer too slow to tell speakers apart as they talk stops trying, so
    // the call's words no longer wait for it.
    void aTrackerThatCannotKeepUpIsLetGo()
    {
        registerStreamingCodex();
        QPointer<FakeSpeakerTracker> tracker;
        m_registry->registerSpeakerTracker([&](const LocalRunsOn &, SpeakerTracker::Mode, QObject *parent) {
            return tracker = new FakeSpeakerTracker(parent);
        });
        SettingsStore settings;
        settings.edit([](AppSettings &draft) { draft.recording.first = ServiceChoice{QStringLiteral("codex")}; return true; });
        QPointer<FakeAudioInput> systemAudio;
        RecordingSession recording(
            &settings, m_registry.get(), [](QObject *parent) { return new FakeAudioInput(parent); },
            [&](QObject *parent) { return systemAudio = new FakeAudioInput(parent); });
        QString error;
        QVERIFY2(!startRecording(recording, QString(), &error).isEmpty(), qPrintable(error));
        FakeSpeechTranscriber *them = streamingCodexes().at(1);
        const auto hearSeconds = [&](int seconds) {
            for (int i = 0; i < seconds * 10; ++i) {
                systemAudio->pushAudio(microphoneChunk(4000));
            }
        };
        hearSeconds(2);
        tracker->settle({{0, 1000, 1, true}});
        hearSeconds(29);
        QVERIFY(tracker);
        QCOMPARE(recording.speakers().last().speaker, QStringLiteral("Speaker 1"));
        hearSeconds(3);
        QVERIFY(!tracker);
        QTRY_COMPARE_WITH_TIMEOUT(byteCount(them->audioChunks) / 32, 34000, 5000);
        QCOMPARE(recording.speakers().last().speaker, QStringLiteral("them"));
    }

    // Without what tells speakers apart, the call is written as "them" and all
    // of it still reaches the service.
    void aRecordingGoesOnWhenItsSpeakersCannotBeToldApart()
    {
        registerStreamingCodex();
        QPointer<FakeSpeakerTracker> tracker;
        m_registry->registerSpeakerTracker([&](const LocalRunsOn &, SpeakerTracker::Mode, QObject *parent) {
            return tracker = new FakeSpeakerTracker(parent);
        });
        SettingsStore settings;
        settings.edit([](AppSettings &draft) { draft.recording.first = ServiceChoice{QStringLiteral("codex")}; return true; });
        QPointer<FakeAudioInput> systemAudio;
        RecordingSession recording(
            &settings, m_registry.get(), [](QObject *parent) { return new FakeAudioInput(parent); },
            [&](QObject *parent) { return systemAudio = new FakeAudioInput(parent); });
        QString error;
        const QString path = startRecording(recording, QString(), &error);
        QVERIFY2(!path.isEmpty(), qPrintable(error));
        FakeSpeechTranscriber *them = streamingCodexes().at(1);
        them->onEndUtterance = [&] { them->emitFinalText(QStringLiteral("Hello.")); };
        systemAudio->pushAudio(microphoneChunk(4000));
        emit tracker->failed(QStringLiteral("Out of memory."));
        systemAudio->pushAudio(microphoneChunk(4000));
        for (int i = 0; i < 8; ++i) {
            systemAudio->pushAudio(microphoneChunk(0));
        }
        QTRY_COMPARE_WITH_TIMEOUT(recordedLines(path), QStringList{QStringLiteral("them: Hello.")}, 5000);
        QCOMPARE(byteCount(them->audioChunks) / 32, 1000);
    }

    // --mic-only takes the microphone alone: no system audio, no second
    // provider session, one stream. A microphone the system cancels echo in
    // still says when it does not.
    void aMicrophoneOnlyRecordingTakesNoSystemAudio()
    {
        registerStreamingCodex();
        SettingsStore settings;
        settings.edit([](AppSettings &draft) { draft.recording.first = ServiceChoice{QStringLiteral("codex")}; return true; });
        int systemAudioInputs = 0;
        QPointer<FakeAudioInput> microphone;
        EchoCancellerLog log;
        RecordingSession recording(
            &settings, m_registry.get(),
            [&](QObject *parent) {
                microphone = new FakeAudioInput(parent);
                microphone->echoWarning = QStringLiteral("Echo cancellation is off: the driver has none.");
                return microphone.data();
            },
            [&](QObject *parent) {
                ++systemAudioInputs;
                return new FakeAudioInput(parent);
            },
            [&](QString *) { return std::make_unique<FakeEchoCanceller>(&log); });
        QString error;
        QVERIFY2(!startRecording(recording, QString(), &error, {}, true).isEmpty(), qPrintable(error));
        QCOMPARE(systemAudioInputs, 0);
        QVERIFY(!microphone->keepsSilence);
        QCOMPARE(streamingCodexes().size(), 1);
        QCOMPARE(recording.status().streams.size(), 1);
        QCOMPARE(recording.status().streams.first().speaker, QStringLiteral("me"));
        QCOMPARE(recording.status().echoCancellationWarning,
                 QStringLiteral("Echo cancellation is off: the driver has none."));
    }

    // A meeting is named while it runs, and its file stays where whoever is
    // reading it expects it.
    void aRunningRecordingIsRenamedAndKeepsItsFile()
    {
        registerStreamingCodex();
        SettingsStore settings;
        settings.edit([](AppSettings &draft) { draft.recording.first = ServiceChoice{QStringLiteral("codex")}; return true; });
        RecordingSession recording(&settings, m_registry.get(), [](QObject *parent) { return new FakeAudioInput(parent); });
        QString error;
        const QString path = startRecording(recording, QString(), &error);
        QVERIFY2(!path.isEmpty(), qPrintable(error));
        QSignalSpy renamed(&recording, &RecordingSession::titleChanged);
        recording.setTitle(QStringLiteral("Checkout redesign"));
        recording.setTitle(QStringLiteral("Checkout redesign"));
        QCOMPARE(renamed.count(), 1);
        QCOMPARE(recording.status().title, QStringLiteral("Checkout redesign"));
        QCOMPARE(recording.status().path, path);
        QVERIFY(QFile::exists(path));
    }

    // While a dictation has the microphone, its stream sends silence and
    // shows paused, and system audio records on; each dictation that listens
    // writes one line saying so. As on Windows, where the system cancels the
    // echo and Speecher has no canceller, the microphone's own warning shows
    // and the microphone skips silence as its settings say.
    void aDictationSilencesTheRecordingsMicrophone()
    {
        registerStreamingCodex();
        SettingsStore settings;
        settings.edit([](AppSettings &draft) { draft.recording.first = ServiceChoice{QStringLiteral("codex")}; return true; });
        QPointer<FakeAudioInput> microphone;
        QPointer<FakeAudioInput> systemAudio;
        RecordingSession recording(
            &settings, m_registry.get(),
            [&](QObject *parent) {
                microphone = new FakeAudioInput(parent);
                microphone->echoWarning = echoCancellationNotOfferedText();
                return microphone.data();
            },
            [&](QObject *parent) { return systemAudio = new FakeAudioInput(parent); },
            [](QString *) { return std::unique_ptr<EchoCanceller>(); });
        QSignalSpy problems(&recording, &RecordingSession::problemChanged);
        QString error;
        const QString path = startRecording(recording, QString(), &error);
        QVERIFY2(!path.isEmpty(), qPrintable(error));
        QCOMPARE(recording.status().streams.size(), 2);
        QCOMPARE(recording.status().echoCancellationWarning, echoCancellationNotOfferedText());
        QVERIFY(!microphone->keepsSilence);
        FakeSpeechTranscriber *me = streamingCodexes().at(0);
        FakeSpeechTranscriber *them = streamingCodexes().at(1);

        recording.setDictating(true);
        recording.setDictating(true);
        recording.setDictationListening(true);
        QCOMPARE(recording.status().streams.first().state, RecordingStreamStatus::State::Paused);
        QCOMPARE(problems.count(), 1);
        microphone->pushAudio(microphoneChunk(8000));
        systemAudio->pushAudio(microphoneChunk(4000));
        QTRY_VERIFY_WITH_TIMEOUT(!me->audioChunks.isEmpty() && !them->audioChunks.isEmpty(), 5000);
        QCOMPARE(me->audioChunks.first(), QByteArray(3200, '\0'));
        QCOMPARE(them->audioChunks.first(), microphoneChunk(4000));
        them->emitFinalText(QStringLiteral("Take your time."));

        recording.setDictating(false);
        recording.setDictationListening(false);
        QCOMPARE(recording.status().streams.first().state, RecordingStreamStatus::State::Recording);
        me->audioChunks.clear();
        microphone->pushAudio(microphoneChunk(8000));
        QTRY_VERIFY_WITH_TIMEOUT(!me->audioChunks.isEmpty(), 5000);
        QCOMPARE(me->audioChunks.first(), microphoneChunk(8000));
        recording.setDictating(true);
        recording.setDictationListening(true);
        QCOMPARE(recordedLines(path), QStringList({QStringLiteral("me: (dictating, not on the call)"),
                                                   QStringLiteral("them: Take your time."),
                                                   QStringLiteral("me: (dictating, not on the call)")}));
    }

    // Beside system audio, the microphone goes whole through the echo
    // canceller, which takes system audio as its reference and gives back
    // what it held at the stop; one that cannot start leaves the recording
    // running, the microphone skipping silence as its settings say, and
    // status saying why.
    void aRecordingCancelsTheEchoOfSystemAudio()
    {
        registerStreamingCodex();
        SettingsStore settings;
        settings.edit([](AppSettings &draft) { draft.recording.first = ServiceChoice{QStringLiteral("codex")}; return true; });
        QPointer<FakeAudioInput> microphone;
        QPointer<FakeAudioInput> systemAudio;
        EchoCancellerLog log;
        int cancellers = 0;
        const QString warning = echoCancellationFailedText(-1);
        RecordingSession recording(
            &settings, m_registry.get(),
            [&](QObject *parent) { return microphone = new FakeAudioInput(parent); },
            [&](QObject *parent) { return systemAudio = new FakeAudioInput(parent); },
            [&](QString *why) -> std::unique_ptr<EchoCanceller> {
                if (cancellers++ > 0) {
                    *why = warning;
                    return nullptr;
                }
                return std::make_unique<FakeEchoCanceller>(&log, microphoneChunk(0).size());
            });
        QSignalSpy stopped(&recording, &RecordingSession::stopped);
        QString error;
        QVERIFY2(!startRecording(recording, QString(), &error).isEmpty(), qPrintable(error));
        QVERIFY(recording.status().echoCancellationWarning.isEmpty());
        QVERIFY(microphone->keepsSilence);
        systemAudio->pushAudio(microphoneChunk(4000));
        QCOMPARE(log.references, QList<QByteArray>{microphoneChunk(4000)});
        FakeSpeechTranscriber *me = streamingCodexes().at(0);
        me->autoCompleteOnFinish = false;
        microphone->pushAudio(microphoneChunk(8000));
        recording.stop();
        QTRY_COMPARE(log.flushes, 1);
        // The input ends once all its audio has gone, the canceller's last
        // with it.
        QTRY_COMPARE_WITH_TIMEOUT(me->stopCalls, 1, 5000);
        QCOMPARE(me->audioChunks.join(), microphoneChunk(8000));
        me->emitCompletion();
        QTRY_COMPARE_WITH_TIMEOUT(stopped.count(), 1, 5000);

        QVERIFY2(!startRecording(recording, QString(), &error).isEmpty(), qPrintable(error));
        QCOMPARE(recording.status().echoCancellationWarning, warning);
        QCOMPARE(recording.status().streams.size(), 2);
        QVERIFY(!microphone->keepsSilence);
    }

    // System audio that cannot start, or whose stream stops, leaves the
    // microphone recording; status says why.
    void aFailedSystemAudioStreamLeavesTheMicrophoneRecording()
    {
        registerStreamingCodex();
        SettingsStore settings;
        settings.edit([](AppSettings &draft) { draft.recording.first = ServiceChoice{QStringLiteral("codex")}; return true; });
        bool systemAudioStarts = false;
        RecordingSession recording(
            &settings, m_registry.get(), [](QObject *parent) { return new FakeAudioInput(parent); },
            [&](QObject *parent) {
                auto *systemAudio = new FakeAudioInput(parent);
                systemAudio->startResult = systemAudioStarts;
                systemAudio->startError = QStringLiteral("No default output.");
                return systemAudio;
            });
        QSignalSpy stopped(&recording, &RecordingSession::stopped);
        QSignalSpy problems(&recording, &RecordingSession::problemChanged);
        QString error;
        const QString path = startRecording(recording, QString(), &error);
        QVERIFY2(!path.isEmpty(), qPrintable(error));
        const RecordingStreamStatus them = recording.status().streams.at(1);
        QCOMPARE(them.state, RecordingStreamStatus::State::Stopped);
        QCOMPARE(them.problem, QStringLiteral("No default output."));
        streamingCodexes().first()->emitFinalText(QStringLiteral("Still here."));
        recording.stop();
        QTRY_COMPARE_WITH_TIMEOUT(stopped.count(), 1, 5000);
        QCOMPARE(recordedLines(path), QStringList{QStringLiteral("me: Still here.")});

        systemAudioStarts = true;
        QVERIFY2(!startRecording(recording, QString(), &error).isEmpty(), qPrintable(error));
        problems.clear();
        streamingCodexes().last()->emitFailure(QStringLiteral("Unsupported audio"), false, SpeechPhase::Streaming,
                                      ProviderFailureKind::Other);
        QVERIFY(recording.isRecording());
        QCOMPARE(recording.status().streams.at(1).state, RecordingStreamStatus::State::Stopped);
        QCOMPARE(recording.status().streams.at(1).problem, QStringLiteral("Unsupported audio"));
        QCOMPARE(recording.status().streams.first().state, RecordingStreamStatus::State::Recording);
        QCOMPARE(problems.count(), 1);
    }

    // System audio that stops, or never starts, leaves the echo canceller
    // nothing to cancel: what it held comes out once, the microphone's audio
    // then passes as it comes, and status says echo cancellation is off.
    void aStoppedSystemAudioTurnsEchoCancellationOff()
    {
        registerStreamingCodex();
        SettingsStore settings;
        settings.edit([](AppSettings &draft) { draft.recording.first = ServiceChoice{QStringLiteral("codex")}; return true; });
        QPointer<FakeAudioInput> microphone;
        QPointer<FakeAudioInput> systemAudio;
        EchoCancellerLog log;
        bool systemAudioStarts = true;
        RecordingSession recording(
            &settings, m_registry.get(),
            [&](QObject *parent) { return microphone = new FakeAudioInput(parent); },
            [&](QObject *parent) {
                systemAudio = new FakeAudioInput(parent);
                systemAudio->startResult = systemAudioStarts;
                return systemAudio.data();
            },
            [&](QString *) { return std::make_unique<FakeEchoCanceller>(&log, microphoneChunk(0).size()); });
        QSignalSpy stopped(&recording, &RecordingSession::stopped);
        QString error;
        QVERIFY2(!startRecording(recording, QString(), &error).isEmpty(), qPrintable(error));
        FakeSpeechTranscriber *me = streamingCodexes().at(0);
        microphone->pushAudio(microphoneChunk(1000));
        QSignalSpy problems(&recording, &RecordingSession::problemChanged);

        systemAudio->emitFailure(QStringLiteral("The sound server went away."));
        QCOMPARE(log.flushes, 1);
        QCOMPARE(recording.status().echoCancellationWarning, echoCancellationWithoutSystemAudioText());
        QCOMPARE(recording.status().streams.at(1).state, RecordingStreamStatus::State::Stopped);
        QCOMPARE(recording.status().streams.at(1).problem, QStringLiteral("The sound server went away."));
        QCOMPARE(problems.count(), 1);
        microphone->pushAudio(microphoneChunk(2000));
        QTRY_COMPARE_WITH_TIMEOUT(me->audioChunks.join(), microphoneChunk(1000) + microphoneChunk(2000), 5000);
        recording.stop();
        QTRY_COMPARE_WITH_TIMEOUT(stopped.count(), 1, 5000);
        QCOMPARE(log.flushes, 1);

        systemAudioStarts = false;
        QVERIFY2(!startRecording(recording, QString(), &error).isEmpty(), qPrintable(error));
        QCOMPARE(log.flushes, 2);
        QCOMPARE(recording.status().echoCancellationWarning, echoCancellationWithoutSystemAudioText());
    }

    // One line per dictation that listens while a recording runs: one that
    // already listened, and is paused, when the recording starts gets its
    // line then and none at its resume; a start whose microphone failed gets
    // none; one still starting when the recording does gets its line once it
    // listens, not also when the recording starts.
    void aRecordingWritesOneLinePerDictationThatListens()
    {
        registerStreamingCodex(false);
        SettingsStore settings;
        settings.edit([](AppSettings &draft) { draft.recording.first = ServiceChoice{QStringLiteral("codex")}; return true; });
        RecordingSession recording(
            &settings, m_registry.get(), [](QObject *parent) { return new FakeAudioInput(parent); },
            [](QObject *parent) { return new FakeAudioInput(parent); });
        QSignalSpy stopped(&recording, &RecordingSession::stopped);
        const QString marker = QStringLiteral("me: (dictating, not on the call)");
        const auto startAndConnect = [&](const QString &path) {
            const qsizetype streams = streamingCodexes().size();
            std::optional<QString> outcome;
            recording.start({path}, [&outcome](const QString &error) { outcome = error; });
            QTRY_COMPARE_WITH_TIMEOUT(streamingCodexes().size(), streams + 2, 10000);
            streamingCodexes().at(streams)->emitConnected();
            streamingCodexes().at(streams + 1)->emitConnected();
            QCOMPARE(outcome, std::optional<QString>(QString()));
        };

        recording.setDictating(true);
        recording.setDictationListening(true);
        recording.setDictating(false);
        const QString paused = m_dir.filePath(QStringLiteral("paused.md"));
        startAndConnect(paused);
        QCOMPARE(recordedLines(paused), QStringList{marker});
        recording.setDictating(true);
        recording.setDictating(false);
        recording.setDictationListening(false);
        recording.setDictating(true);
        recording.setDictating(false);
        QCOMPARE(recordedLines(paused), QStringList{marker});
        recording.stop();
        QTRY_COMPARE_WITH_TIMEOUT(stopped.count(), 1, 5000);

        recording.setDictating(true);
        const QString starting = m_dir.filePath(QStringLiteral("starting.md"));
        startAndConnect(starting);
        QCOMPARE(recordedLines(starting), QStringList());
        recording.setDictationListening(true);
        QCOMPARE(recordedLines(starting), QStringList{marker});
    }

    // A stop waits for both streams: the lines of one that answers after the
    // other finished are written before the recording ends.
    void aRecordingStopWritesBothStreamsLastLinesBeforeItEnds()
    {
        registerStreamingCodex();
        SettingsStore settings;
        settings.edit([](AppSettings &draft) { draft.recording.first = ServiceChoice{QStringLiteral("codex")}; return true; });
        RecordingSession recording(
            &settings, m_registry.get(), [](QObject *parent) { return new FakeAudioInput(parent); },
            [](QObject *parent) { return new FakeAudioInput(parent); });
        QString error;
        const QString path = startRecording(recording, QString(), &error);
        QVERIFY2(!path.isEmpty(), qPrintable(error));
        QStringList linesAtStop;
        QSignalSpy stopped(&recording, &RecordingSession::stopped);
        connect(&recording, &RecordingSession::stopped, this, [&] { linesAtStop = recordedLines(path); });
        FakeSpeechTranscriber *me = streamingCodexes().at(0);
        FakeSpeechTranscriber *them = streamingCodexes().at(1);
        me->autoCompleteOnFinish = false;
        them->autoCompleteOnFinish = false;

        recording.stop();
        QTRY_VERIFY_WITH_TIMEOUT(me->stopCalls == 1 && them->stopCalls == 1, 5000);
        me->emitFinalText(QStringLiteral("Talk soon."));
        me->emitCompletion();
        QCOMPARE(stopped.count(), 0);
        them->emitFinalText(QStringLiteral("Bye."));
        them->emitCompletion();
        QTRY_COMPARE_WITH_TIMEOUT(stopped.count(), 1, 5000);
        QCOMPARE(linesAtStop, QStringList({QStringLiteral("me: Talk soon."), QStringLiteral("them: Bye.")}));
    }

private:
    // A provider that streams finals as Codex does and, with connects,
    // connects each attempt at once; m_codex is the latest instance, the one
    // a session's attempts go to.
    void registerStreamingCodex(bool connects = true)
    {
        m_registry->registerSpeechProvider({QStringLiteral("codex"), QStringLiteral("ChatGPT Codex")},
                                           [this, connects](QObject *parent) {
                                               auto *codex = new FakeSpeechTranscriber(parent);
                                               codex->providerId = QStringLiteral("codex");
                                               codex->streamsFinals = true;
                                               if (connects) {
                                                   codex->onStartAttempt = [codex] { codex->emitConnected(); };
                                               }
                                               m_codex = codex;
                                               m_codexes << codex;
                                               return codex;
                                           });
    }

    // The providers that streamed, oldest first: a two-stream recording's
    // microphone, then its system audio.
    QList<FakeSpeechTranscriber *> streamingCodexes() const
    {
        QList<FakeSpeechTranscriber *> streaming;
        for (const QPointer<FakeSpeechTranscriber> &codex : m_codexes) {
            if (codex && codex->startCalls > 0) {
                streaming << codex;
            }
        }
        return streaming;
    }

    // The Custom Endpoint at server as settings' speech provider.
    void useEndpoint(SettingsStore &settings, const FakeServer &server)
    {
        m_registry->registerSpeechProvider({QStringLiteral("endpoint"), QStringLiteral("Custom Endpoint")},
                                           [](QObject *parent) { return new EndpointSpeechTranscriber(parent); });
        settings.edit([](AppSettings &draft) { draft.recording.first = ServiceChoice{QStringLiteral("endpoint")}; return true; });
        settings.raw().setValue(SettingsKeys::SpeechEndpointBaseUrl, server.origin());
    }

    // Starts recording into path, or the default file in m_dir, and waits for
    // the start's outcome. Returns the file, or empty with error set.
    QString startRecording(RecordingSession &recording,
                           const QString &path,
                           QString *error,
                           const QStringList &vocabulary = {},
                           bool microphoneOnly = false)
    {
        std::optional<QString> outcome;
        const QString file = path.isEmpty() ? recordingPath(m_dir.filePath(QStringLiteral("recordings")), {},
                                                            RecordingFormat::Markdown, QDateTime::currentDateTime())
                                            : path;
        recording.start({file, {}, vocabulary, microphoneOnly}, [&outcome](const QString &failure) { outcome = failure; });
        if (!QTest::qWaitFor([&outcome] { return outcome.has_value(); }, 10000)) {
            *error = QStringLiteral("the start never finished");
            return {};
        }
        *error = *outcome;
        return error->isEmpty() ? recording.status().path : QString();
    }

    QPointer<FakeSpeechTranscriber> m_codex;
    // Every provider registerStreamingCodex made, oldest first.
    QList<QPointer<FakeSpeechTranscriber>> m_codexes;
};

SPEECHER_TEST_SUITE(recording_session, RecordingSessionTests)

#include "test_recording_session.moc"
