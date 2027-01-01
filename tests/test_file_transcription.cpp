#include "common/test_http.h"
#include "common/test_suites.h"
#include "common/transcription_fixtures.h"

#include "app/HistoryKeeper.h"
#include "core/SeenApps.h"
#include "core/VocabularyLimit.h"
#include "core/history/HistoryStore.h"
#include "dictation/DictationSession.h"
#include "core/settings/SettingsKeys.h"
#include "providers/GeminiProvider.h"
#include "providers/SpeechChain.h"
#include "recording/RecordingSession.h"
#include "transcribe/TranscribePresentation.h"

#include <QAudioBuffer>
#include <QAudioDecoder>
#include <QDir>
#include <QElapsedTimer>
#include <QFileInfo>
#include <QMediaFormat>
#include <QMimeDatabase>
#include <QRegularExpression>
#include <QScopeGuard>
#include <QSignalSpy>
#if QT_VERSION >= QT_VERSION_CHECK(6, 8, 0)
#include <QAudioBufferInput>
#include <QImage>
#include <QMediaCaptureSession>
#include <QMediaRecorder>
#include <QVideoFrame>
#include <QVideoFrameInput>
#endif

#include <algorithm>
#include <cmath>

using namespace speecher;
using namespace speecher::test;

namespace {

#if QT_VERSION >= QT_VERSION_CHECK(6, 8, 0)
// Records half a second of 440 Hz tone beside a few plain video frames into
// path with Qt's own FFmpeg recorder (its audio and video inputs arrived in
// Qt 6.8), so the test needs no fixture files. Returns why it could not, or
// empty once the file is written.
QString recordClip(const QString &path, QMediaFormat::FileFormat container,
                   QMediaFormat::AudioCodec audioCodec, QMediaFormat::VideoCodec videoCodec)
{
    constexpr int rate = 44100;
    constexpr int samples = rate / 2;
    constexpr int frames = 5;
    QMediaCaptureSession session;
    QAudioBufferInput audio;
    QVideoFrameInput video;
    QMediaRecorder recorder;
    session.setAudioBufferInput(&audio);
    session.setVideoFrameInput(&video);
    session.setRecorder(&recorder);
    QMediaFormat format(container);
    format.setAudioCodec(audioCodec);
    format.setVideoCodec(videoCodec);
    recorder.setMediaFormat(format);
    recorder.setOutputLocation(QUrl::fromLocalFile(path));
    recorder.setAutoStop(true);

    QAudioFormat pcm;
    pcm.setSampleRate(rate);
    pcm.setChannelCount(1);
    pcm.setSampleFormat(QAudioFormat::Int16);
    int samplesSent = 0;
    QObject::connect(&audio, &QAudioBufferInput::readyToSendAudioBuffer, &audio, [&] {
        while (samplesSent < samples) {
            QByteArray data;
            const int count = std::min(rate / 10, samples - samplesSent);
            for (int i = 0; i < count; ++i) {
                const auto sample = qint16(8000 * std::sin(2 * M_PI * 440 * (samplesSent + i) / rate));
                data.append(reinterpret_cast<const char *>(&sample), 2);
            }
            if (!audio.sendAudioBuffer(QAudioBuffer(data, pcm, qint64(samplesSent) * 1000000 / rate))) {
                return;
            }
            samplesSent += count;
        }
        audio.sendAudioBuffer({});
    });
    int framesSent = 0;
    QObject::connect(&video, &QVideoFrameInput::readyToSendVideoFrame, &video, [&] {
        while (framesSent < frames) {
            QImage image(320, 240, QImage::Format_RGB32);
            image.fill(Qt::darkGreen);
            QVideoFrame frame(image);
            frame.setStartTime(framesSent * 100000);
            frame.setEndTime((framesSent + 1) * 100000);
            if (!video.sendVideoFrame(frame)) {
                return;
            }
            ++framesSent;
        }
        video.sendVideoFrame({});
    });
    QString error;
    QObject::connect(&recorder, &QMediaRecorder::errorOccurred, &recorder,
                     [&error](QMediaRecorder::Error, const QString &message) { error = message; });
    recorder.record();
    const bool stopped = QTest::qWaitFor(
        [&] { return !error.isEmpty() || recorder.recorderState() == QMediaRecorder::StoppedState; }, 10000);
    if (!error.isEmpty()) {
        return error;
    }
    return stopped && QFileInfo(path).size() > 0 ? QString() : QStringLiteral("the recorder wrote nothing");
}
#endif

// Every first capture of pattern in a file under packaging/, sorted.
QStringList packagingEntries(const QString &file, const QString &pattern)
{
    QFile source(QStringLiteral(SPEECHER_SOURCE_DIR "/packaging/") + file);
    // Text mode: a Windows checkout ends its lines in CRLF, and a stray CR
    // would read as one more MIME type.
    if (!source.open(QIODevice::ReadOnly | QIODevice::Text)) {
        return {};
    }
    QStringList entries;
    const QString text = QString::fromUtf8(source.readAll());
    for (const QRegularExpressionMatch &match :
         QRegularExpression(pattern, QRegularExpression::MultilineOption).globalMatch(text)) {
        entries << match.captured(1);
    }
    entries.sort();
    return entries;
}

QStringList sorted(QStringList list)
{
    list.sort();
    return list;
}

} // namespace

class FileTranscriptionTests : public TranscriptionSuite {
    Q_OBJECT

private slots:
    void init()
    {
        resetProviders();
    }

    // Gemini hears the words with one service and cleans them up with another.
    void geminiTranscribesThenCleansUp()
    {
        const QString service = QStringLiteral("gemini-ai");
        m_registry->registerSpeechProvider({service, "Gemini"}, [](QObject *parent) {
            return new GeminiSpeechTranscriber(parent);
        });
        m_registry->registerRefinementProvider({service, "Gemini"}, [](QObject *parent) {
            return new GeminiTranscriptRefiner(parent);
        });
        FakeServer server;
        server.route("POST /v1internal:fetchAvailableModels", httpResponse("200 OK", "application/json",
            R"json({"models":{"gemini-4-neon-high":{"displayName":"Gemini Neon (High)"}}})json"));
        server.route("POST /v1alpha/remote:transcribeAudio",
                     httpResponse("200 OK", "application/json", R"({"text":"Heard by Gemini."})"));
        server.route("POST /v1internal:streamGenerateContent?alt=sse", httpResponse("200 OK", "text/event-stream",
            "data: {\"response\":{\"candidates\":[{\"content\":{\"parts\":[{\"text\":\"Cleaned by Neon.\"}]},\"finishReason\":\"STOP\"}]}}\n\n"));
        qputenv("SPEECHER_CLOUD_CODE_URL", server.origin().toUtf8());
        qputenv("SPEECHER_AI_CODE_URL", server.origin().toUtf8());
        const auto restore = qScopeGuard([] {
            qunsetenv("SPEECHER_CLOUD_CODE_URL");
            qunsetenv("SPEECHER_AI_CODE_URL");
        });
        QFile account(m_dir.filePath(QStringLiteral("antigravity-a.json")));
        QVERIFY(account.open(QIODevice::WriteOnly));
        account.write(R"({"type":"antigravity","access_token":"t","project_id":"file-project"})");
        account.close();
        SettingsStore settings;
        QVERIFY(settings.edit([&](AppSettings &draft) {
            draft.accounts.geminiSignIn = SignInMethod::Cliproxy;
            draft.accounts.cliproxyOauthDirConfigured = m_dir.path();
            draft.refinement.services.choice(service).model = QStringLiteral("gemini-4-neon");
            return true;
        }));
        const QString audio = m_dir.filePath(QStringLiteral("gemini.wav"));
        writeWav(audio);
        FileTranscriptionSession session(&settings, m_registry.get());
        QSignalSpy finished(&session, &FileTranscriptionSession::batchFinished);
        RunOverrides options;
        options.cleanupLevel = QStringLiteral("strong_polish");
        QVERIFY(session.start({audio}, options));
        QTRY_COMPARE_WITH_TIMEOUT(finished.count(), 1, 10000);
        const auto results = finished.first().first().value<QList<TranscribeFileResult>>();
        QCOMPARE(results.size(), 1);
        QVERIFY2(!results.first().failed(), qPrintable(results.first().error));
        QVERIFY(refinesTranscripts(session.plan()));
        QCOMPARE(results.first().speechLabel, QStringLiteral("Gemini"));
        QCOMPARE(results.first().refinementLabel, QStringLiteral("Gemini 4 Neon"));
        QCOMPARE(results.first().raw, QStringLiteral("Heard by Gemini."));
        QCOMPARE(results.first().refined, QStringLiteral("Cleaned by Neon."));
        QCOMPARE(server.jsonBody(server.requests.size() - 1)["model"].toString(), QStringLiteral("gemini-4-neon-high"));
    }

    void oneModelForBothJobsAppliesTheWritingProfileDuringSpeech_data()
    {
        QTest::addColumn<QString>("service");
        QTest::addColumn<QString>("model");
        QTest::addColumn<QString>("cleanupModel");
        QTest::addColumn<bool>("onePass");
        QTest::addColumn<bool>("refinerCalled");
        QTest::newRow("astra") << "openai-api" << "gpt-6.3-astra" << "gpt-6.3-astra" << true << false;
        QTest::newRow("verbatim") << "openai-api" << "gpt-6.3-astra" << QString() << false << false;
        QTest::newRow("luna cleanup") << "openai-api" << "gpt-6.3-astra" << "gpt-6-luna" << false << true;
        QTest::newRow("conventional") << "openai-api" << "gpt-transcribe" << "gpt-6.3-astra" << false << true;
        QTest::newRow("gemini model") << "gemini-ai" << "gemini-4-neon-low" << "gemini-4-neon-low" << true << false;
        QTest::newRow("gemini models that differ") << "gemini-ai" << "gemini-4-neon-low" << "gemini-helium" << false << true;
        QTest::newRow("gemini transcription") << "gemini-ai" << QString() << "gemini-helium" << false << true;
    }

    void oneModelForBothJobsAppliesTheWritingProfileDuringSpeech()
    {
        QFETCH(QString, service);
        QFETCH(QString, model);
        QFETCH(QString, cleanupModel);
        QFETCH(bool, onePass);
        QFETCH(bool, refinerCalled);
        m_registry->registerSpeechProvider({service, service}, [this](QObject *parent) {
            return new ScriptedTranscriber(&m_script, parent);
        });
        const QString audio = m_dir.filePath(QStringLiteral("astra.wav"));
        writeWav(audio);
        SettingsStore settings;
        settings.edit([](AppSettings &draft) { draft.history.keeps = HistoryKeep::Text; return true; });
        FileTranscriptionSession session(&settings, m_registry.get());
        FakeAudioInput input;
        FakeMediaController media;
        FakeDelivery delivery;
        DictationSession dictation(&settings, &input, &media, &delivery, m_registry.get());
        RecordingSession recording(&settings, m_registry.get(), {});
        HistoryStore history(QStringLiteral(":memory:"), {});
        SeenApps seenApps(QString{});
        HistoryKeeper keeper(history, seenApps, settings, dictation, session, recording, true);
        QSignalSpy finished(&session, &FileTranscriptionSession::batchFinished);
        RunOverrides options = speechOnly(service);
        options.speech->model = model;
        if (!cleanupModel.isEmpty()) {
            options.refinement = ServiceChoice{service == "gemini-ai" ? service : QStringLiteral("openai"), cleanupModel};
        }
        options.cleanupLevel = QStringLiteral("strong_polish");
        options.tone = QStringLiteral("formal");

        QVERIFY(session.start({audio}, options));
        QTRY_COMPARE_WITH_TIMEOUT(finished.count(), 1, 10000);
        const auto results = finished.first().first().value<QList<TranscribeFileResult>>();
        QCOMPARE(results.size(), 1);
        const auto &result = results.first();
        QVERIFY2(!result.failed(), qPrintable(result.error));
        QCOMPARE(m_script.cleanup.has_value(), onePass);
        QCOMPARE(refinesTranscripts(session.plan()), refinerCalled);
        const auto entries = history.search({.kinds = {HistoryKind::File}});
        QCOMPARE(entries.size(), 1);
        const auto &entry = entries.first().entry;
        QCOMPARE(entry.text, std::optional<QString>(result.refined));
        if (onePass) {
            QCOMPARE(m_script.cleanup->style, QStringLiteral("strong_polish"));
            QCOMPARE(m_script.cleanup->context.tone, QStringLiteral("formal"));
            QVERIFY(!entry.rawText.has_value());
            QCOMPARE(shownTranscript(result, false), QStringLiteral("Cleaned words."));
            QCOMPARE(exportedTranscript(result, TranscriptFormat::Text, true), QStringLiteral("Cleaned words."));
            QCOMPARE(readFile(result.savedPath), QStringLiteral("Cleaned words."));
        } else {
            QVERIFY(result.raw.startsWith(QStringLiteral("heard ")));
            QCOMPARE(entry.rawText, std::optional<QString>(result.raw));
        }
        QCOMPARE(!m_refinedWith.isEmpty(), refinerCalled);
    }

    void decodesStreamsRefinesAndSavesBesideTheInput()
    {
        const QString audio = m_dir.filePath(QStringLiteral("memo.wav"));
        writeWav(audio);
        SettingsStore settings;
        FileTranscriptionSession session(&settings, m_registry.get());
        QSignalSpy finished(&session, &FileTranscriptionSession::batchFinished);
        RunOverrides options = speechOnly();
        options.refinement = ServiceChoice{QStringLiteral("openai")};
        options.cleanupLevel = QStringLiteral("strong_polish");
        options.tone = QStringLiteral("formal");

        QVERIFY(session.start({audio}, options));
        QTRY_COMPARE_WITH_TIMEOUT(finished.count(), 1, 10000);

        // Half a second at 16 kHz mono s16, give or take the resampler's edge.
        QVERIFY(qAbs(m_script.bytes - 16000) <= 8);
        const auto results = finished.first().first().value<QList<TranscribeFileResult>>();
        QCOMPARE(results.size(), 1);
        QVERIFY(results.first().raw.startsWith(QStringLiteral("heard ")));
        QCOMPARE(m_refinedWith, QStringList({QStringLiteral("strong_polish"), QStringLiteral("formal")}));
        QCOMPARE(results.first().refined, QStringLiteral("Heard it."));
        QCOMPARE(results.first().savedPath, m_dir.filePath(QStringLiteral("memo-transcribed.txt")));
        QCOMPARE(readFile(results.first().savedPath), QStringLiteral("Heard it."));
    }

    // The waveform and length come from a first pass over the file, before
    // any progress; the bar then fills to the end before refinement.
    void filesReportTheirPhasesInOrder()
    {
        const QString audio = m_dir.filePath(QStringLiteral("memo.wav"));
        writeWav(audio);
        SettingsStore settings;
        FileTranscriptionSession session(&settings, m_registry.get());
        QStringList seen;
        QVector<float> peaks;
        qint64 durationMs = 0;
        QList<qreal> progress;
        connect(&session, &FileTranscriptionSession::fileStarted, this, [&] { seen << QStringLiteral("started"); });
        connect(&session, &FileTranscriptionSession::fileDecoded, this,
                [&](int, const QVector<float> &levels, qint64 ms) {
                    seen << QStringLiteral("decoded");
                    peaks = levels;
                    durationMs = ms;
                });
        connect(&session, &FileTranscriptionSession::fileProgress, this, [&](int, qreal fraction) {
            if (seen.last() != QStringLiteral("progress")) {
                seen << QStringLiteral("progress");
            }
            progress << fraction;
        });
        connect(&session, &FileTranscriptionSession::fileRefining, this, [&] { seen << QStringLiteral("refining"); });
        connect(&session, &FileTranscriptionSession::fileFinished, this, [&] { seen << QStringLiteral("finished"); });
        connect(&session, &FileTranscriptionSession::batchFinished, this, [&] { seen << QStringLiteral("batch"); });
        RunOverrides options = speechOnly();
        options.refinement = ServiceChoice{QStringLiteral("openai")};
        options.cleanupLevel = QStringLiteral("strong_polish");

        QVERIFY(session.start({audio}, options));
        QTRY_COMPARE_WITH_TIMEOUT(seen.size(), 6, 10000);

        QCOMPARE(seen,
                 QStringList({QStringLiteral("started"), QStringLiteral("decoded"), QStringLiteral("progress"),
                              QStringLiteral("refining"), QStringLiteral("finished"), QStringLiteral("batch")}));
        QVERIFY(qAbs(durationMs - 500) <= 1);
        // The tone's level, 8000 of 32768, across the whole length.
        QCOMPARE(peaks.size(), 240);
        for (qsizetype i = 1; i < peaks.size() - 1; ++i) {
            QVERIFY2(qAbs(peaks.at(i) - 0.244f) < 0.01f, qPrintable(QString::number(i)));
        }
        QVERIFY(std::ranges::is_sorted(progress));
        QCOMPARE(progress.last(), 1.0);
    }

    // A file's audio goes to the stream while the file still decodes, a few
    // seconds ahead of what was sent, rather than once all of it decoded.
    void aLongFileReachesTheProviderWhileItStillDecodes()
    {
        const QString audio = m_dir.filePath(QStringLiteral("talk.wav"));
        writeWav(audio, 12000);
        SettingsStore settings;
        FileTranscriptionSession session(&settings, m_registry.get());
        QSignalSpy finished(&session, &FileTranscriptionSession::batchFinished);
        int sentWhileDecoding = 0;
        m_script.audioSent = [&] {
            const QList<QAudioDecoder *> decoders = session.findChildren<QAudioDecoder *>();
            if (std::ranges::any_of(decoders, &QAudioDecoder::isDecoding)) {
                ++sentWhileDecoding;
            }
        };

        QVERIFY(session.start({audio}, speechOnly()));
        QTRY_COMPARE_WITH_TIMEOUT(finished.count(), 1, 20000);

        QVERIFY(qAbs(m_script.bytes - 12 * 32000) <= 8);
        // Most of the file went out while the decoder still had the rest.
        QVERIFY2(sentWhileDecoding > 60, qPrintable(QString::number(sentWhileDecoding)));
        QVERIFY(finished.first().first().value<QList<TranscribeFileResult>>().first().error.isEmpty());
    }

    // A file gone before its second pass fails there, and starts no
    // provider: the next file reaches its own whole, though it takes a while
    // to prepare.
    void aFileGoneBeforeItStreamsLeavesTheNextWhole()
    {
        const QString gone = m_dir.filePath(QStringLiteral("gone.wav"));
        const QString next = m_dir.filePath(QStringLiteral("next.wav"));
        writeWav(gone);
        writeWav(next, 12000);
        m_script.connects = true;
        SettingsStore settings;
        FileTranscriptionSession session(&settings, m_registry.get());
        QSignalSpy finished(&session, &FileTranscriptionSession::batchFinished);
        bool removed = false;
        connect(&session, &FileTranscriptionSession::fileDecoded, this, [&](int index) {
            if (index == 0) {
                removed = QFile::remove(gone);
            } else {
                m_script.prepareDelayMs = 200;
            }
        });

        QVERIFY(session.start({gone, next}, speechOnly()));
        QTRY_COMPARE_WITH_TIMEOUT(finished.count(), 1, 20000);
        if (!removed) {
            QSKIP("The platform kept the decoded file open");
        }

        const auto results = finished.first().first().value<QList<TranscribeFileResult>>();
        QCOMPARE(results.size(), 2);
        QVERIFY(results.at(0).error.startsWith(QStringLiteral("Could not decode the audio")));
        QVERIFY2(qAbs(results.at(1).raw.mid(6).toLongLong() - 12 * 32000) <= 8, qPrintable(results.at(1).raw));
    }

    void progressEndsOnceAllTheAudioDecodedIsSent_data()
    {
        QTest::addColumn<int>("streamedMs");
        QTest::newRow("second pass decodes less") << 500;
        QTest::newRow("second pass decodes more") << 2000;
    }

    // The bar follows what the second pass decodes when that differs from
    // what the first counted, and reaches the end once, when all of it was
    // sent.
    void progressEndsOnceAllTheAudioDecodedIsSent()
    {
        QFETCH(int, streamedMs);
        const QString audio = m_dir.filePath(QStringLiteral("memo.wav"));
        writeWav(audio, 1000);
        SettingsStore settings;
        FileTranscriptionSession session(&settings, m_registry.get());
        QSignalSpy finished(&session, &FileTranscriptionSession::batchFinished);
        QList<qreal> progress;
        bool replaced = false;
        connect(&session, &FileTranscriptionSession::fileDecoded, this, [&] {
            replaced = QFile::remove(audio);
            writeWav(audio, streamedMs);
        });
        connect(&session, &FileTranscriptionSession::fileProgress, this,
                [&](int, qreal fraction) { progress << fraction; });

        QVERIFY(session.start({audio}, speechOnly()));
        QTRY_COMPARE_WITH_TIMEOUT(finished.count(), 1, 10000);
        if (!replaced) {
            QSKIP("The platform kept the decoded file open");
        }

        const auto results = finished.first().first().value<QList<TranscribeFileResult>>();
        QVERIFY2(qAbs(results.first().raw.mid(6).toLongLong() - streamedMs * 32) <= 8,
                 qPrintable(results.first().raw));
        QCOMPARE(progress.count(1.0), 1);
        QCOMPARE(progress.last(), 1.0);
    }

    // A batch set to None still refines, at Light, when its profile
    // translates, and says so.
    void anExplicitNoneStillTranslates()
    {
        const QString audio = m_dir.filePath(QStringLiteral("memo.wav"));
        writeWav(audio);
        SettingsStore settings;
        AppSettings stored = settings.snapshot();
        stored.refinement.writingProfiles = {{WritingProfile::Other, QStringLiteral("balanced"), QStringLiteral("none"),
                                              {}, QString(), QStringLiteral("Spanish")}};
        settings.applySnapshot(stored);
        FileTranscriptionSession session(&settings, m_registry.get());
        QSignalSpy finished(&session, &FileTranscriptionSession::batchFinished);
        RunOverrides options = speechOnly();
        options.refinement = ServiceChoice{QStringLiteral("openai")};
        options.cleanupLevel = QStringLiteral("none");
        options.writingProfile = WritingProfile::Other;
        QVERIFY(refinesTranscripts(planDictation(settings.snapshot(), Target{}, options)));

        QVERIFY(session.start({audio}, options));
        QTRY_COMPARE_WITH_TIMEOUT(finished.count(), 1, 10000);
        QCOMPARE(m_refinedWith, QStringList({QStringLiteral("light_cleanup"), QStringLiteral("none")}));
        QCOMPARE(finished.first().first().value<QList<TranscribeFileResult>>().first().refined,
                 QStringLiteral("Heard it."));
    }

    void rollsOverAStreamThatEndsMidFile()
    {
        SpeechAttemptPolicy::setStableAttemptMs(0);
        const auto restore = qScopeGuard([] { SpeechAttemptPolicy::setStableAttemptMs(10000); });
        m_script.expireFirstStream = true;
        const QString audio = m_dir.filePath(QStringLiteral("long.wav"));
        writeWav(audio);
        SettingsStore settings;
        FileTranscriptionSession session(&settings, m_registry.get());
        QSignalSpy finished(&session, &FileTranscriptionSession::batchFinished);

        QVERIFY(session.start({audio}, speechOnly()));
        QTRY_COMPARE_WITH_TIMEOUT(finished.count(), 1, 10000);

        const auto results = finished.first().first().value<QList<TranscribeFileResult>>();
        QCOMPARE(m_script.attempts, 2);
        QVERIFY(results.first().raw.startsWith(QStringLiteral("before heard ")));
        QVERIFY(results.first().error.isEmpty());
    }

    // Transcribe asks for timings, and keeps the segments that can be cues,
    // timed from the start of the file: the second attempt's audio starts
    // where the first stream's ended.
    void timesUsableSegmentsFromTheStartOfTheFile()
    {
        SpeechAttemptPolicy::setStableAttemptMs(0);
        const auto restore = qScopeGuard([] { SpeechAttemptPolicy::setStableAttemptMs(10000); });
        m_script.expireFirstStream = true;
        m_script.segments = {{0, 200, QStringLiteral("heard")},
                             {300, 300, QStringLiteral("no length")},
                             {400, 500, QStringLiteral(" ")}};
        const QString audio = m_dir.filePath(QStringLiteral("timed.wav"));
        writeWav(audio);
        SettingsStore settings;
        FileTranscriptionSession session(&settings, m_registry.get());
        QSignalSpy finished(&session, &FileTranscriptionSession::batchFinished);

        QVERIFY(session.start({audio}, speechOnly()));
        QTRY_COMPARE_WITH_TIMEOUT(finished.count(), 1, 10000);

        const auto results = finished.first().first().value<QList<TranscribeFileResult>>();
        QCOMPARE(m_script.timing, TranscriptTiming::Segments);
        // The second stream starts where the first one's audio ended: one
        // chunk, which is short when the provider was ready before the file
        // had decoded that far.
        QVERIFY(m_script.firstStreamBytes > 0);
        const qint64 secondStartMs = m_script.firstStreamBytes * 1000 / 32000;
        QCOMPARE(results.first().segments,
                 QList<TranscriptSegment>({{secondStartMs, secondStartMs + 200, QStringLiteral("heard")}}));
    }

    void aFailedFileDoesNotStopTheBatch()
    {
        const QString broken = m_dir.filePath(QStringLiteral("broken.wav"));
        QFile file(broken);
        QVERIFY(file.open(QIODevice::WriteOnly));
        file.write("not audio at all");
        file.close();
        const QString audio = m_dir.filePath(QStringLiteral("good.wav"));
        writeWav(audio);
        SettingsStore settings;
        FileTranscriptionSession session(&settings, m_registry.get());
        QSignalSpy finished(&session, &FileTranscriptionSession::batchFinished);

        QVERIFY(session.start({broken, audio}, speechOnly()));
        QTRY_COMPARE_WITH_TIMEOUT(finished.count(), 1, 10000);

        const auto results = finished.first().first().value<QList<TranscribeFileResult>>();
        QCOMPARE(results.size(), 2);
        QVERIFY(results.at(0).failed());
        QVERIFY(!results.at(0).error.isEmpty());
        QVERIFY(!results.at(1).failed());
        QCOMPARE(finished.first().at(1).toBool(), false);
    }

    // A cancel while the refiner's sign-in renews before refinement ends the
    // batch once: the renewal's answer never refines or finishes the file.
    void aCancelWhileTheRefinerRenewsEndsTheBatchOnce()
    {
        FakeRefiner *refiner = nullptr;
        m_registry->registerRefinementProvider({QStringLiteral("openai"), QStringLiteral("Fake")},
                                               [&refiner](QObject *parent) {
                                                   refiner = new FakeRefiner(parent);
                                                   refiner->refreshRequired = true;
                                                   refiner->refreshDelayMs = 200;
                                                   refiner->autoComplete = true;
                                                   return refiner;
                                               });
        const QString audio = m_dir.filePath(QStringLiteral("memo.wav"));
        writeWav(audio);
        SettingsStore settings;
        FileTranscriptionSession session(&settings, m_registry.get());
        QSignalSpy fileFinished(&session, &FileTranscriptionSession::fileFinished);
        QSignalSpy finished(&session, &FileTranscriptionSession::batchFinished);
        RunOverrides options = speechOnly();
        options.refinement = ServiceChoice{QStringLiteral("openai")};
        options.cleanupLevel = QStringLiteral("balanced");

        QVERIFY(session.start({audio}, options));
        QTRY_COMPARE_WITH_TIMEOUT(refiner ? refiner->refreshRuns() : 0, 1, 10000);
        session.cancel();
        QTest::qWait(400);

        QCOMPARE(finished.count(), 1);
        QVERIFY(finished.first().at(1).toBool());
        QCOMPARE(fileFinished.count(), 0);
    }

    void numbersASaveThatWouldOverwrite()
    {
        const QString audio = m_dir.filePath(QStringLiteral("talk.mp3.wav"));
        writeWav(audio);
        const QString folder = m_dir.filePath(QStringLiteral("out"));
        QVERIFY(QDir().mkpath(folder));
        for (const QString &taken : {QStringLiteral("talk.mp3-transcribed.txt"),
                                     QStringLiteral("talk.mp3-transcribed (2).txt")}) {
            QFile existing(QDir(folder).filePath(taken));
            QVERIFY(existing.open(QIODevice::WriteOnly));
        }
        SettingsStore settings;
        FileTranscriptionSession session(&settings, m_registry.get());
        QSignalSpy finished(&session, &FileTranscriptionSession::batchFinished);
        RunOverrides options = speechOnly();
        TranscribeOptions saving;
        saving.destination = TranscriptDestination::Folder;
        saving.folder = folder;

        QVERIFY(session.start({audio}, options, saving));
        QTRY_COMPARE_WITH_TIMEOUT(finished.count(), 1, 10000);

        const auto results = finished.first().first().value<QList<TranscribeFileResult>>();
        QCOMPARE(results.first().savedPath,
                 QDir(folder).filePath(QStringLiteral("talk.mp3-transcribed (3).txt")));
        QVERIFY(readFile(results.first().savedPath).startsWith(QStringLiteral("heard ")));
    }

    void cancelSkipsTheRestAndStillFinishes()
    {
        const QString first = m_dir.filePath(QStringLiteral("one.wav"));
        const QString second = m_dir.filePath(QStringLiteral("two.wav"));
        writeWav(first);
        writeWav(second);
        SettingsStore settings;
        FileTranscriptionSession session(&settings, m_registry.get());
        QSignalSpy started(&session, &FileTranscriptionSession::fileStarted);
        QSignalSpy finished(&session, &FileTranscriptionSession::batchFinished);
        QObject::connect(&session, &FileTranscriptionSession::fileProgress, &session,
                         [&session] { session.cancel(); });

        QVERIFY(session.start({first, second}, speechOnly()));
        QTRY_COMPARE_WITH_TIMEOUT(finished.count(), 1, 10000);
        QTest::qWait(200);

        QCOMPARE(started.count(), 1);
        QCOMPARE(finished.count(), 1);
        QCOMPARE(finished.first().at(1).toBool(), true);
        QVERIFY(finished.first().first().value<QList<TranscribeFileResult>>().isEmpty());
        QVERIFY(!session.isRunning());
        QVERIFY(!QFile::exists(m_dir.filePath(QStringLiteral("one-transcribed.txt"))));
    }

    // A failed file lets go of its microphone without a word: a handler of
    // its meter cannot cancel the batch and start another in the middle of
    // that, and the failed file is reported as the batch's own.
    void aFailedFileLetsGoOfItsMicrophoneSilently()
    {
        FakeSpeechTranscriber *codex = nullptr;
        m_registry->registerSpeechProvider({QStringLiteral("codex"), QStringLiteral("ChatGPT Codex")},
                                           [&codex](QObject *parent) {
                                               codex = new FakeSpeechTranscriber(parent);
                                               codex->autoCompleteOnFinish = false;
                                               return codex;
                                           });
        SettingsStore settings;
        settings.edit([](AppSettings &draft) {
            draft.speech.services.order = {QStringLiteral("codex")};
            return true;
        });
        FileTranscriptionSession session(&settings, m_registry.get());
        QSignalSpy finished(&session, &FileTranscriptionSession::batchFinished);
        FakeAudioInput microphone;
        RunOverrides options = speechOnly(QStringLiteral("codex"));
        // Outside the session, which lets go of its own connections first.
        QObject::connect(&microphone, &AudioInput::levelChanged, &microphone, [&](float level) {
            if (level == 0.0f && session.isRunning()) {
                session.cancel();
                session.startListening(&microphone, options);
            }
        });
        QVERIFY(session.startListening(&microphone, options));
        QTRY_VERIFY_WITH_TIMEOUT(codex && codex->startCalls == 1, 5000);

        codex->emitFailure(QStringLiteral("refused"));
        QTRY_COMPARE_WITH_TIMEOUT(finished.count(), 1, 5000);

        QCOMPARE(finished.first().at(1).toBool(), false);
        const QList<TranscribeFileResult> results = finished.first().first().value<QList<TranscribeFileResult>>();
        QCOMPARE(results.size(), 1);
        QVERIFY2(results.first().error.contains(QStringLiteral("refused")), qPrintable(results.first().error));
        QVERIFY(!session.isRunning());
        QVERIFY(!microphone.active);
    }

    // A long file's terms lead the speech request and refinement in the
    // file's order, ahead of a saved term with Priority and uses, as many as
    // each takes, and the batch starts without delay.
    void addedVocabularyLeadsInItsOwnOrder()
    {
        const QString audio = m_dir.filePath(QStringLiteral("memo.wav"));
        writeWav(audio);
        SettingsStore settings;
        VocabularyEntry favourite{QStringLiteral("Speecher")};
        favourite.starred = true;
        favourite.frequency = 5;
        settings.edit([&](AppSettings &draft) { draft.vocabulary = {favourite}; return true; });
        FileTranscriptionSession session(&settings, m_registry.get());
        QSignalSpy finished(&session, &FileTranscriptionSession::batchFinished);
        RunOverrides options = speechOnly();
        options.refinement = ServiceChoice{QStringLiteral("openai")};
        options.cleanupLevel = QStringLiteral("balanced");
        for (int index = 20000; index > 0; --index) {
            options.addedVocabulary.append(QStringLiteral("term%1").arg(index));
        }
        QElapsedTimer elapsed;
        elapsed.start();

        QVERIFY(session.start({audio}, options));
        QTRY_COMPARE_WITH_TIMEOUT(finished.count(), 1, 10000);

        // Gathering the terms used to take half a minute for this many.
        QVERIFY(elapsed.elapsed() < 5000);

        QCOMPARE(m_script.vocabulary, options.addedVocabulary.first(VocabularyLimit::maxKeyterms));
        QCOMPARE(m_refinedVocabulary, options.addedVocabulary.first(VocabularyLimit::maxRefinementTerms));
    }

    // The run's terms and the saved ones are capped together: a saved term
    // too long to follow a longer saved one still goes when the run's term
    // leaves it room.
    void addedVocabularySharesOneCapWithTheSavedTerms()
    {
        const QString audio = m_dir.filePath(QStringLiteral("memo.wav"));
        writeWav(audio);
        const auto words = [](const QString &word, int count) {
            return QStringList(count, word).join(QLatin1Char(' '));
        };
        VocabularyEntry longer{words(QStringLiteral("long"), 300)};
        longer.frequency = 2;
        VocabularyEntry shorter{words(QStringLiteral("short"), 250)};
        shorter.frequency = 1;
        SettingsStore settings;
        settings.edit([&](AppSettings &draft) { draft.vocabulary = {longer, shorter}; return true; });
        FileTranscriptionSession session(&settings, m_registry.get());
        QSignalSpy finished(&session, &FileTranscriptionSession::batchFinished);
        RunOverrides options = speechOnly();
        options.addedVocabulary = {words(QStringLiteral("added"), 201)};

        QVERIFY(session.start({audio}, options));
        QTRY_COMPARE_WITH_TIMEOUT(finished.count(), 1, 10000);

        QCOMPARE(m_script.vocabulary, QStringList({options.addedVocabulary.first(), shorter.term}));
    }

    // Without the saved vocabulary only the run's terms go, and a run's term
    // the saved list limits to another profile, or keeps from the speech
    // service, goes anyway. The saved vocabulary stays as it was.
    void addedVocabularyOverridesTheSavedEntry()
    {
        const QString audio = m_dir.filePath(QStringLiteral("memo.wav"));
        writeWav(audio);
        SettingsStore settings;
        VocabularyEntry elsewhere{QStringLiteral("readSharedChoice")};
        elsewhere.profiles = {WritingProfile::Email};
        elsewhere.keyTerm = false;
        settings.edit([&](AppSettings &draft) {
            draft.vocabulary = {{QStringLiteral("Speecher")}, elsewhere};
            return true;
        });
        const QList<VocabularyEntry> saved = settings.dictationSnapshot().vocabulary;
        RunOverrides options = speechOnly();
        options.refinement = ServiceChoice{QStringLiteral("openai")};
        options.cleanupLevel = QStringLiteral("balanced");
        options.writingProfile = WritingProfile::AiCoding;
        options.addedVocabulary = {QStringLiteral("readSharedChoice")};

        for (const bool applyVocabulary : {true, false}) {
            FileTranscriptionSession session(&settings, m_registry.get());
            QSignalSpy finished(&session, &FileTranscriptionSession::batchFinished);
            options.applyVocabulary = applyVocabulary;
            m_refinedVocabulary.clear();

            QVERIFY(session.start({audio}, options));
            QTRY_COMPARE_WITH_TIMEOUT(finished.count(), 1, 10000);

            const QStringList expected = applyVocabulary
                ? QStringList({QStringLiteral("readSharedChoice"), QStringLiteral("Speecher")})
                : QStringList({QStringLiteral("readSharedChoice")});
            QCOMPARE(m_script.vocabulary, expected);
            QCOMPARE(m_refinedVocabulary, expected);
            QCOMPARE(settings.dictationSnapshot().vocabulary, saved);
        }
    }

    void savingNowhereWritesNothingAndStillDelivers()
    {
        QTemporaryDir dir;
        const QString audio = dir.filePath(QStringLiteral("memo.wav"));
        writeWav(audio);
        SettingsStore settings;
        FileTranscriptionSession session(&settings, m_registry.get());
        QSignalSpy finished(&session, &FileTranscriptionSession::batchFinished);
        RunOverrides options = speechOnly();
        TranscribeOptions saving;
        saving.destination = TranscriptDestination::None;

        QVERIFY(session.start({audio}, options, saving));
        QTRY_COMPARE_WITH_TIMEOUT(finished.count(), 1, 10000);

        const auto results = finished.first().first().value<QList<TranscribeFileResult>>();
        QVERIFY(results.first().refined.startsWith(QStringLiteral("heard ")));
        QVERIFY(results.first().savedPath.isEmpty());
        QCOMPARE(QDir(dir.path()).entryList(QDir::Files), QStringList({QStringLiteral("memo.wav")}));
    }

    // Each video container the pickers offer: its audio track decodes and
    // reaches the speech provider as half a second of 16 kHz audio.
    void decodesTheAudioTrackOfVideoContainers_data()
    {
        QTest::addColumn<QString>("extension");
        QTest::addColumn<QMediaFormat::FileFormat>("container");
        QTest::addColumn<QMediaFormat::AudioCodec>("audioCodec");
        QTest::addColumn<QMediaFormat::VideoCodec>("videoCodec");
        using A = QMediaFormat::AudioCodec;
        using V = QMediaFormat::VideoCodec;
        QTest::newRow("mp4") << QStringLiteral("mp4") << QMediaFormat::MPEG4 << A::AAC << V::MPEG4;
        QTest::newRow("mov") << QStringLiteral("mov") << QMediaFormat::QuickTime << A::AAC << V::MPEG4;
        // FLAC, which FFmpeg encodes itself: on Windows its AAC encoder is
        // Media Foundation's, whose timestamps the Matroska muxer rejects,
        // leaving a clip with a fraction of its audio.
        QTest::newRow("mkv") << QStringLiteral("mkv") << QMediaFormat::Matroska << A::FLAC << V::MPEG4;
        QTest::newRow("webm") << QStringLiteral("webm") << QMediaFormat::WebM << A::Opus << V::AV1;
        QTest::newRow("avi") << QStringLiteral("avi") << QMediaFormat::AVI << A::AC3 << V::MPEG4;
    }

    void decodesTheAudioTrackOfVideoContainers()
    {
        QFETCH(QString, extension);
        QFETCH(QMediaFormat::FileFormat, container);
        QFETCH(QMediaFormat::AudioCodec, audioCodec);
        QFETCH(QMediaFormat::VideoCodec, videoCodec);
        QVERIFY(transcribableExtensions().contains(extension));
#if QT_VERSION < QT_VERSION_CHECK(6, 8, 0)
        Q_UNUSED(container);
        Q_UNUSED(audioCodec);
        Q_UNUSED(videoCodec);
        QSKIP("Writing the clips needs Qt 6.8's recorder inputs");
#else
        // Only a clip this Qt's media backend says it cannot write is skipped;
        // once it says it can, failing to write or read it fails the test.
        QMediaFormat format(container);
        format.setAudioCodec(audioCodec);
        format.setVideoCodec(videoCodec);
        if (!format.isSupported(QMediaFormat::Encode)) {
            QSKIP("This Qt cannot write this clip");
        }
        const QString clip = m_dir.filePath(QStringLiteral("clip.") + extension);
        const QString recordError = recordClip(clip, container, audioCodec, videoCodec);
        QVERIFY2(recordError.isEmpty(), qPrintable(recordError));
        QVERIFY(QMimeDatabase().mimeTypeForFile(clip).name().startsWith(QStringLiteral("video/")));
        QVERIFY(isAudioFile(clip));
        SettingsStore settings;
        FileTranscriptionSession session(&settings, m_registry.get());
        QSignalSpy finished(&session, &FileTranscriptionSession::batchFinished);

        QVERIFY(session.start({clip}, speechOnly()));
        QTRY_COMPARE_WITH_TIMEOUT(finished.count(), 1, 10000);

        const auto results = finished.first().first().value<QList<TranscribeFileResult>>();
        QVERIFY2(!results.first().failed(), qPrintable(results.first().error));
        // Half a second of 16 kHz mono s16 is 16000 bytes; encoders pad the
        // start and end by a frame or two.
        QVERIFY2(m_script.bytes > 14000 && m_script.bytes < 20000, qPrintable(QString::number(m_script.bytes)));
#endif
    }

    // A dropped or opened file need not be one the pickers list: any audio or
    // video gets its try with the decoder. Other files do not.
    void acceptsAnyAudioOrVideoFile_data()
    {
        QTest::addColumn<QString>("name");
        QTest::addColumn<bool>("accepted");
        QTest::newRow("ogv") << QStringLiteral("talk.ogv") << true;
        QTest::newRow("aiff") << QStringLiteral("talk.aiff") << true;
        QTest::newRow("text") << QStringLiteral("talk.txt") << false;
    }

    void acceptsAnyAudioOrVideoFile()
    {
        QFETCH(QString, name);
        QFETCH(bool, accepted);
        QVERIFY(!transcribableExtensions().contains(QFileInfo(name).suffix()));
        // Empty, so the type comes from the name alone.
        QFile file(m_dir.filePath(name));
        QVERIFY(file.open(QIODevice::WriteOnly));
        file.close();
        QCOMPARE(isAudioFile(file.fileName()), accepted);
    }

    // "Open with" offers Speecher for exactly the files its pickers take.
    void packagingRegistersTheTranscribableTypes()
    {
        // The MIME types of those files, with the aliases older
        // shared-mime-info releases and file managers still use.
        const QStringList mimeTypes{
            QStringLiteral("audio/vnd.wave"), QStringLiteral("audio/wav"), QStringLiteral("audio/x-wav"),
            QStringLiteral("audio/mpeg"), QStringLiteral("audio/mp4"), QStringLiteral("audio/x-m4a"),
            QStringLiteral("audio/aac"), QStringLiteral("audio/flac"), QStringLiteral("audio/ogg"),
            QStringLiteral("audio/x-vorbis+ogg"), QStringLiteral("audio/x-opus+ogg"), QStringLiteral("audio/webm"),
            QStringLiteral("video/webm"), QStringLiteral("video/mp4"), QStringLiteral("video/x-m4v"),
            QStringLiteral("video/quicktime"), QStringLiteral("video/x-matroska"), QStringLiteral("video/vnd.avi"),
            QStringLiteral("video/x-msvideo")};
        const QStringList extensions = sorted(transcribableExtensions());
        const QStringList desktop = packagingEntries(QStringLiteral("io.github.firemonster612.speecher.desktop"),
                                                     QStringLiteral("^MimeType=(.*)$"));
        QCOMPARE(desktop.size(), 1);
        QCOMPARE(sorted(desktop.first().split(u';', Qt::SkipEmptyParts)), sorted(mimeTypes));
        QCOMPARE(packagingEntries(QStringLiteral("macos/Info.plist.in"),
                                  QStringLiteral("^\\t\\t\\t\\t<string>(\\w+)</string>$")),
                 extensions);
        QCOMPARE(packagingEntries(QStringLiteral("windows/speecher.iss"),
                                  QStringLiteral("Classes\\\\\\.(\\w+)\\\\OpenWithProgids")),
                 extensions);
        QCOMPARE(packagingEntries(QStringLiteral("windows/speecher.iss"),
                                  QStringLiteral("SupportedTypes\"; ValueType: string; ValueName: \"\\.(\\w+)\"")),
                 extensions);
        // Each extension's type is one the .desktop file registers, under its
        // own name, an alias or a type it inherits: the databases disagree on
        // which name is canonical (the one Qt bundles for macOS and Windows
        // calls .aac audio/x-aac, shared-mime-info calls it audio/aac).
        const QMimeDatabase mimes;
        for (const QString &extension : extensions) {
            const QMimeType type = mimes.mimeTypeForFile(QStringLiteral("x.") + extension, QMimeDatabase::MatchExtension);
            const bool registered = std::any_of(mimeTypes.cbegin(), mimeTypes.cend(), [&](const QString &name) {
                const QMimeType known = mimes.mimeTypeForName(name);
                return known.isValid() && (type == known || type.inherits(known.name()));
            });
            QVERIFY2(registered, qPrintable(extension + QStringLiteral(" is ") + type.name()));
        }
    }
};

SPEECHER_TEST_SUITE(file_transcription, FileTranscriptionTests)

#include "test_file_transcription.moc"
