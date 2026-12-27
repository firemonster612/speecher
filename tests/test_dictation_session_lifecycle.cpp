#include "common/test_prelude.h"
#include "common/apps_fixtures.h"
#include "common/audio_input_waits.h"
#include "common/test_doubles.h"

#include <QScopeGuard>

using namespace speecher::test;

class DictationSessionLifecycleTests : public QObject {
    Q_OBJECT

private slots:
    void dictationSessionDeliversRawTranscript()
    {
        SettingsStore settings;
        settings.raw().clear();
        settings.edit([](AppSettings &draft) {
            draft.ui.previewWords = 7;
            draft.ui.pauseMediaDuringTranscription = true;
            draft.refinement.enabled = false;
            return true;
        });
        settings.edit([](AppSettings &draft) { draft.vocabulary = {{QStringLiteral("Speecher")}}; return true; });

        auto audio = std::make_unique<FakeAudioInput>();
        auto media = std::make_unique<FakeMediaController>();
        auto delivery = std::make_unique<FakeDelivery>();
        ProviderRegistry registry;
        FakeSpeechTranscriber *speech = nullptr;
        registerFakeSpeechProvider(registry, &speech);
        DictationSession session(&settings, audio.get(), media.get(), delivery.get(), &registry);
        QSignalSpy previewDisplay(&session, &DictationSession::previewDisplayChanged);

        session.startListening();
        QCOMPARE(int(session.state()), int(DictationState::Starting));
        QTRY_COMPARE_WITH_TIMEOUT(int(session.state()), int(DictationState::Listening), 250);
        QVERIFY(audio->started);
        QCOMPARE(media->pauseCalls, 1);
        QCOMPARE(speech->prepareCalls, 1);
        QCOMPARE(speech->startCalls, 1);
        QCOMPARE(speech->lastVocabulary, QStringList{QStringLiteral("Speecher")});

        audio->pushAudio(QByteArrayLiteral("pcm"));
        QCOMPARE(speech->audioChunks.size(), 1);
        speech->emitFinalText(QStringLiteral("one two three four five six seven eight nine"));
        QCOMPARE(previewDisplay.last().first().toString(),
                 QStringLiteral("three four five six seven eight nine"));
        // A save mid-dictation changes the next preview.
        settings.edit([](AppSettings &draft) { draft.ui.previewWords = 3; return true; });
        speech->emitPartialText(QStringLiteral("ten"));
        QCOMPARE(previewDisplay.last().first().toString(), QStringLiteral("eight nine ten"));
        speech->emitPartialText(QString());
        session.stopListening();

        QTRY_COMPARE_WITH_TIMEOUT(delivery->calls, 1, 1000);
        QCOMPARE(delivery->lastText, QStringLiteral("one two three four five six seven eight nine"));
        QCOMPARE(delivery->lastSettings.steps, DeliverySteps{});
        QCOMPARE(media->resumeCalls, 1);
        QTRY_COMPARE_WITH_TIMEOUT(int(session.state()), int(DictationState::Idle), 1800);
    }

    // Muffle other audio holds from the start of a dictation until it ends,
    // delivered or cancelled, and only while it is chosen.
    void otherAudioIsMuffledWhileDictating()
    {
        for (const bool chosen : {true, false}) {
            SettingsStore settings;
            settings.raw().clear();
            settings.edit([chosen](AppSettings &draft) {
                draft.ui.pauseMediaDuringTranscription = false;
                draft.ui.muffleAudioDuringTranscription = chosen;
                draft.refinement.enabled = false;
                return true;
            });
            auto audio = std::make_unique<FakeAudioInput>();
            auto media = std::make_unique<FakeMediaController>();
            auto delivery = std::make_unique<FakeDelivery>();
            FakeAudioMuffler muffler;
            ProviderRegistry registry;
            FakeSpeechTranscriber *speech = nullptr;
            registerFakeSpeechProvider(registry, &speech);
            DictationSession session(&settings, audio.get(), media.get(), delivery.get(), &registry);
            session.setAudioMuffler(&muffler);

            // Not while the microphone opens: moving other apps' audio can
            // hold the sound server up, and the microphone with it.
            bool muffledWhileOpening = false;
            audio->onStart = [&] { muffledWhileOpening = muffledWhileOpening || muffler.muffled; };
            session.startListening();
            QTRY_COMPARE_WITH_TIMEOUT(int(session.state()), int(DictationState::Listening), 250);
            QCOMPARE(muffler.muffled, chosen);
            QVERIFY(!muffledWhileOpening);
            QCOMPARE(media->pauseCalls, 0);
            speech->emitFinalText(QStringLiteral("hello"));
            session.stopListening();
            QTRY_COMPARE_WITH_TIMEOUT(delivery->calls, 1, 1000);
            QVERIFY(!muffler.muffled);
            QTRY_COMPARE_WITH_TIMEOUT(int(session.state()), int(DictationState::Idle), 1800);

            session.startListening();
            QTRY_COMPARE_WITH_TIMEOUT(int(session.state()), int(DictationState::Listening), 250);
            QCOMPARE(muffler.muffled, chosen);
            session.cancel();
            QVERIFY(!muffler.muffled);
            QCOMPARE(muffler.muffleCalls, chosen ? 2 : 0);
        }
    }

    void dictationSessionOutlivesItsProviderRegistry()
    {
        // The controller's registry is created before the session and destroyed
        // before it. After a dictation the session holds the registry's
        // transcriber; its destructor must not call into the freed object.
        SettingsStore settings;
        settings.raw().clear();
        settings.edit([](AppSettings &draft) { draft.refinement.services.order = {QStringLiteral("openai")}; return true; });
        auto audio = std::make_unique<FakeAudioInput>();
        auto media = std::make_unique<FakeMediaController>();
        auto delivery = std::make_unique<FakeDelivery>();
        auto *registry = new ProviderRegistry;
        FakeSpeechTranscriber *speech = nullptr;
        FakeRefiner *refiner = nullptr;
        registerFakeSpeechProvider(*registry, &speech);
        registerFakeRefiner(*registry, &refiner);
        auto *session = new DictationSession(&settings, audio.get(), media.get(), delivery.get(), registry);
        session->startListening();
        QTRY_COMPARE_WITH_TIMEOUT(int(session->state()), int(DictationState::Listening), 250);
        QVERIFY(speech);
        speech->emitFinalText(QStringLiteral("hello"));
        session->stopListening();
        QTRY_VERIFY_WITH_TIMEOUT(refiner && refiner->refineCalls == 1, 1000);
        refiner->emitCompletedText(QStringLiteral("hello"));
        QTRY_COMPARE_WITH_TIMEOUT(int(session->state()), int(DictationState::Idle), 1800);

        // Passing means surviving: the owner of *speech and *refiner goes away
        // first, as in the controller, and the session's destructor must not
        // touch either dead object.
        delete registry;
        delete session;
    }

    void dictationSessionForwardsAudioDuringStartAndStop()
    {
        SettingsStore settings;
        settings.raw().clear();
        settings.edit([](AppSettings &draft) { draft.refinement.enabled = false; return true; });

        auto audio = std::make_unique<FakeAudioInput>();
        auto media = std::make_unique<FakeMediaController>();
        auto delivery = std::make_unique<FakeDelivery>();
        ProviderRegistry registry;
        FakeSpeechTranscriber *speech = nullptr;
        registerFakeSpeechProvider(registry, &speech);
        DictationSession session(&settings, audio.get(), media.get(), delivery.get(), &registry);
        audio->onStart = [&] { audio->pushAudio(QByteArrayLiteral("pre-roll")); };
        audio->onStop = [&] { audio->pushAudio(QByteArrayLiteral("post-roll")); };

        session.startListening();
        QTRY_COMPARE_WITH_TIMEOUT(int(session.state()), int(DictationState::Listening), 250);
        speech->emitFinalText(QStringLiteral("captured"));
        session.stopListening();

        QTRY_COMPARE(speech->audioChunks,
                     QList<QByteArray>({QByteArrayLiteral("pre-roll"), QByteArrayLiteral("post-roll")}));
    }

    void dictationSessionDoesNotResumeAfterCancellationInsideAudioStart()
    {
        SettingsStore settings;
        settings.raw().clear();
        settings.edit([](AppSettings &draft) { draft.refinement.enabled = false; return true; });

        auto audio = std::make_unique<FakeAudioInput>();
        auto media = std::make_unique<FakeMediaController>();
        auto delivery = std::make_unique<FakeDelivery>();
        ProviderRegistry registry;
        FakeSpeechTranscriber *speech = nullptr;
        registerFakeSpeechProvider(registry, &speech);
        DictationSession session(&settings, audio.get(), media.get(), delivery.get(), &registry);
        audio->onStart = [&] {
            session.stopListening();
            audio->startResult = false;
        };

        session.startListening();
        QTRY_COMPARE_WITH_TIMEOUT(int(session.state()), int(DictationState::Idle), 250);

        QVERIFY(!audio->isActive());
        QCOMPARE(speech->cancelledAttempts, QList<quint64>({speech->currentAttemptId}));
    }

    void dictationSessionToggleAndPushToTalkCommandsAreIdempotent()
    {
        SettingsStore settings;
        settings.raw().clear();
        settings.edit([](AppSettings &draft) {
            draft.refinement.enabled = false;
            draft.output.format = OutputFormat::PlainText;
            return true;
        });

        auto audio = std::make_unique<FakeAudioInput>();
        auto media = std::make_unique<FakeMediaController>();
        auto delivery = std::make_unique<FakeDelivery>();
        ProviderRegistry registry;
        FakeSpeechTranscriber *speech = nullptr;
        registerFakeSpeechProvider(registry, &speech);
        DictationSession session(&settings, audio.get(), media.get(), delivery.get(), &registry);

        session.toggleWith({.outputFormat = OutputFormat::Html});
        QCOMPARE(int(session.state()), int(DictationState::Starting));
        QTRY_COMPARE_WITH_TIMEOUT(int(session.state()), int(DictationState::Listening), 250);
        QCOMPARE(speech->startCalls, 1);

        session.startListening();
        QCOMPARE(int(session.state()), int(DictationState::Listening));
        QCOMPARE(speech->startCalls, 1);

        speech->emitFinalText(QStringLiteral("toggle result"));
        session.toggle();
        QTRY_COMPARE_WITH_TIMEOUT(delivery->calls, 1, 250);
        QCOMPARE(delivery->lastSettings.format, OutputFormat::Html);
        QVERIFY(delivery->lastContent.html);
        QCOMPARE(settings.dictationSnapshot().output.format, OutputFormat::PlainText);

        session.stopListening();
        QCOMPARE(delivery->calls, 1);
        QTRY_COMPARE_WITH_TIMEOUT(int(session.state()), int(DictationState::Idle), 1800);

        session.stopListening();
        QCOMPARE(int(session.state()), int(DictationState::Idle));
    }

    void dictationSessionCancelsDeferredStartupOnFastRestart()
    {
        SettingsStore settings;
        settings.raw().clear();
        settings.edit([](AppSettings &draft) {
            draft.ui.pauseMediaDuringTranscription = true;
            draft.refinement.enabled = false;
            return true;
        });

        auto audio = std::make_unique<FakeAudioInput>();
        auto media = std::make_unique<FakeMediaController>();
        auto target = std::make_unique<FakeTargetProvider>();
        auto delivery = std::make_unique<FakeDelivery>();
        ProviderRegistry registry;
        FakeSpeechTranscriber *speech = nullptr;
        registerFakeSpeechProvider(registry, &speech);
        DictationSession session(&settings,
                                 audio.get(),
                                 media.get(),
                                 target.get(),
                                 delivery.get(),
                                 &registry);

        session.startListening();
        QCOMPARE(int(session.state()), int(DictationState::Starting));
        QCOMPARE(target->captureCalls, 0);
        session.stopListening();
        QCOMPARE(int(session.state()), int(DictationState::Idle));

        session.startListening();
        QCOMPARE(int(session.state()), int(DictationState::Starting));
        QTRY_COMPARE_WITH_TIMEOUT(int(session.state()), int(DictationState::Listening), 250);
        QCOMPARE(target->captureCalls, 1);
        QCOMPARE(media->pauseCalls, 1);
        QCOMPARE(speech->startCalls, 1);
    }

    void stopDuringTargetCaptureEndsTheStart()
    {
        // KWin's active-window query waits in a nested event loop, where a
        // push-to-talk release stops the session the target is captured for.
        // Neither capture nor startup may read the session settings the stop
        // dropped.
        SettingsStore settings;
        settings.raw().clear();
        settings.edit([](AppSettings &draft) {
            draft.ui.pauseMediaDuringTranscription = true;
            draft.refinement.enabled = false;
            return true;
        });

        auto audio = std::make_unique<FakeAudioInput>();
        auto media = std::make_unique<FakeMediaController>();
        auto target = std::make_unique<FakeTargetProvider>();
        auto delivery = std::make_unique<FakeDelivery>();
        ProviderRegistry registry;
        FakeSpeechTranscriber *speech = nullptr;
        registerFakeSpeechProvider(registry, &speech);
        DictationSession session(&settings, audio.get(), media.get(), target.get(), delivery.get(), &registry);
        target->onCapture = [&session] { session.stopListening(); };

        session.startListening();
        QTRY_COMPARE_WITH_TIMEOUT(target->captureCalls, 1, 250);
        QCOMPARE(int(session.state()), int(DictationState::Idle));
        QVERIFY(!speech);
        QCOMPARE(media->pauseCalls, 0);
        QVERIFY(!audio->started);
    }

    void dictationSessionWaitsForProviderCompletion()
    {
        SettingsStore settings;
        settings.raw().clear();
        settings.edit([](AppSettings &draft) { draft.refinement.enabled = false; return true; });

        auto audio = std::make_unique<FakeAudioInput>();
        auto media = std::make_unique<FakeMediaController>();
        auto delivery = std::make_unique<FakeDelivery>();
        ProviderRegistry registry;
        FakeSpeechTranscriber *speech = nullptr;
        registerFakeSpeechProvider(registry, &speech);
        DictationSession session(&settings, audio.get(), media.get(), delivery.get(), &registry);

        session.startListening();
        QTRY_COMPARE_WITH_TIMEOUT(int(session.state()), int(DictationState::Listening), 250);
        speech->autoCompleteOnFinish = false;
        speech->emitFinalText(QStringLiteral("hello"));
        session.stopListening();

        QCOMPARE(int(session.state()), int(DictationState::Stopping));
        QCOMPARE(delivery->calls, 0);

        speech->emitFinalText(QStringLiteral("world"));
        QCOMPARE(delivery->calls, 0);
        speech->emitCompletion();

        QTRY_COMPARE_WITH_TIMEOUT(delivery->calls, 1, 250);
        QCOMPARE(delivery->lastText, QStringLiteral("hello world"));
    }

    void attemptTranscriptReplacesOnlyTextFromTheCurrentAttempt()
    {
        SettingsStore settings;
        settings.raw().clear();
        settings.edit([](AppSettings &draft) { draft.refinement.enabled = false; return true; });

        auto audio = std::make_unique<FakeAudioInput>();
        auto media = std::make_unique<FakeMediaController>();
        auto delivery = std::make_unique<FakeDelivery>();
        ProviderRegistry registry;
        FakeSpeechTranscriber *speech = nullptr;
        registerFakeSpeechProvider(registry, &speech);
        DictationSession session(&settings, audio.get(), media.get(), delivery.get(), &registry);

        session.startListening();
        QTRY_COMPARE_WITH_TIMEOUT(int(session.state()), int(DictationState::Listening), 250);
        speech->emitFinalText(QStringLiteral("sentence a"));
        // A mid-dictation stream drop reconnects on a fresh attempt; the
        // accuracy pass of that attempt covers only the audio that follows.
        speech->emitFailure(QStringLiteral("stream closed"), true, SpeechPhase::Streaming);
        QTRY_COMPARE_WITH_TIMEOUT(speech->startCalls, 2, 250);
        speech->emitFinalText(QStringLiteral("sentence bee"));

        speech->autoCompleteOnFinish = false;
        session.stopListening();
        speech->emitAttemptText(QStringLiteral("sentence b"));
        speech->emitCompletion();

        QTRY_COMPARE_WITH_TIMEOUT(delivery->calls, 1, 250);
        QCOMPARE(delivery->lastText, QStringLiteral("sentence a sentence b"));
    }

    void dictationSessionCapturesTargetAtStart()
    {
        SettingsStore settings;
        settings.raw().clear();
        settings.edit([](AppSettings &draft) { draft.refinement.enabled = false; return true; });
        // The person's own rule outranks Kate's built-in Code editor match.
        settings.edit([](AppSettings &draft) {
            draft.apps.apps = {textApp(QStringLiteral("org.kde.kate"), AppCategory::Terminal)};
            return true;
        });

        auto audio = std::make_unique<FakeAudioInput>();
        auto media = std::make_unique<FakeMediaController>();
        auto targetProvider = std::make_unique<FakeTargetProvider>();
        targetProvider->target.applicationId = QStringLiteral("org.kde.kate");
        targetProvider->target.caretOffset = 42;
        auto delivery = std::make_unique<FakeDelivery>();
        ProviderRegistry registry;
        FakeSpeechTranscriber *speech = nullptr;
        registerFakeSpeechProvider(registry, &speech);
        DictationSession session(
            &settings,
            audio.get(),
            media.get(),
            targetProvider.get(),
            delivery.get(),
            &registry);

        session.startListening();
        QCOMPARE(int(session.state()), int(DictationState::Starting));
        QCOMPARE(targetProvider->captureCalls, 0);
        QTRY_COMPARE_WITH_TIMEOUT(targetProvider->captureCalls, 1, 250);
        QTRY_COMPARE(int(session.state()), int(DictationState::Listening));
        speech->emitFinalText(QStringLiteral("hello"));
        session.stopListening();

        QTRY_COMPARE_WITH_TIMEOUT(delivery->calls, 1, 250);
        QCOMPARE(delivery->lastTarget.applicationId, QStringLiteral("org.kde.kate"));
        QCOMPARE(delivery->lastTarget.caretOffset, 42);
        QCOMPARE(delivery->lastTarget.category, AppCategory::Terminal);
    }

    void startupWaitsForATargetCapturedLater_data()
    {
        QTest::addColumn<bool>("stoppedMeanwhile");
        QTest::newRow("the answer comes") << false;
        QTest::newRow("a stop comes first") << true;
    }

    // A provider asking the compositor answers the capture later. The start
    // waits for it: speech and the microphone start only once the Target is
    // known, and a stop meanwhile ends the start, the late answer with it.
    void startupWaitsForATargetCapturedLater()
    {
        QFETCH(bool, stoppedMeanwhile);
        SettingsStore settings;
        settings.raw().clear();
        settings.edit([](AppSettings &draft) { draft.refinement.enabled = false; return true; });
        FakeAudioInput audio;
        FakeMediaController media;
        FakeTargetProvider targetProvider;
        targetProvider.target.applicationId = QStringLiteral("org.kde.konsole");
        targetProvider.holdsCapture = true;
        FakeDelivery delivery;
        ProviderRegistry registry;
        FakeSpeechTranscriber *speech = nullptr;
        registerFakeSpeechProvider(registry, &speech);
        DictationSession session(&settings, &audio, &media, &targetProvider, &delivery, &registry);

        session.startListening();
        QTRY_COMPARE_WITH_TIMEOUT(targetProvider.captureCalls, 1, 250);
        QTest::qWait(20);
        QCOMPARE(int(session.state()), int(DictationState::Starting));
        QVERIFY(!speech || speech->startCalls == 0);
        QVERIFY(!audio.started);
        if (stoppedMeanwhile) {
            session.stopListening();
            QCOMPARE(int(session.state()), int(DictationState::Idle));
        }

        targetProvider.answerCapture();
        if (stoppedMeanwhile) {
            QTest::qWait(20);
            QCOMPARE(int(session.state()), int(DictationState::Idle));
            QVERIFY(!speech || speech->startCalls == 0);
            QVERIFY(!audio.started);
            return;
        }
        QTRY_COMPARE(int(session.state()), int(DictationState::Listening));
        speech->emitFinalText(QStringLiteral("hello"));
        session.stopListening();
        QTRY_COMPARE_WITH_TIMEOUT(delivery.calls, 1, 250);
        QCOMPARE(delivery.lastTarget.applicationId, QStringLiteral("org.kde.konsole"));
    }

    // The saved language is one Claude Voice lacks: once the target settles
    // which service runs, the popup says so and offers the Dictation page,
    // and nothing reaches the service. --language replaces it for one session.
    void aSpokenLanguageTheServiceLacksStopsTheDictation()
    {
        SettingsStore settings;
        settings.raw().clear();
        settings.edit([](AppSettings &draft) {
            draft.refinement.enabled = false;
            draft.speech.services.order = {QStringLiteral("claude")};
            draft.speech.language = QStringLiteral("cy");
            return true;
        });
        auto audio = std::make_unique<FakeAudioInput>();
        auto media = std::make_unique<FakeMediaController>();
        auto delivery = std::make_unique<FakeDelivery>();
        ProviderRegistry registry;
        FakeSpeechTranscriber *speech = nullptr;
        registerFakeSpeechProvider(registry, &speech, QStringLiteral("claude"));
        DictationSession session(&settings, audio.get(), media.get(), delivery.get(), &registry);
        QSignalSpy message(&session, &DictationSession::popupErrorRequested);

        session.startListening();
        QTRY_COMPARE(int(session.state()), int(DictationState::Error));
        QCOMPARE(message.count(), 1);
        QCOMPARE(message.first().first().toString(),
                 QStringLiteral("Fake Speech can't listen for Welsh. Choose another Spoken Language."));
        QCOMPARE(message.first().at(1).value<PopupErrorAction>().pageId, QStringLiteral("models"));
        QCOMPARE(speech->startCalls, 0);

        session.stopListening();
        session.startListeningWith({.spokenLanguage = QStringLiteral("de")});
        QTRY_COMPARE_WITH_TIMEOUT(int(session.state()), int(DictationState::Listening), 250);
        QCOMPARE(speech->lastLanguage, QStringLiteral("de"));
        QCOMPARE(settings.dictationSnapshot().speech.language, QStringLiteral("cy"));
        settings.raw().clear();
    }

    void dictationSessionDefersTargetCaptureUntilPopupCanPaint()
    {
        SettingsStore settings;
        settings.raw().clear();
        settings.edit([](AppSettings &draft) { draft.refinement.enabled = false; return true; });

        auto audio = std::make_unique<FakeAudioInput>();
        auto media = std::make_unique<FakeMediaController>();
        auto targetProvider = std::make_unique<FakeTargetProvider>();
        auto delivery = std::make_unique<FakeDelivery>();
        ProviderRegistry registry;
        FakeSpeechTranscriber *speech = nullptr;
        registerFakeSpeechProvider(registry, &speech);
        DictationSession session(
            &settings,
            audio.get(),
            media.get(),
            targetProvider.get(),
            delivery.get(),
            &registry);
        QSignalSpy shown(&session, &DictationSession::popupShowRequested);

        // The startup fallback proceeds without the popup after a delay; a
        // slow runner can pass that delay inside processEvents(), so hold it
        // off for this test and restore the default afterwards.
        DictationSession::setPopupPaintFallbackMs(60000);
        const auto restoreFallback = qScopeGuard([] { DictationSession::setPopupPaintFallbackMs(50); });

        session.startListening();
        QCOMPARE(int(session.state()), int(DictationState::Starting));
        QCOMPARE(shown.count(), 1);
        QCoreApplication::processEvents();
        QCOMPARE(targetProvider->captureCalls, 0);
        const quint64 generation = shown.first().first().toULongLong();
        session.popupPresented(generation + 1);
        QCoreApplication::processEvents();
        QCOMPARE(targetProvider->captureCalls, 0);
        session.popupPresented(generation);
        QTRY_COMPARE_WITH_TIMEOUT(targetProvider->captureCalls, 1, 250);
        QTRY_COMPARE(int(session.state()), int(DictationState::Listening));
    }

    void dictationSessionCapturesOptionalScreenshotOnlyForRefinement()
    {
        SettingsStore settings;
        settings.raw().clear();
        settings.edit([](AppSettings &draft) { draft.refinement.services.order = {QStringLiteral("openai")}; return true; });

        auto audio = std::make_unique<FakeAudioInput>();
        auto media = std::make_unique<FakeMediaController>();
        auto targetProvider = std::make_unique<FakeTargetProvider>();
        auto screenshots = std::make_unique<FakeScreenshotContextProvider>();
        auto delivery = std::make_unique<FakeDelivery>();
        ProviderRegistry registry;
        FakeSpeechTranscriber *speech = nullptr;
        FakeRefiner *refiner = nullptr;
        registerFakeSpeechProvider(registry, &speech);
        registerFakeRefiner(registry, &refiner);
        DictationSession session(
            &settings,
            audio.get(),
            media.get(),
            targetProvider.get(),
            delivery.get(),
            &registry);
        session.setScreenshotContextProvider(screenshots.get());

        session.startListening();
        QTRY_COMPARE_WITH_TIMEOUT(int(session.state()), int(DictationState::Listening), 250);
        QCOMPARE(screenshots->captureCalls, 0);
        speech->emitFinalText(QStringLiteral("first"));
        session.stopListening();
        QTRY_COMPARE_WITH_TIMEOUT(refiner->refineCalls, 1, 250);
        QVERIFY(!refiner->lastContext.hasScreenshot());
        refiner->emitCompletedText(QStringLiteral("first"));
        QTRY_COMPARE_WITH_TIMEOUT(delivery->calls, 1, 250);
        QTRY_COMPARE_WITH_TIMEOUT(int(session.state()), int(DictationState::Idle), 1800);

        settings.edit([](AppSettings &draft) { draft.refinement.includeScreenshotContext = true; return true; });
        session.startListening();
        QTRY_COMPARE_WITH_TIMEOUT(screenshots->captureCalls, 1, 250);
        QTRY_COMPARE(int(session.state()), int(DictationState::Listening));
        speech->emitFinalText(QStringLiteral("second"));
        session.stopListening();
        QTRY_COMPARE_WITH_TIMEOUT(refiner->refineCalls, 2, 250);
        QCOMPARE(refiner->lastContext.screenshotData, screenshots->data);
        QCOMPARE(refiner->lastContext.screenshotMediaType, screenshots->mediaType);
        refiner->emitCompletedText(QStringLiteral("second"));
        QTRY_COMPARE_WITH_TIMEOUT(delivery->calls, 2, 250);
        QVERIFY(screenshots->cancelCalls >= 2);
        QTRY_COMPARE_WITH_TIMEOUT(int(session.state()), int(DictationState::Idle), 1800);

        registerFakeRefiner(registry, &refiner, QStringLiteral("openai"), QStringLiteral("Fake Refiner"), false);
        session.startListening();
        QTRY_COMPARE_WITH_TIMEOUT(int(session.state()), int(DictationState::Listening), 250);
        QCOMPARE(screenshots->captureCalls, 1);
        session.stopListening();
    }

    // A recording beside a dictation hears the call whenever the dictation
    // does not hold the microphone: the dictation holds it from the start's
    // request, before the microphone starts, until it has stopped, post-roll
    // and all, but not while paused. It listens from its first Listening
    // until it stops, through a pause; a start whose microphone failed, or
    // that was stopped before it, never listens.
    void theMicrophoneIsTheDictationsOnlyWhileItListens()
    {
        SettingsStore settings;
        settings.raw().clear();
        settings.edit([](AppSettings &draft) { draft.refinement.enabled = false; return true; });
        auto audio = std::make_unique<FakeAudioInput>();
        auto media = std::make_unique<FakeMediaController>();
        auto delivery = std::make_unique<FakeDelivery>();
        ProviderRegistry registry;
        FakeSpeechTranscriber *speech = nullptr;
        registerFakeSpeechProvider(registry, &speech);
        DictationSession session(&settings, audio.get(), media.get(), delivery.get(), &registry);
        QSignalSpy microphone(&session, &DictationSession::microphoneChanged);
        QSignalSpy listening(&session, &DictationSession::listeningChanged);
        const auto values = [](const QSignalSpy &spy) {
            QList<bool> values;
            for (const QList<QVariant> &arguments : spy) {
                values << arguments.first().toBool();
            }
            return values;
        };
        // Whether the speech provider had been set up when the dictation
        // took the microphone.
        QList<bool> preparedAtHolds;
        connect(&session, &DictationSession::microphoneChanged, this, [&](bool held) {
            if (held) {
                preparedAtHolds << (speech != nullptr);
            }
        });
        QList<bool> heldAtStops;
        audio->onStop = [&] { heldAtStops << values(microphone).last(); };

        session.startListening();
        QTRY_COMPARE_WITH_TIMEOUT(int(session.state()), int(DictationState::Listening), 250);
        speech->emitFinalText(QStringLiteral("hello"));
        QVERIFY(pauseAndWait(session));
        session.resume();
        session.stopListening();
        QTRY_COMPARE_WITH_TIMEOUT(delivery->calls, 1, 250);
        QCOMPARE(values(microphone), QList<bool>({true, false, true, false}));
        QCOMPARE(preparedAtHolds.first(), false);
        QCOMPARE(heldAtStops, QList<bool>({true, true}));
        QCOMPARE(values(listening), QList<bool>({true, false}));

        QTRY_COMPARE_WITH_TIMEOUT(int(session.state()), int(DictationState::Idle), 1800);
        audio->startResult = false;
        session.startListening();
        QTRY_COMPARE_WITH_TIMEOUT(int(session.state()), int(DictationState::Error), 250);
        QCOMPARE(values(microphone).mid(4), QList<bool>({true, false}));

        audio->started = false;
        session.startListening();
        session.stopListening();
        QCOMPARE(values(microphone).mid(6), QList<bool>({true, false}));
        QVERIFY(!audio->started);
        QCOMPARE(values(listening), QList<bool>({true, false}));
    }

    void dictationSessionNeverCapturesScreenshotTheRefinementDrops_data()
    {
        QTest::addColumn<bool>("secure");
        QTest::newRow("secure target") << true;
        QTest::newRow("selection edit") << false;
    }

    void dictationSessionNeverCapturesScreenshotTheRefinementDrops()
    {
        QFETCH(bool, secure);
        SettingsStore settings;
        settings.raw().clear();
        settings.edit([](AppSettings &draft) {
            draft.refinement.services.order = {QStringLiteral("openai")};
            draft.refinement.includeScreenshotContext = true;
            return true;
        });

        auto audio = std::make_unique<FakeAudioInput>();
        auto media = std::make_unique<FakeMediaController>();
        auto targetProvider = std::make_unique<FakeTargetProvider>();
        targetProvider->target.applicationId = QStringLiteral("fixture");
        targetProvider->target.accessible = true;
        targetProvider->target.secure = secure;
        if (!secure) {
            targetProvider->target.selectedText = QStringLiteral("the release is tomorrow");
            targetProvider->target.selectionStart = 0;
            targetProvider->target.selectionEnd = 23;
        }
        auto screenshots = std::make_unique<FakeScreenshotContextProvider>();
        auto delivery = std::make_unique<FakeDelivery>();
        ProviderRegistry registry;
        FakeSpeechTranscriber *speech = nullptr;
        FakeRefiner *refiner = nullptr;
        registerFakeSpeechProvider(registry, &speech);
        registerFakeRefiner(registry, &refiner);
        DictationSession session(
            &settings,
            audio.get(),
            media.get(),
            targetProvider.get(),
            delivery.get(),
            &registry);
        session.setScreenshotContextProvider(screenshots.get());

        session.startListening();
        QTRY_COMPARE_WITH_TIMEOUT(int(session.state()), int(DictationState::Listening), 250);
        QCOMPARE(screenshots->captureCalls, 0);
        session.stopListening();
    }

    // An only provider that drops while it finishes hears it all again, until
    // its reconnects are spent.
    void anOnlyProviderDroppingAtTheEndHearsItAgain()
    {
        SettingsStore settings;
        settings.raw().clear();
        settings.edit([](AppSettings &draft) { draft.refinement.enabled = false; return true; });

        auto audio = std::make_unique<FakeAudioInput>();
        auto media = std::make_unique<FakeMediaController>();
        auto delivery = std::make_unique<FakeDelivery>();
        ProviderRegistry registry;
        FakeSpeechTranscriber *speech = nullptr;
        registerFakeSpeechProvider(registry, &speech);
        DictationSession session(&settings, audio.get(), media.get(), delivery.get(), &registry);

        session.startListening();
        QTRY_COMPARE_WITH_TIMEOUT(int(session.state()), int(DictationState::Listening), 250);
        speech->autoCompleteOnFinish = false;
        audio->pushAudio(QByteArrayLiteral("pcm"));
        session.stopListening();
        QTRY_COMPARE(speech->stopCalls, 1);
        speech->emitFailure(QStringLiteral("temporary disconnect"), true, SpeechPhase::Finalize);
        QCOMPARE(speech->startCalls, 2);
        QCOMPARE(speech->stopCalls, 2);
        QCOMPARE(speech->audioChunks, QList<QByteArray>(2, QByteArrayLiteral("pcm")));
        speech->emitFailure(QStringLiteral("temporary disconnect"), true, SpeechPhase::Finalize);
        speech->emitFailure(QStringLiteral("temporary disconnect"), true, SpeechPhase::Finalize);
        QCOMPARE(speech->startCalls, 3);
        QCOMPARE(delivery->calls, 0);
        QCOMPARE(int(session.state()), int(DictationState::Error));
    }

    void aSignInRenewalDoesNotBlockStartup_data()
    {
        QTest::addColumn<bool>("refinement");
        QTest::newRow("speech") << false;
        QTest::newRow("refinement") << true;
    }

    // A sign-in due for renewal renews on the worker: the start is back
    // before it ends, the popup says so meanwhile, and what the microphone
    // hears then goes to the provider once it is ready.
    void aSignInRenewalDoesNotBlockStartup()
    {
        QFETCH(bool, refinement);
        constexpr unsigned long renewalMs = 500;
        SettingsStore settings;
        settings.raw().clear();
        settings.edit([refinement](AppSettings &draft) {
            draft.refinement.enabled = refinement;
            draft.refinement.services.order = {QStringLiteral("openai")};
            return true;
        });

        auto audio = std::make_unique<FakeAudioInput>();
        auto media = std::make_unique<FakeMediaController>();
        auto delivery = std::make_unique<FakeDelivery>();
        ProviderRegistry registry;
        FakeSpeechTranscriber *speech = nullptr;
        FakeRefiner *refiner = nullptr;
        registerFakeSpeechProvider(registry, &speech);
        registerFakeRefiner(registry, &refiner);
        registry.speechProvider(defaultSpeechServices().main());
        registry.refinementProvider(QStringLiteral("openai"));
        DictationSession session(&settings, audio.get(), media.get(), delivery.get(), &registry);
        if (refinement) {
            refiner->refreshDelayMs = renewalMs;
            refiner->refreshRequired = true;
        } else {
            speech->backgroundPrepare = true;
            speech->backgroundPrepareDelayMs = renewalMs;
            speech->refreshRequired = true;
        }

        QSignalSpy refreshSpy(&session, &DictationSession::popupOAuthRefreshRequested);
        QElapsedTimer timer;
        timer.start();
        session.startListening();

        QVERIFY2(timer.elapsed() < qint64(renewalMs), qPrintable(QString::number(timer.elapsed())));
        QCOMPARE(int(session.state()), int(DictationState::Starting));
        QCOMPARE(refreshSpy.count(), 0);
        QVERIFY(!audio->started);

        QTRY_COMPARE(refreshSpy.count(), 1);
        QTRY_COMPARE(int(session.state()), int(DictationState::Listening));
        QCOMPARE(speech->startCalls, 0);
        audio->pushAudio(QByteArrayLiteral("first words"));
        QTRY_COMPARE_WITH_TIMEOUT(speech->startCalls, 1, 1000);
        QCOMPARE(refinement ? refiner->refreshRuns() : speech->backgroundPrepareCalls(), 1);
        QCOMPARE(refinement ? refiner->refreshCalls : speech->prepareCalls, 1);
        QCOMPARE(speech->audioChunks, QList<QByteArray>{QByteArrayLiteral("first words")});
    }

    void aFailedDictationKeepsThePopupOpenWithItsMessage()
    {
        SettingsStore settings;
        settings.raw().clear();
        // An error is not a result, which would go at once.
        settings.edit([](AppSettings &draft) {
            draft.refinement.enabled = false;
            draft.output.completionStatusDurationMs = 0;
            return true;
        });

        auto audio = std::make_unique<FakeAudioInput>();
        auto media = std::make_unique<FakeMediaController>();
        auto delivery = std::make_unique<FakeDelivery>();
        ProviderRegistry registry;
        FakeSpeechTranscriber *speech = nullptr;
        registerFakeSpeechProvider(registry, &speech);
        registry.speechProvider(defaultSpeechServices().main());
        DictationSession session(&settings, audio.get(), media.get(), delivery.get(), &registry);
        speech->prepareFailure =
            ProviderFailure{ProviderFailureKind::Unavailable, QStringLiteral("Claude login cannot be refreshed")};

        QSignalSpy shown(&session, &DictationSession::popupShowRequested);
        QSignalSpy hidden(&session, &DictationSession::popupHideRequested);
        QSignalSpy message(&session, &DictationSession::popupErrorRequested);

        session.startListening();

        QCOMPARE(int(session.state()), int(DictationState::Starting));
        QCOMPARE(shown.count(), 1);
        QTRY_COMPARE_WITH_TIMEOUT(int(session.state()), int(DictationState::Listening), 250);
        QCOMPARE(message.count(), 0);
        session.stopListening();
        QTRY_COMPARE_WITH_TIMEOUT(int(session.state()), int(DictationState::Error), 250);
        QCOMPARE(message.count(), 1);
        QCOMPARE(message.first().first().toString(),
                 QStringLiteral("Claude login cannot be refreshed"));
        QTest::qWait(100);
        QCOMPARE(int(session.state()), int(DictationState::Error));
        QCOMPARE(hidden.count(), 0);

        session.stopListening();
        QCOMPARE(int(session.state()), int(DictationState::Idle));
        QCOMPARE(hidden.count(), 1);
    }
};

SPEECHER_TEST_SUITE(dictation_session_lifecycle, DictationSessionLifecycleTests)

#include "test_dictation_session_lifecycle.moc"
