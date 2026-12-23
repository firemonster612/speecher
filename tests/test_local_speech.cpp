#include "common/test_suites.h"
#include "core/LocalModelCatalog.h"
#include "core/TranscriptState.h"
#include "providers/LocalModelStore.h"
#include "providers/LocalSpeakerTracker.h"
#include "providers/AudioPieces.h"
#include "providers/LocalSpeechTranscriber.h"
#include "providers/LocalSpeechWorker.h"
#include "providers/SpeechAudio.h"

#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QMutex>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QThread>
#include <QtEndian>

#include <algorithm>
#include <atomic>

using namespace speecher;

namespace {

// What the fake engine below did, read once its signals are in.
struct FakeModelCounts {
    std::atomic<int> loads = 0;
    std::atomic<int> sessions = 0;
    std::atomic<int> liveModels = 0;
    // Sessions not yet destroyed, how often a model went under one, and how
    // often two calls ran on one model, both of which transcribe.cpp forbids.
    std::atomic<int> liveSessions = 0;
    std::atomic<int> modelsGoneUnderSessions = 0;
    std::atomic<int> overlappingCalls = 0;
    // How many models memory takes at once.
    std::atomic<int> room = 100;
    // Sessions held in a call by the word kHeldWord, until heldOpen or
    // their own abort.
    std::atomic<int> held = 0;
    std::atomic_bool heldOpen = false;
    // The most audio one run or stream was given.
    std::atomic<qsizetype> longestRunBytes = 0;

    // The words of each call on any model, in the order the calls ended.
    QStringList calls()
    {
        const QMutexLocker lock(&m_mutex);
        return m_calls;
    }
    void noteCall(const QString &words)
    {
        const QMutexLocker lock(&m_mutex);
        m_calls << words;
    }

private:
    QMutex m_mutex;
    QStringList m_calls;
};

void noteRun(FakeModelCounts &counts, qsizetype bytes)
{
    if (bytes > counts.longestRunBytes) {
        counts.longestRunBytes = bytes;
    }
}

// A word a fake session stops on mid-call, as a slow model would.
constexpr qint16 kHeldWord = 99;
// Another person's voice: a run with it and other words comes back empty, as
// Parakeet v3's may.
constexpr qint16 kOtherVoice = 97;
// One a fake speaker session fails on.
constexpr qint16 kBrokenWord = 98;

// A 100 ms chunk the fake hears as the word "w<word>"; quiet() it hears as
// nothing.
QByteArray spoken(qint16 word)
{
    QByteArray chunk(kSpeechChunkBytes, 0);
    qToLittleEndian<qint16>(word, chunk.data());
    return chunk;
}

QByteArray quiet()
{
    return QByteArray(kSpeechChunkBytes, 0);
}

// spoken(word) as loud as speech, so it never counts as a pause.
QByteArray voiced(qint16 word)
{
    QByteArray chunk(kSpeechChunkBytes, 0);
    for (qsizetype at = 0; at < chunk.size(); at += 2) {
        qToLittleEndian<qint16>(at == 0 ? word : qint16(3000), chunk.data() + at);
    }
    return chunk;
}

QString fakeWords(const QByteArray &pcm)
{
    QStringList words;
    for (qsizetype at = 0; at + kSpeechChunkBytes <= pcm.size(); at += kSpeechChunkBytes) {
        if (const qint16 word = qFromLittleEndian<qint16>(pcm.constData() + at)) {
            words << QStringLiteral("w%1").arg(word);
        }
    }
    return words.join(QLatin1Char(' '));
}

class FakeEngine;

// A streaming session commits each word as it is fed.
class FakeSession final : public LocalSpeechEngine::Session {
public:
    FakeSession(FakeEngine &engine, FakeModelCounts &counts, std::function<bool()> shouldAbort);
    ~FakeSession() override;

    std::optional<QString> transcribe(const QByteArray &pcm16, const QString &, QString *) override
    {
        noteRun(m_counts, pcm16.size());
        const QString words = fakeWords(pcm16);
        const QString other = QStringLiteral("w%1").arg(kOtherVoice);
        const bool mixed = words.contains(other) && !QString(words).remove(other).trimmed().isEmpty();
        return hear(pcm16) ? std::optional(mixed ? QString() : words) : std::nullopt;
    }
    std::optional<QString> transcribeTimed(const QByteArray &pcm16, const QString &language,
                                           TranscriptTiming, QList<TranscriptSegment> *, QString *error) override
    {
        return transcribe(pcm16, language, error);
    }
    bool beginStream(const QString &, QString *) override
    {
        m_committed.clear();
        m_streamBytes = 0;
        return true;
    }
    bool feed(const QByteArray &pcm16, LocalSpeechEngine::StreamText *text, QString *) override
    {
        if (!hear(pcm16)) {
            return false;
        }
        m_streamBytes += pcm16.size();
        noteRun(m_counts, m_streamBytes);
        if (const QString words = fakeWords(pcm16); !words.isEmpty()) {
            m_committed += words + QLatin1Char(' ');
        }
        text->committed = m_committed;
        return true;
    }
    std::optional<QString> finalize(QString *) override { return m_committed.trimmed(); }

private:
    // One call on the model. False when it was aborted, which says no error.
    bool hear(const QByteArray &pcm16);

    FakeEngine &m_engine;
    FakeModelCounts &m_counts;
    std::function<bool()> m_shouldAbort;
    QString m_committed;
    qsizetype m_streamBytes = 0;
};

// Hears each word as a speaker of that number, and settles all but the last
// chunk it has.
class FakeSpeakerSession final : public LocalSpeechEngine::SpeakerSession {
public:
    FakeSpeakerSession(FakeEngine &engine, FakeModelCounts &counts, std::function<bool()> shouldAbort)
        : m_calls(engine, counts, std::move(shouldAbort))
    {
    }
    bool begin(bool, QString *) override { return true; }
    bool feed(const QByteArray &pcm16, LocalSpeechEngine::Speakers *speakers, QString *error) override
    {
        if (!m_calls.transcribe(pcm16, {}, error)) {
            return false;
        }
        if (fakeWords(pcm16).contains(QStringLiteral("w%1").arg(kBrokenWord))) {
            *error = QStringLiteral("The model broke.");
            return false;
        }
        m_pcm += pcm16;
        *speakers = heard(m_pcm.size() - kSpeechChunkBytes);
        return true;
    }
    bool finish(LocalSpeechEngine::Speakers *speakers, QString *) override
    {
        *speakers = heard(m_pcm.size());
        return true;
    }

private:
    LocalSpeechEngine::Speakers heard(qsizetype settledBytes) const
    {
        LocalSpeechEngine::Speakers speakers{{}, settledBytes * 1000 / kSpeechBytesPerSecond};
        for (qsizetype at = 0; at < settledBytes; at += kSpeechChunkBytes) {
            const int speaker = qFromLittleEndian<qint16>(m_pcm.constData() + at);
            const qint64 startMs = at * 1000 / kSpeechBytesPerSecond;
            if (speaker != 0) {
                speakers.turns.append({startMs, startMs + 100, speaker, false});
            }
        }
        return speakers;
    }

    FakeSession m_calls;
    QByteArray m_pcm;
};

class FakeEngine final : public LocalSpeechEngine {
public:
    FakeEngine(FakeModelCounts &counts, bool streams)
        : m_counts(counts)
        , m_streams(streams)
    {
    }
    ~FakeEngine() override
    {
        if (sessions > 0) {
            ++m_counts.modelsGoneUnderSessions;
        }
        if (m_loaded) {
            --m_counts.liveModels;
        }
    }
    LoadResult load(const QString &modelPath, const LocalRunsOn &, QString *) override
    {
        ++m_counts.loads;
        ++m_counts.liveModels;
        m_loaded = true;
        m_name = QFileInfo(modelPath).baseName();
        return LoadResult::Loaded;
    }
    bool hasRoomFor(const QString &, const LocalRunsOn &) const override
    {
        return m_counts.liveModels < m_counts.room;
    }
    QString runsOnDescription() const override { return m_name; }
    bool streams() const override { return m_streams; }
    std::unique_ptr<Session> openSession(std::function<bool()> shouldAbort, QString *) override
    {
        ++m_counts.sessions;
        return std::make_unique<FakeSession>(*this, m_counts, std::move(shouldAbort));
    }
    std::unique_ptr<SpeakerSession> openSpeakerSession(std::function<bool()> shouldAbort, QString *) override
    {
        return std::make_unique<FakeSpeakerSession>(*this, m_counts, std::move(shouldAbort));
    }

    std::atomic<int> sessions = 0;
    std::atomic<int> callsRunning = 0;

private:
    FakeModelCounts &m_counts;
    bool m_streams;
    bool m_loaded = false;
    QString m_name;
};

FakeSession::FakeSession(FakeEngine &engine, FakeModelCounts &counts, std::function<bool()> shouldAbort)
    : m_engine(engine)
    , m_counts(counts)
    , m_shouldAbort(std::move(shouldAbort))
{
    ++m_engine.sessions;
    ++m_counts.liveSessions;
}

FakeSession::~FakeSession()
{
    --m_engine.sessions;
    --m_counts.liveSessions;
}

bool FakeSession::hear(const QByteArray &pcm16)
{
    if (m_engine.callsRunning++ > 0) {
        ++m_counts.overlappingCalls;
    }
    const QString words = fakeWords(pcm16);
    bool aborted = false;
    if (words.contains(QStringLiteral("w%1").arg(kHeldWord))) {
        ++m_counts.held;
        while (!m_counts.heldOpen && !(aborted = m_shouldAbort && m_shouldAbort())) {
            QThread::msleep(1);
        }
        --m_counts.held;
    }
    m_counts.noteCall(words);
    --m_engine.callsRunning;
    return !aborted;
}

std::shared_ptr<LocalSpeechWorker> fakeWorker(FakeModelCounts &counts, bool streams)
{
    return std::make_shared<LocalSpeechWorker>(
        [&counts, streams](const QString &) { return std::make_unique<FakeEngine>(counts, streams); });
}

SpeechSettings settingsFor(const QString &modelId)
{
    SpeechSettings settings;
    localModelId(settings) = modelId;
    return settings;
}

// The model's file in store, the size the catalog gives, so it counts as
// downloaded.
bool fakeDownload(const LocalModelStore &store, const QString &modelId)
{
    const LocalModel *model = findLocalModel(modelId);
    QFile file(store.modelPath(*model));
    return QDir().mkpath(QFileInfo(file).path()) && file.open(QIODevice::WriteOnly) && file.resize(model->sizeBytes);
}

QStringList texts(const QSignalSpy &spy)
{
    QStringList result;
    for (const QList<QVariant> &signal : spy) {
        result << signal.at(1).toString();
    }
    return result;
}

class LocalSpeechTests : public QObject {
    Q_OBJECT

private slots:
    // An explicit backend that is missing fails the load rather than running
    // somewhere else. No model file is needed to get that far.
    void anUnavailableBackendFailsTheLoad()
    {
        const QList<LocalSpeechEngine::Device> devices = LocalSpeechEngine::devices();
        if (std::any_of(devices.cbegin(), devices.cend(), [](const LocalSpeechEngine::Device &device) {
                return device.kind == QStringLiteral("rocm");
            })) {
            QSKIP("This computer runs ROCm.");
        }
        const std::unique_ptr<LocalSpeechEngine> engine = LocalSpeechEngine::create({});
        QString error;
        QCOMPARE(engine->load(QStringLiteral("/nonexistent.gguf"), {QStringLiteral("rocm"), {}}, &error),
                 LocalSpeechEngine::LoadResult::Failed);
        QCOMPARE(error, QStringLiteral("ROCm is not available on this computer. Choose where the model "
                                       "runs in Models › This computer."));
        QVERIFY(engine->runsOnDescription().isEmpty());
    }

    void streamSplitKeepsPartWordsTentative()
    {
        // Mid-word commit: "wor" is not a whole word yet.
        StreamSplit split = splitStreamText({QStringLiteral("hello wor"), QStringLiteral("ld again")}, 0);
        QCOMPARE(split.finalWords, QStringLiteral("hello"));
        QCOMPARE(split.partial, QStringLiteral(" world again"));
        QCOMPARE(split.finalChars, 5);

        // The committed word is complete once a space follows it.
        split = splitStreamText({QStringLiteral("hello world "), QStringLiteral("again")}, 5);
        QCOMPARE(split.finalWords, QStringLiteral(" world"));
        QCOMPARE(split.partial, QStringLiteral(" again"));
        QCOMPARE(split.finalChars, 11);

        // Committed text that grows only inside the last word adds no final.
        split = splitStreamText({QStringLiteral("hello world aga"), QStringLiteral("in")}, 11);
        QVERIFY(split.finalWords.isEmpty());
        QCOMPARE(split.partial, QStringLiteral(" again"));
        QCOMPARE(split.finalChars, 11);

        // Nothing committed yet: all of it is tentative.
        split = splitStreamText({{}, QStringLiteral("the night")}, 0);
        QVERIFY(split.finalWords.isEmpty());
        QCOMPARE(split.partial, QStringLiteral("the night"));
    }

    void shorterRawFinalDoesNotDiscardCommittedStreamText()
    {
        const QString committed = QStringLiteral(
            "The night was clear, starlit and splendid. The tempest had passed away, "
            "and the sweet influences of the evening had restored life, peace and security everywhere.");
        const QString truncated = QStringLiteral(
            "The night was clear, starlit and splendid. The tempest had passed away.");
        TranscriptState transcript;
        const StreamSplit split = splitStreamText({committed, {}}, 0);
        transcript.commitFinal(split.finalWords);
        transcript.setPartial(split.partial);
        QCOMPARE(transcript.text(), committed);

        // Finalization must not replace the already committed sentence with
        // a shorter raw model hypothesis.
        transcript.replaceAttemptFinals(finalStreamText(committed, truncated));
        QCOMPARE(transcript.text(), committed);

        const QString revised = QStringLiteral(
            "The night was clear, starlit, and splendid. The tempest had passed away, "
            "and the sweet influences of the evening had restored life, peace, and security everywhere.");
        QCOMPARE(finalStreamText(committed, revised), revised);
    }

    void recordingGetsOneFinalPerUtterance_data()
    {
        QTest::addColumn<bool>("streams");
        QTest::newRow("streaming model") << true;
        QTest::newRow("batch model") << false;
    }

    // Each utterance a recording marks is one final, the last one's at the
    // end, and no whole-attempt transcript replaces them.
    void recordingGetsOneFinalPerUtterance()
    {
        QFETCH(bool, streams);
        QTemporaryDir dir;
        LocalModelStore store(dir.path(), QUrl());
        QVERIFY(fakeDownload(store, QStringLiteral("moonshine-small")));
        FakeModelCounts counts;
        LocalSpeechTranscriber transcriber(store, fakeWorker(counts, streams));
        QSignalSpy connected(&transcriber, &SpeechTranscriber::attemptConnected);
        QSignalSpy finals(&transcriber, &SpeechTranscriber::finalTranscript);
        QSignalSpy transcripts(&transcriber, &SpeechTranscriber::attemptTranscript);
        QSignalSpy completed(&transcriber, &SpeechTranscriber::attemptCompleted);
        QSignalSpy failed(&transcriber, &SpeechTranscriber::failed);
        SpeechSettings settings;
        localModelId(settings) = QStringLiteral("moonshine-small");

        transcriber.startAttempt(1, settings, {.cutIntoUtterances = true});
        // A recording counts as started once the model is loaded.
        QVERIFY(connected.wait(2000));
        transcriber.sendAudio(1, quiet());
        transcriber.beginUtterance(1);
        transcriber.sendAudio(1, spoken(1));
        transcriber.sendAudio(1, spoken(2));
        transcriber.endUtterance(1);
        transcriber.sendAudio(1, quiet());
        QTRY_COMPARE(texts(finals), QStringList{QStringLiteral("w1 w2")});
        transcriber.beginUtterance(1);
        transcriber.sendAudio(1, spoken(3));
        transcriber.finishInput(1);
        QVERIFY(completed.wait(2000));
        QCOMPARE(texts(finals), (QStringList{QStringLiteral("w1 w2"), QStringLiteral("w3")}));
        QVERIFY(transcripts.isEmpty());
        QVERIFY(failed.isEmpty());

        // Dictation is as before: a streaming model's runs of words as they
        // are committed, then the whole text in their place, and a batch
        // model's text at the end.
        finals.clear();
        transcriber.startAttempt(2, settings, {});
        transcriber.sendAudio(2, spoken(1));
        transcriber.endUtterance(2);
        transcriber.sendAudio(2, spoken(2));
        transcriber.finishInput(2);
        QVERIFY(completed.wait(2000));
        QCOMPARE(texts(transcripts), QStringList{QStringLiteral("w1 w2")});
        QCOMPARE(finals.isEmpty(), !streams);
        if (streams) {
            QCOMPARE(texts(finals).join(QLatin1Char(' ')).simplified(), QStringLiteral("w1 w2"));
        }
        QVERIFY(connected.size() == 1 && failed.isEmpty());
    }

    void audioPiecesEndAtAPauseOrTheLongestPiece()
    {
        // A pause before the shortest piece is passed over, and so is a dip
        // shorter than a pause after it; the first pause after it ends the
        // piece, the pause going with it.
        AudioPieces pieces;
        QByteArray run;
        for (int chunk = 0; chunk < 100; ++chunk) run += voiced(1);
        run += quiet() + quiet() + quiet();
        for (int chunk = 0; chunk < 150; ++chunk) run += voiced(1);
        run += quiet() + quiet();
        for (int chunk = 0; chunk < 10; ++chunk) run += voiced(1);
        run += quiet() + quiet() + quiet() + voiced(1);
        AudioPieces::Fit fit = pieces.fit(run);
        QVERIFY(fit.ends);
        QCOMPARE(fit.bytes, 268 * kSpeechChunkBytes);

        // Speech with no pause ends at the longest piece, however the audio
        // arrives, and the rest starts the next.
        QByteArray speech;
        for (int chunk = 0; chunk < 450; ++chunk) speech += voiced(1);
        fit = pieces.fit(QByteArrayView(speech).first(kSpeechChunkBytes / 2));
        QCOMPARE(fit.bytes, kSpeechChunkBytes / 2);
        QVERIFY(!fit.ends);
        fit = pieces.fit(QByteArrayView(speech).sliced(kSpeechChunkBytes / 2));
        QVERIFY(fit.ends);
        QCOMPARE(fit.bytes + kSpeechChunkBytes / 2, AudioPieces::kLongestPieceBytes);
        // The last piece is whatever is left.
        fit = pieces.fit(QByteArrayView(speech).sliced(AudioPieces::kLongestPieceBytes));
        QCOMPARE(fit.bytes, 50 * kSpeechChunkBytes);
        QVERIFY(!fit.ends);

        QCOMPARE(joinPieceTexts(QStringLiteral("one two "), QStringLiteral(" three")), QStringLiteral("one two three"));
        QCOMPARE(joinPieceTexts(QString(), QStringLiteral("three")), QStringLiteral("three"));
        QCOMPARE(joinPieceTexts(QStringLiteral("一二"), QStringLiteral("三")), QStringLiteral("一二三"));
    }

    // 95 s of speech, a model run never longer than the longest piece, and
    // every word once in order, the last piece's too.
    void longAudioReachesTheModelInPieces_data()
    {
        QTest::addColumn<bool>("streams");
        QTest::addColumn<bool>("cutIntoUtterances");
        QTest::newRow("streaming dictation") << true << false;
        QTest::newRow("batch dictation") << false << false;
        QTest::newRow("streaming utterance") << true << true;
        QTest::newRow("batch utterance") << false << true;
    }

    void longAudioReachesTheModelInPieces()
    {
        QFETCH(bool, streams);
        QFETCH(bool, cutIntoUtterances);
        QTemporaryDir dir;
        LocalModelStore store(dir.path(), QUrl());
        QVERIFY(fakeDownload(store, QStringLiteral("moonshine-small")));
        FakeModelCounts counts;
        LocalSpeechTranscriber transcriber(store, fakeWorker(counts, streams));
        QSignalSpy finals(&transcriber, &SpeechTranscriber::finalTranscript);
        QSignalSpy transcripts(&transcriber, &SpeechTranscriber::attemptTranscript);
        QSignalSpy completed(&transcriber, &SpeechTranscriber::attemptCompleted);
        QSignalSpy failed(&transcriber, &SpeechTranscriber::failed);
        SpeechSettings settings;
        localModelId(settings) = QStringLiteral("moonshine-small");

        transcriber.startAttempt(1, settings, {.cutIntoUtterances = cutIntoUtterances});
        if (cutIntoUtterances) {
            transcriber.beginUtterance(1);
        }
        QStringList words;
        for (int chunk = 1; chunk <= 950; ++chunk) {
            // Past kHeldWord. A pause a little past the shortest piece.
            const qint16 word = qint16(1000 + chunk);
            const bool paused = chunk >= 251 && chunk <= 253;
            transcriber.sendAudio(1, paused ? quiet() : voiced(word));
            if (!paused) {
                words << QStringLiteral("w%1").arg(word);
            }
        }
        transcriber.finishInput(1);
        QVERIFY(completed.wait(10000));
        QVERIFY(failed.isEmpty());

        const QString expected = words.join(QLatin1Char(' '));
        if (cutIntoUtterances) {
            QCOMPARE(texts(finals), QStringList{expected});
        } else {
            QCOMPARE(texts(transcripts), QStringList{expected});
            if (streams) {
                QCOMPARE(texts(finals).join(QLatin1Char(' ')).simplified(), expected);
            }
        }
        // 40 s: Cohere left out words of a 60 s run, and Moonshine Streaming
        // aborts past 81.9 s.
        QVERIFY(counts.longestRunBytes > 0);
        QVERIFY2(counts.longestRunBytes <= qsizetype(40) * kSpeechBytesPerSecond,
                 qPrintable(QString::number(counts.longestRunBytes)));
    }

    // Two voices in one utterance can leave a model hearing neither, so each is
    // tried alone. Audio with no speech in it isn't.
    void speechHeardAsNothingIsTriedInParts()
    {
        QTemporaryDir dir;
        LocalModelStore store(dir.path(), QUrl());
        QVERIFY(fakeDownload(store, QStringLiteral("moonshine-small")));
        FakeModelCounts counts;
        LocalSpeechTranscriber transcriber(store, fakeWorker(counts, false));
        QSignalSpy finals(&transcriber, &SpeechTranscriber::finalTranscript);
        QSignalSpy completed(&transcriber, &SpeechTranscriber::attemptCompleted);
        transcriber.startAttempt(1, settingsFor(QStringLiteral("moonshine-small")), {.cutIntoUtterances = true});
        transcriber.beginUtterance(1);
        QStringList words;
        for (int chunk = 0; chunk < 180; ++chunk) {
            const qint16 word = chunk < 90 ? qint16(1000 + chunk) : kOtherVoice;
            transcriber.sendAudio(1, chunk == 90 ? quiet() : voiced(word));
            if (chunk != 90) {
                words << QStringLiteral("w%1").arg(word);
            }
        }
        transcriber.finishInput(1);
        QVERIFY(completed.wait(10000));
        QCOMPARE(texts(finals), QStringList{words.join(QLatin1Char(' '))});
        QVERIFY(!cutOfUnheardSpeech(QByteArray(20 * kSpeechBytesPerSecond, 0)));
    }

    // A scrap of someone else's voice can leave a model hearing nothing of the
    // short sentence after it.
    void aShortSentenceIsTriedWithoutTheScrapInFront()
    {
        QTemporaryDir dir;
        LocalModelStore store(dir.path(), QUrl());
        QVERIFY(fakeDownload(store, QStringLiteral("moonshine-small")));
        FakeModelCounts counts;
        LocalSpeechTranscriber transcriber(store, fakeWorker(counts, false));
        QSignalSpy finals(&transcriber, &SpeechTranscriber::finalTranscript);
        QSignalSpy completed(&transcriber, &SpeechTranscriber::attemptCompleted);
        transcriber.startAttempt(1, settingsFor(QStringLiteral("moonshine-small")), {.cutIntoUtterances = true});
        transcriber.beginUtterance(1);
        QStringList words;
        for (int chunk = 0; chunk < 40; ++chunk) {
            const qint16 word = chunk < 2 ? kOtherVoice : qint16(1000 + chunk);
            const bool pause = chunk >= 2 && chunk < 7;
            transcriber.sendAudio(1, pause ? quiet() : voiced(word));
            if (chunk >= 7) {
                words << QStringLiteral("w%1").arg(word);
            }
        }
        transcriber.finishInput(1);
        QVERIFY(completed.wait(10000));
        QCOMPARE(texts(finals), QStringList{words.join(QLatin1Char(' '))});
        QVERIFY(!startPastFirstPause(QByteArray(4 * kSpeechBytesPerSecond, 0)));
    }

    // A recording's two sides load the model once, with a session each, and a
    // dictation with another model runs beside them on its own.
    void transcribersShareAModelAndRunBesideAnother()
    {
        QTemporaryDir dir;
        LocalModelStore store(dir.path(), QUrl());
        QVERIFY(fakeDownload(store, QStringLiteral("moonshine-small")));
        QVERIFY(fakeDownload(store, QStringLiteral("moonshine-medium")));
        FakeModelCounts counts;
        const auto worker = fakeWorker(counts, true);
        LocalSpeechTranscriber me(store, worker);
        LocalSpeechTranscriber them(store, worker);
        LocalSpeechTranscriber dictation(store, worker);
        QSignalSpy myFinals(&me, &SpeechTranscriber::finalTranscript);
        QSignalSpy theirFinals(&them, &SpeechTranscriber::finalTranscript);
        QSignalSpy dictated(&dictation, &SpeechTranscriber::attemptTranscript);
        QSignalSpy speedTest(&dictation, &LocalSpeechTranscriber::speedTestFinished);
        QSignalSpy runsOn(&dictation, &LocalSpeechTranscriber::runsOnChanged);
        const SpeechSettings settings = settingsFor(QStringLiteral("moonshine-small"));

        me.startAttempt(1, settings, {.cutIntoUtterances = true});
        them.startAttempt(1, settings, {.cutIntoUtterances = true});
        me.beginUtterance(1);
        them.beginUtterance(1);
        me.sendAudio(1, spoken(1));
        them.sendAudio(1, spoken(2));
        me.sendAudio(1, spoken(3));
        me.endUtterance(1);
        them.endUtterance(1);
        QTRY_COMPARE(texts(myFinals), QStringList{QStringLiteral("w1 w3")});
        QTRY_COMPARE(texts(theirFinals), QStringList{QStringLiteral("w2")});
        QCOMPARE(counts.loads.load(), 1);
        QCOMPARE(counts.sessions.load(), 2);
        // Every transcriber hears where the model runs, whoever loaded it.
        QCOMPARE(runsOn.size(), 1);
        QCOMPARE(runsOn.first().at(0).toString(), QStringLiteral("moonshine-streaming-small-Q8_0"));

        // The Speed Test waits for the recording.
        dictation.runSpeedTest(QStringLiteral("moonshine-small"), {});
        QCOMPARE(speedTest.first().at(2).toString(),
                 QStringLiteral("A dictation or meeting is using this computer. Test the speed again once it is done."));

        // Their side is held mid-call, and the dictation doesn't wait for it.
        them.beginUtterance(1);
        them.sendAudio(1, spoken(kHeldWord));
        QTRY_COMPARE(counts.held.load(), 1);
        dictation.startAttempt(1, settingsFor(QStringLiteral("moonshine-medium")), {});
        dictation.sendAudio(1, spoken(4));
        dictation.finishInput(1);
        QTRY_COMPARE(texts(dictated), QStringList{QStringLiteral("w4")});
        QCOMPARE(counts.held.load(), 1);
        QCOMPARE(counts.liveModels.load(), 2);
        QCOMPARE(runsOn.last().at(0).toString(), QStringLiteral("moonshine-streaming-medium-Q8_0"));

        // The dictation moves on to the recording's model, and the one only it
        // used goes.
        dictation.startAttempt(2, settings, {});
        QTRY_COMPARE(counts.liveModels.load(), 1);
        QTRY_COMPARE(runsOn.last().at(0).toString(), QStringLiteral("moonshine-streaming-small-Q8_0"));
        QCOMPARE(counts.loads.load(), 2);
        counts.heldOpen = true;
        QCOMPARE(counts.modelsGoneUnderSessions.load(), 0);
        QCOMPARE(counts.overlappingCalls.load(), 0);
    }

    // On one model, dictation goes ahead of what a recording has waiting, and
    // between the pieces of a long utterance, but not into a call.
    void dictationWaitsOnlyForTheCallRunning()
    {
        QTemporaryDir dir;
        LocalModelStore store(dir.path(), QUrl());
        QVERIFY(fakeDownload(store, QStringLiteral("moonshine-small")));
        FakeModelCounts counts;
        const auto worker = fakeWorker(counts, false);
        LocalSpeechTranscriber me(store, worker);
        LocalSpeechTranscriber them(store, worker);
        LocalSpeechTranscriber dictation(store, worker);
        QSignalSpy connected(&dictation, &SpeechTranscriber::attemptConnected);
        QSignalSpy theirFinals(&them, &SpeechTranscriber::finalTranscript);
        QSignalSpy myFinals(&me, &SpeechTranscriber::finalTranscript);
        const SpeechSettings settings = settingsFor(QStringLiteral("moonshine-small"));

        // Two pieces of 40 s, the first held.
        them.startAttempt(1, settings, {.cutIntoUtterances = true});
        them.beginUtterance(1);
        them.sendAudio(1, voiced(kHeldWord));
        for (int chunk = 1; chunk < 500; ++chunk) {
            them.sendAudio(1, voiced(chunk < 400 ? 1 : 2));
        }
        them.endUtterance(1);
        QTRY_COMPARE(counts.held.load(), 1);
        me.startAttempt(1, settings, {.cutIntoUtterances = true});
        me.beginUtterance(1);
        me.sendAudio(1, spoken(3));
        me.endUtterance(1);
        dictation.startAttempt(1, settings, {});
        dictation.sendAudio(1, spoken(4));
        dictation.finishInput(1);
        QTRY_COMPARE(counts.sessions.load(), 3);
        // Both have had time to ask for the model.
        QTest::qWait(100);
        QCOMPARE(counts.calls(), QStringList());

        counts.heldOpen = true;
        QTRY_COMPARE(theirFinals.size() + myFinals.size(), 2);
        const QStringList calls = counts.calls();
        QCOMPARE(calls.size(), 4);
        QVERIFY(calls[0].startsWith(QStringLiteral("w%1 ").arg(kHeldWord)));
        QCOMPARE(calls[1], QStringLiteral("w4"));
        QCOMPARE(calls[2], QStringLiteral("w3"));
        QVERIFY(calls[3].startsWith(QStringLiteral("w2 ")));
        QCOMPARE(counts.overlappingCalls.load(), 0);
    }

    // The pass over an ended call starts no call while a dictation or a
    // recording runs, whatever its model, and goes on after.
    void aBackgroundPassYieldsBetweenUtterances()
    {
        QTemporaryDir dir;
        LocalModelStore store(dir.path(), QUrl());
        QVERIFY(fakeDownload(store, QStringLiteral("moonshine-small")));
        QVERIFY(fakeDownload(store, QStringLiteral("moonshine-medium")));
        FakeModelCounts counts;
        const auto worker = fakeWorker(counts, false);
        LocalSpeechTranscriber pass(store, worker);
        LocalSpeechTranscriber dictation(store, worker);
        QSignalSpy passFinals(&pass, &SpeechTranscriber::finalTranscript);
        QSignalSpy connected(&pass, &SpeechTranscriber::attemptConnected);
        QSignalSpy dictated(&dictation, &SpeechTranscriber::attemptTranscript);
        const SpeechSettings settings = settingsFor(QStringLiteral("moonshine-small"));
        const SpeechAttemptOptions background{.cutIntoUtterances = true, .background = true};
        const auto say = [&pass](quint64 attemptId, qint16 word) {
            pass.beginUtterance(attemptId);
            pass.sendAudio(attemptId, spoken(word));
            pass.endUtterance(attemptId);
        };

        pass.startAttempt(1, settings, background);
        say(1, kHeldWord);
        say(1, 1);
        QTRY_COMPARE(counts.held.load(), 1);
        dictation.startAttempt(1, settingsFor(QStringLiteral("moonshine-medium")), {});
        QTRY_COMPARE(counts.liveModels.load(), 2);
        counts.heldOpen = true;
        QTRY_COMPARE(passFinals.size(), 1);
        // The dictation is open, though it has no call to run.
        QTest::qWait(100);
        QCOMPARE(passFinals.size(), 1);
        dictation.sendAudio(1, spoken(2));
        dictation.finishInput(1);
        QTRY_COMPARE(texts(dictated), QStringList{QStringLiteral("w2")});
        QTRY_COMPARE(passFinals.size(), 2);

        // Nor does it load its model meanwhile, and it can be given up there.
        pass.cancelAttempt(1);
        connected.clear();
        dictation.startAttempt(2, settings, {});
        QTRY_COMPARE(counts.sessions.load(), 3);
        pass.startAttempt(2, settings, background);
        QTest::qWait(100);
        QVERIFY(connected.isEmpty());
        pass.cancelAttempt(2);
        pass.startAttempt(3, settings, background);
        dictation.cancelAttempt(2);
        QTRY_COMPARE(connected.size(), 1);
        QCOMPARE(connected.first().at(0).toULongLong(), quint64(3));
    }

    // A model nobody uses makes room for another, and one in use fails the
    // other with the reason, and only that one.
    void aSecondModelNeedsRoom()
    {
        QTemporaryDir dir;
        LocalModelStore store(dir.path(), QUrl());
        QVERIFY(fakeDownload(store, QStringLiteral("moonshine-small")));
        QVERIFY(fakeDownload(store, QStringLiteral("moonshine-medium")));
        FakeModelCounts counts;
        counts.room = 1;
        const auto worker = fakeWorker(counts, false);
        LocalSpeechTranscriber recording(store, worker);
        LocalSpeechTranscriber dictation(store, worker);
        QSignalSpy connected(&recording, &SpeechTranscriber::attemptConnected);
        QSignalSpy finals(&recording, &SpeechTranscriber::finalTranscript);
        QSignalSpy dictated(&dictation, &SpeechTranscriber::attemptTranscript);
        QSignalSpy failed(&dictation, &SpeechTranscriber::failed);
        const SpeechSettings medium = settingsFor(QStringLiteral("moonshine-medium"));

        recording.startAttempt(1, settingsFor(QStringLiteral("moonshine-small")), {.cutIntoUtterances = true});
        QTRY_COMPARE(connected.size(), 1);
        dictation.startAttempt(1, medium, {});
        QTRY_COMPARE(failed.size(), 1);
        QCOMPARE(failed.first().at(0).value<SpeechFailure>().message,
                 QStringLiteral("This computer doesn't have enough free memory to run a second model beside the one "
                                "in use. Close other programs, or choose the same model for both or a smaller one."));
        recording.beginUtterance(1);
        recording.sendAudio(1, spoken(1));
        recording.finishInput(1);
        QTRY_COMPARE(texts(finals), QStringList{QStringLiteral("w1")});

        QTRY_VERIFY(!worker->attemptRunning());
        dictation.startAttempt(2, medium, {});
        dictation.sendAudio(2, spoken(2));
        dictation.finishInput(2);
        QTRY_COMPARE(texts(dictated), QStringList{QStringLiteral("w2")});
        QCOMPARE(counts.liveModels.load(), 1);
        QCOMPARE(counts.modelsGoneUnderSessions.load(), 0);
        QCOMPARE(failed.size(), 1);
    }

    // On the shared model, a dictation with the same model runs beside a
    // recording; one side of the call going doesn't wait on another
    // client's call in progress; and a dictation cancelled mid-call stops
    // without stopping the call's other side.
    void oneClientGoingLeavesTheOthers()
    {
        QTemporaryDir dir;
        LocalModelStore store(dir.path(), QUrl());
        QVERIFY(fakeDownload(store, QStringLiteral("moonshine-small")));
        FakeModelCounts counts;
        const auto worker = fakeWorker(counts, true);
        auto me = std::make_unique<LocalSpeechTranscriber>(store, worker);
        LocalSpeechTranscriber them(store, worker);
        LocalSpeechTranscriber dictation(store, worker);
        QSignalSpy theirFinals(&them, &SpeechTranscriber::finalTranscript);
        QSignalSpy theirFailures(&them, &SpeechTranscriber::failed);
        QSignalSpy dictationDone(&dictation, &SpeechTranscriber::attemptCompleted);
        QSignalSpy dictationFailed(&dictation, &SpeechTranscriber::failed);
        QSignalSpy dictationFinals(&dictation, &SpeechTranscriber::finalTranscript);
        SpeechSettings settings;
        localModelId(settings) = QStringLiteral("moonshine-small");

        me->startAttempt(1, settings, {.cutIntoUtterances = true});
        them.startAttempt(1, settings, {.cutIntoUtterances = true});
        dictation.startAttempt(1, settings, {});
        dictation.sendAudio(1, spoken(5));
        dictation.finishInput(1);
        QVERIFY(dictationDone.wait(2000));
        QVERIFY(dictationFailed.isEmpty());
        QTRY_COMPARE(counts.sessions.load(), 3);
        QCOMPARE(counts.loads.load(), 1);

        // A dictation held mid-call by a slow model.
        dictation.startAttempt(2, settings, {});
        dictation.sendAudio(2, spoken(kHeldWord));
        QTRY_COMPARE(counts.held.load(), 1);
        // My side of the call goes meanwhile, without waiting for it.
        QElapsedTimer going;
        going.start();
        me.reset();
        QVERIFY2(going.elapsed() < 500, qPrintable(QString::number(going.elapsed())));
        // Their side carries on behind the held call.
        them.beginUtterance(1);
        them.sendAudio(1, spoken(2));
        them.endUtterance(1);
        // Cancelling the dictation stops its call, and only its call.
        dictation.cancelAttempt(2);
        QTRY_COMPARE(counts.held.load(), 0);
        QTRY_COMPARE(texts(theirFinals), QStringList{QStringLiteral("w2")});
        QVERIFY(theirFailures.isEmpty());
        QVERIFY(dictationFailed.isEmpty());
        QVERIFY(!texts(dictationFinals).join(QLatin1Char(' ')).contains(QStringLiteral("w%1").arg(kHeldWord)));
        // My side's session closed with it; theirs and dictation's remain.
        QTRY_COMPARE(counts.liveSessions.load(), 2);

        them.finishInput(1);
        QTRY_VERIFY(!worker->attemptRunning());
        QCOMPARE(counts.loads.load(), 1);
        QCOMPARE(counts.modelsGoneUnderSessions.load(), 0);
    }

    // Turns come as they settle, and the end settles the rest.
    void speakersAreTrackedAsTheAudioComes()
    {
        FakeModelCounts counts;
        LocalSpeakerTracker tracker(fakeWorker(counts, false), QStringLiteral("/speakers.gguf"), {},
                                    LocalSpeakerTracker::Mode::Live);
        QSignalSpy turns(&tracker, &LocalSpeakerTracker::turnsChanged);
        QSignalSpy finished(&tracker, &LocalSpeakerTracker::finished);

        tracker.sendAudio(spoken(1));
        tracker.sendAudio(quiet());
        tracker.sendAudio(spoken(2));
        QTRY_VERIFY(!turns.isEmpty() && turns.last().at(1).toLongLong() == 200);
        QCOMPARE(turns.last().at(0).value<QList<SpeakerTurn>>(), QList<SpeakerTurn>({{0, 100, 1}}));
        QVERIFY(finished.isEmpty());

        tracker.finishInput();
        QTRY_COMPARE(finished.size(), 1);
        QCOMPARE(turns.last().at(0).value<QList<SpeakerTurn>>(), QList<SpeakerTurn>({{0, 100, 1}, {200, 300, 2}}));
        QCOMPARE(turns.last().at(1).toLongLong(), 300);
    }

    // A live one that falls half a minute behind skips what waits, and goes on
    // with who speaks now, on the call's clock.
    void aLiveTrackerThatFallsBehindSkipsAhead()
    {
        FakeModelCounts counts;
        LocalSpeakerTracker tracker(fakeWorker(counts, false), QStringLiteral("/speakers.gguf"), {},
                                    LocalSpeakerTracker::Mode::Live);
        QSignalSpy turns(&tracker, &LocalSpeakerTracker::turnsChanged);
        tracker.sendAudio(spoken(kHeldWord));
        QTRY_COMPARE(counts.held.load(), 1);
        for (int chunk = 0; chunk < 350; ++chunk) {
            tracker.sendAudio(quiet());
        }
        tracker.sendAudio(spoken(2));
        tracker.sendAudio(quiet());
        counts.heldOpen = true;
        QTRY_VERIFY(!turns.isEmpty() && turns.last().at(1).toLongLong() == 35200);
        QCOMPARE(turns.last().at(0).value<QList<SpeakerTurn>>().last(), (SpeakerTurn{35100, 35200, 2}));
        QVERIFY(counts.longestRunBytes.load() < qsizetype(30) * kSpeechBytesPerSecond);
    }

    // A tracker that fails, or goes while the model is busy with its audio,
    // leaves the recording beside it alone.
    void aRecordingOutlivesItsSpeakerTracker()
    {
        QTemporaryDir dir;
        LocalModelStore store(dir.path(), QUrl());
        QVERIFY(fakeDownload(store, QStringLiteral("moonshine-small")));
        FakeModelCounts counts;
        const auto worker = fakeWorker(counts, false);
        LocalSpeechTranscriber recording(store, worker);
        QSignalSpy finals(&recording, &SpeechTranscriber::finalTranscript);
        QSignalSpy recordingFailed(&recording, &SpeechTranscriber::failed);
        recording.startAttempt(1, settingsFor(QStringLiteral("moonshine-small")), {.cutIntoUtterances = true});
        const auto say = [&recording](qint16 word) {
            recording.beginUtterance(1);
            recording.sendAudio(1, spoken(word));
            recording.endUtterance(1);
        };

        LocalSpeakerTracker broken(worker, QStringLiteral("/speakers.gguf"), {}, LocalSpeakerTracker::Mode::Live);
        QSignalSpy failed(&broken, &LocalSpeakerTracker::failed);
        QSignalSpy finished(&broken, &LocalSpeakerTracker::finished);
        broken.sendAudio(spoken(kBrokenWord));
        QTRY_COMPARE(failed.size(), 1);
        QCOMPARE(failed.first().at(0).toString(), QStringLiteral("The model broke."));
        broken.sendAudio(spoken(1));
        broken.finishInput();
        say(1);
        QTRY_COMPARE(texts(finals), QStringList{QStringLiteral("w1")});
        QVERIFY(finished.isEmpty() && failed.size() == 1);

        auto stopped =
            std::make_unique<LocalSpeakerTracker>(worker, QStringLiteral("/speakers.gguf"), LocalRunsOn{},
                                                  LocalSpeakerTracker::Mode::Live);
        stopped->sendAudio(spoken(kHeldWord));
        QTRY_COMPARE(counts.held.load(), 1);
        stopped.reset();
        QTRY_COMPARE(counts.held.load(), 0);
        say(2);
        QTRY_COMPARE(texts(finals), QStringList({QStringLiteral("w1"), QStringLiteral("w2")}));
        QVERIFY(recordingFailed.isEmpty());
        QCOMPARE(counts.modelsGoneUnderSessions.load(), 0);
    }

    // A whole call's speakers are told apart 30 s at a time, so a dictation
    // that starts meanwhile waits for one piece, not the call.
    void aBackgroundTrackerYieldsBetweenPieces()
    {
        QTemporaryDir dir;
        LocalModelStore store(dir.path(), QUrl());
        QVERIFY(fakeDownload(store, QStringLiteral("moonshine-small")));
        FakeModelCounts counts;
        const auto worker = fakeWorker(counts, false);
        LocalSpeakerTracker tracker(worker, QStringLiteral("/speakers.gguf"), {},
                                    LocalSpeakerTracker::Mode::Background);
        LocalSpeechTranscriber dictation(store, worker);
        QSignalSpy turns(&tracker, &LocalSpeakerTracker::turnsChanged);
        QSignalSpy finished(&tracker, &LocalSpeakerTracker::finished);
        QSignalSpy dictated(&dictation, &SpeechTranscriber::attemptTranscript);

        QByteArray call = spoken(kHeldWord);
        for (int chunk = 1; chunk < 700; ++chunk) {
            call += spoken(1);
        }
        tracker.sendAudio(call);
        tracker.finishInput();
        QTRY_COMPARE(counts.held.load(), 1);
        dictation.startAttempt(1, settingsFor(QStringLiteral("moonshine-small")), {});
        QTRY_COMPARE(counts.liveModels.load(), 2);
        counts.heldOpen = true;
        QTRY_COMPARE(turns.size(), 1);
        QTest::qWait(100);
        QCOMPARE(turns.size(), 1);
        dictation.sendAudio(1, spoken(2));
        dictation.finishInput(1);
        QTRY_COMPARE(texts(dictated), QStringList{QStringLiteral("w2")});
        QTRY_COMPARE(finished.size(), 1);
        QCOMPARE(turns.last().at(1).toLongLong(), 70000);
        QCOMPARE(counts.longestRunBytes.load(), qsizetype(30) * kSpeechBytesPerSecond);
    }

    void missingModelFailsWithAnActionableMessage()
    {
        QTemporaryDir dir;
        LocalModelStore store(dir.path(), QUrl());
        LocalSpeechTranscriber transcriber(store, std::make_shared<LocalSpeechWorker>());
        QSignalSpy failed(&transcriber, &SpeechTranscriber::failed);
        SpeechSettings settings;

        const std::optional<ProviderFailure> prepared = transcriber.prepare(settings, {});
        QVERIFY(prepared);
        QCOMPARE(prepared->kind, ProviderFailureKind::Unavailable);
        transcriber.startAttempt(7, settings, {});
        QVERIFY(failed.wait(2000));
        const SpeechFailure failure = failed.first().at(0).value<SpeechFailure>();
        QCOMPARE(failure.attemptId, quint64(7));
        QVERIFY(failure.message.contains(QStringLiteral("Models › This computer")));
        QCOMPARE(failure.kind, ProviderFailureKind::Unavailable);
    }
};

} // namespace

SPEECHER_TEST_SUITE(local_speech, LocalSpeechTests)

#include "test_local_speech.moc"
