#include "common/test_prelude.h"
#include "common/audio_input_waits.h"
#include "common/test_doubles.h"

#include <utility>

using namespace speecher::test;

class DictationSessionPauseTests : public QObject {
    Q_OBJECT

private slots:
    // Pause finishes the attempt in flight and keeps its words, including a
    // final that lands after resume; the next attempt opens only once the
    // paused one has finished, gets the audio heard in between, and a final
    // from the paused attempt arriving later still is not counted twice.
    void pauseKeepsTheWordsAndResumesInAFreshAttempt()
    {
        SettingsStore settings;
        settings.raw().clear();
        settings.edit([](AppSettings &draft) { draft.ui.pauseMediaDuringTranscription = true; return true; });
        auto audio = std::make_unique<FakeAudioInput>();
        auto media = std::make_unique<FakeMediaController>();
        auto delivery = std::make_unique<FakeDelivery>();
        ProviderRegistry registry;
        FakeSpeechTranscriber *speech = nullptr;
        registerFakeSpeechProvider(registry, &speech);
        DictationSession session(&settings, audio.get(), media.get(), delivery.get(), &registry);

        session.startListening();
        QTRY_COMPARE_WITH_TIMEOUT(int(session.state()), int(DictationState::Listening), 250);
        speech->emitFinalText(QStringLiteral("first"));
        speech->autoCompleteOnFinish = false;
        const quint64 pausedAttempt = speech->currentAttemptId;

        QVERIFY(pauseAndWait(session));
        QCOMPARE(int(session.state()), int(DictationState::Paused));
        QCOMPARE(speech->stopCalls, 1);
        QVERIFY(!audio->isActive());
        QCOMPARE(media->resumeCalls, 0);

        session.resume();
        QCOMPARE(int(session.state()), int(DictationState::Listening));
        QVERIFY(audio->isActive());
        QCOMPARE(speech->startCalls, 1);
        audio->pushAudio(QByteArrayLiteral("heard in between"));
        speech->emitFinalText(QStringLiteral("second"));
        speech->emitCompletion();
        QCOMPARE(speech->startCalls, 2);
        QVERIFY(speech->currentAttemptId != pausedAttempt);
        QCOMPARE(speech->audioChunks.last(), QByteArrayLiteral("heard in between"));
        emit speech->finalTranscript(pausedAttempt, QStringLiteral("second"));
        speech->emitFinalText(QStringLiteral("third"));
        speech->autoCompleteOnFinish = true;
        session.stopListening();

        QTRY_COMPARE_WITH_TIMEOUT(delivery->calls, 1, 250);
        QCOMPARE(delivery->lastText, QStringLiteral("first second third"));
    }

    // A resume whose attempt fails as it opens is recorded all the same, and
    // the stop delivers the words the pause kept.
    void aResumeFailingAtOnceIsRecordedAllTheSame()
    {
        SettingsStore settings;
        settings.raw().clear();
        FakeAudioInput audio;
        FakeMediaController media;
        FakeDelivery delivery;
        ProviderRegistry registry;
        FakeSpeechTranscriber *speech = nullptr;
        registerFakeSpeechProvider(registry, &speech);
        DictationSession session(&settings, &audio, &media, &delivery, &registry);
        session.startListening();
        QTRY_COMPARE_WITH_TIMEOUT(int(session.state()), int(DictationState::Listening), 250);
        speech->emitFinalText(QStringLiteral("kept"));
        QVERIFY(pauseAndWait(session));
        speech->onStartAttempt = [&] { speech->emitFailure(QStringLiteral("refused")); };
        audio.started = false;

        session.resume();
        QCOMPARE(session.state(), DictationState::Listening);
        QVERIFY(audio.started);
        session.stopListening();

        QTRY_COMPARE_WITH_TIMEOUT(delivery.calls, 1, 250);
        QCOMPARE(delivery.lastText, QStringLiteral("kept"));
    }

    // Stop while paused delivers what was said, once the paused attempt's
    // words are in; the time spent paused is not counted as dictation.
    void stopWhilePausedDeliversTheWordsSoFar()
    {
        SettingsStore settings;
        settings.raw().clear();
        settings.edit([](AppSettings &draft) { draft.history.keeps = HistoryKeep::Text; return true; });
        auto audio = std::make_unique<FakeAudioInput>();
        auto media = std::make_unique<FakeMediaController>();
        auto delivery = std::make_unique<FakeDelivery>();
        ProviderRegistry registry;
        FakeSpeechTranscriber *speech = nullptr;
        registerFakeSpeechProvider(registry, &speech);
        DictationSession session(&settings, audio.get(), media.get(), delivery.get(), &registry);
        QSignalSpy recorded(&session, &DictationSession::dictationFinished);

        constexpr int pausedMs = 200;
        QElapsedTimer sinceStart;
        sinceStart.start();
        session.startListening();
        QTRY_COMPARE_WITH_TIMEOUT(int(session.state()), int(DictationState::Listening), 250);
        speech->emitFinalText(QStringLiteral("before the pause"));
        speech->autoCompleteOnFinish = false;
        QVERIFY(pauseAndWait(session));
        QTest::qWait(pausedMs);
        const qint64 wholeMs = sinceStart.elapsed();
        session.stopListening();
        QCOMPARE(int(session.state()), int(DictationState::Stopping));
        QCOMPARE(delivery->calls, 0);

        speech->emitFinalText(QStringLiteral("and its tail"));
        speech->emitCompletion();
        QTRY_COMPARE_WITH_TIMEOUT(delivery->calls, 1, 250);
        QTRY_COMPARE(delivery->answers, 1);
        QCOMPARE(delivery->lastText, QStringLiteral("before the pause and its tail"));
        QCOMPARE(recorded.count(), 1);
        QVERIFY(recorded.first().first().value<HistoryEntry>().stats.audioMs <= wholeMs - pausedMs);
    }

    // Speech after a resume that comes before the paused attempt has finished
    // waits for it; a stop then gives it an attempt of its own before
    // refining, so none of it is lost.
    void stopAfterResumeKeepsTheWordsHeardSinceTheResume()
    {
        SettingsStore settings;
        settings.raw().clear();
        auto audio = std::make_unique<FakeAudioInput>();
        auto media = std::make_unique<FakeMediaController>();
        auto delivery = std::make_unique<FakeDelivery>();
        ProviderRegistry registry;
        FakeSpeechTranscriber *speech = nullptr;
        registerFakeSpeechProvider(registry, &speech);
        DictationSession session(&settings, audio.get(), media.get(), delivery.get(), &registry);

        session.startListening();
        QTRY_COMPARE_WITH_TIMEOUT(int(session.state()), int(DictationState::Listening), 250);
        speech->emitFinalText(QStringLiteral("before"));
        speech->autoCompleteOnFinish = false;
        QVERIFY(pauseAndWait(session));
        session.resume();
        audio->pushAudio(QByteArrayLiteral("after"));
        session.stopListening();
        QCOMPARE(speech->stopCalls, 1);
        QTRY_VERIFY(!audio->isActive());

        speech->emitCompletion();
        QCOMPARE(speech->startCalls, 2);
        QCOMPARE(speech->audioChunks.last(), QByteArrayLiteral("after"));
        QCOMPARE(delivery->calls, 0);
        speech->emitFinalText(QStringLiteral("after"));
        speech->emitCompletion();

        QTRY_COMPARE_WITH_TIMEOUT(delivery->calls, 1, 250);
        QCOMPARE(delivery->lastText, QStringLiteral("before after"));
    }

    // The paused attempt can finish inside the stop's post-roll, with more
    // post-roll after it: all of it reaches one last attempt, finished once.
    void aPausedAttemptEndingInsideTheStopKeepsThePostRoll()
    {
        SettingsStore settings;
        settings.raw().clear();
        auto audio = std::make_unique<FakeAudioInput>();
        auto media = std::make_unique<FakeMediaController>();
        auto delivery = std::make_unique<FakeDelivery>();
        ProviderRegistry registry;
        FakeSpeechTranscriber *speech = nullptr;
        registerFakeSpeechProvider(registry, &speech);
        DictationSession session(&settings, audio.get(), media.get(), delivery.get(), &registry);

        session.startListening();
        QTRY_COMPARE_WITH_TIMEOUT(int(session.state()), int(DictationState::Listening), 250);
        speech->emitFinalText(QStringLiteral("before"));
        speech->autoCompleteOnFinish = false;
        QVERIFY(pauseAndWait(session));
        session.resume();
        audio->pushAudio(QByteArrayLiteral("a"));
        bool stopped = false;
        audio->onStop = [&] {
            if (std::exchange(stopped, true)) {
                return;
            }
            speech->emitCompletion();
            audio->pushAudio(QByteArrayLiteral("b"));
        };
        session.stopListening();
        QTRY_VERIFY(!audio->isActive());

        QCOMPARE(speech->startCalls, 2);
        QCOMPARE(speech->audioChunks, (QList<QByteArray>{QByteArrayLiteral("a"), QByteArrayLiteral("b")}));
        QCOMPARE(speech->stopCalls, 2);
        speech->emitFinalText(QStringLiteral("after"));
        speech->emitCompletion();
        QTRY_COMPARE_WITH_TIMEOUT(delivery->calls, 1, 250);
        QCOMPARE(delivery->lastText, QStringLiteral("before after"));
    }

    // Every pause button calls togglePause: it pauses a listening session and
    // resumes a paused one.
    void togglePausePausesAndResumes()
    {
        SettingsStore settings;
        settings.raw().clear();
        auto audio = std::make_unique<FakeAudioInput>();
        auto media = std::make_unique<FakeMediaController>();
        auto delivery = std::make_unique<FakeDelivery>();
        ProviderRegistry registry;
        FakeSpeechTranscriber *speech = nullptr;
        registerFakeSpeechProvider(registry, &speech);
        DictationSession session(&settings, audio.get(), media.get(), delivery.get(), &registry);

        session.startListening();
        QTRY_COMPARE_WITH_TIMEOUT(int(session.state()), int(DictationState::Listening), 250);
        session.togglePause();
        QTRY_COMPARE(int(session.state()), int(DictationState::Paused));
        QVERIFY(!audio->isActive());
        session.togglePause();
        QCOMPARE(int(session.state()), int(DictationState::Listening));
        QVERIFY(audio->isActive());
        session.cancel();
    }

    // A paused attempt whose stream fails before it finishes is heard again
    // from its start, in place of what it had sent.
    void aPausedAttemptThatFailsIsHeardAgain()
    {
        SettingsStore settings;
        settings.raw().clear();
        // One refinement service, which this registry lacks, as before
        // Quick cleanup joined the default order.
        settings.edit([](AppSettings &draft) {
            draft.refinement.services.order = {QStringLiteral("openai")};
            return true;
        });
        auto audio = std::make_unique<FakeAudioInput>();
        auto media = std::make_unique<FakeMediaController>();
        auto delivery = std::make_unique<FakeDelivery>();
        ProviderRegistry registry;
        FakeSpeechTranscriber *speech = nullptr;
        registerFakeSpeechProvider(registry, &speech);
        DictationSession session(&settings, audio.get(), media.get(), delivery.get(), &registry);
        QSignalSpy message(&session, &DictationSession::popupMessageRequested);

        session.startListening();
        QTRY_COMPARE_WITH_TIMEOUT(int(session.state()), int(DictationState::Listening), 250);
        audio->pushAudio(QByteArrayLiteral("said"));
        speech->emitFinalText(QStringLiteral("some"));
        speech->autoCompleteOnFinish = false;
        QVERIFY(pauseAndWait(session));
        speech->autoCompleteOnFinish = true;
        speech->onFinishInput = [speech] { speech->emitFinalText(QStringLiteral("all of it")); };
        speech->emitFailure(QStringLiteral("stream closed"), true, SpeechPhase::Streaming);
        QCOMPARE(speech->audioChunks, QList<QByteArray>(2, QByteArrayLiteral("said")));
        session.stopListening();

        QTRY_COMPARE_WITH_TIMEOUT(message.count(), 1, 250);
        QCOMPARE(delivery->lastText, QStringLiteral("all of it"));
        QCOMPARE(message.first().at(0).toString(), QStringLiteral("Used raw transcript • Sent to the app"));
    }
};

SPEECHER_TEST_SUITE(dictation_session_pause, DictationSessionPauseTests)

#include "test_dictation_session_pause.moc"
