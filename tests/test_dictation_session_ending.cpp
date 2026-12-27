#include "common/test_prelude.h"
#include "common/test_doubles.h"

#include <optional>

using namespace speecher::test;

class DictationSessionEndingTests : public QObject {
    Q_OBJECT

private slots:
    // The receipt shows for the result duration setting, then the popup goes.
    void dictationCompletionStatus()
    {
        constexpr int resultDurationMs = 300;
        SettingsStore settings;
        settings.raw().clear();
        settings.edit([](AppSettings &draft) {
            draft.refinement.enabled = false;
            draft.output.completionStatusDurationMs = resultDurationMs;
            return true;
        });

        auto audio = std::make_unique<FakeAudioInput>();
        auto media = std::make_unique<FakeMediaController>();
        auto delivery = std::make_unique<FakeDelivery>();
        ProviderRegistry registry;
        FakeSpeechTranscriber *speech = nullptr;
        registerFakeSpeechProvider(registry, &speech);
        DictationSession session(&settings, audio.get(), media.get(), delivery.get(), &registry);

        session.startListening();
        QTRY_COMPARE_WITH_TIMEOUT(int(session.state()), int(DictationState::Listening), 250);
        speech->emitFinalText(QStringLiteral("finished dictation"));

        QSignalSpy message(&session, &DictationSession::popupMessageRequested);
        QSignalSpy status(&session, &DictationSession::statusChanged);
        QSignalSpy hidden(&session, &DictationSession::popupHideRequested);
        // Timed as each comes, since load can stretch a wait.
        QElapsedTimer sinceReceipt;
        std::optional<DictationState> stateAtReceipt;
        qint64 hiddenAfterMs = -1;
        connect(&session, &DictationSession::popupMessageRequested, this, [&] {
            sinceReceipt.start();
            stateAtReceipt = session.state();
        });
        connect(&session, &DictationSession::popupHideRequested, this, [&] { hiddenAfterMs = sinceReceipt.elapsed(); });
        session.stopListening();

        QTRY_COMPARE(message.count(), 1);
        QCOMPARE(message.first().first().toString(), QStringLiteral("Sent to the app"));
        QCOMPARE(message.first().at(1).value<PopupOutcome>(), PopupOutcome::Inserted);
        QCOMPARE(status.last().first().toString(), QStringLiteral("Sent to the app"));
        QCOMPARE(stateAtReceipt, std::optional(DictationState::Delivering));
        QTRY_COMPARE(hidden.count(), 1);
        QVERIFY2(hiddenAfterMs >= resultDurationMs - 50, qPrintable(QString::number(hiddenAfterMs)));
        QTRY_COMPARE(session.state(), DictationState::Idle);

        // A clipboard-only receipt reports itself as copied, not sent.
        delivery->result = {true, DeliveryReceipt::Copied, false, QStringLiteral("Copied")};
        session.startListening();
        QTRY_COMPARE_WITH_TIMEOUT(int(session.state()), int(DictationState::Listening), 250);
        speech->emitFinalText(QStringLiteral("copied dictation"));
        message.clear();
        session.stopListening();
        QTRY_COMPARE(message.count(), 1);
        QCOMPARE(message.first().at(1).value<PopupOutcome>(), PopupOutcome::Copied);
    }

    void cancelForShutdownDuringRefinementNeverDelivers()
    {
        // Quitting mid-refinement used to route through stopListening(),
        // whose Refining branch delivers the fallback transcript — a paste
        // into whatever window has focus, during shutdown.
        SettingsStore settings;
        settings.raw().clear();
        settings.edit([](AppSettings &draft) {
            draft.ui.pauseMediaDuringTranscription = true;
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
        DictationSession session(&settings, audio.get(), media.get(), delivery.get(), &registry);

        session.startListening();
        QTRY_COMPARE_WITH_TIMEOUT(int(session.state()), int(DictationState::Listening), 250);
        speech->emitFinalText(QStringLiteral("quit must not paste this"));
        session.stopListening();
        QTRY_COMPARE_WITH_TIMEOUT(refiner->refineCalls, 1, 250);
        QCOMPARE(int(session.state()), int(DictationState::Refining));

        session.cancelForShutdown();

        QCOMPARE(int(session.state()), int(DictationState::Idle));
        QCOMPARE(delivery->calls, 0);
        QCOMPARE(refiner->cancelCalls, 1);
        QVERIFY(media->resumeCalls >= 1);
        // A refinement completion that lands after shutdown is stale and
        // must stay undelivered.
        refiner->emitCompletedText(QStringLiteral("quit must not paste this"));
        QTest::qWait(10);
        QCOMPARE(delivery->calls, 0);
        QCOMPARE(int(session.state()), int(DictationState::Idle));
    }

    // Delivery answers later: the session shows Delivering until it does,
    // and only the answer brings the receipt.
    void theReceiptWaitsForTheDeliveryToAnswer()
    {
        SettingsStore settings;
        settings.raw().clear();
        settings.edit([](AppSettings &draft) {
            draft.refinement.enabled = false;
            return true;
        });
        auto audio = std::make_unique<FakeAudioInput>();
        auto media = std::make_unique<FakeMediaController>();
        auto delivery = std::make_unique<FakeDelivery>();
        delivery->holdsAnswer = true;
        ProviderRegistry registry;
        FakeSpeechTranscriber *speech = nullptr;
        registerFakeSpeechProvider(registry, &speech);
        DictationSession session(&settings, audio.get(), media.get(), delivery.get(), &registry);
        QSignalSpy delivered(&session, &DictationSession::transcriptDelivered);
        QSignalSpy message(&session, &DictationSession::popupMessageRequested);

        session.startListening();
        QTRY_COMPARE_WITH_TIMEOUT(int(session.state()), int(DictationState::Listening), 250);
        speech->emitFinalText(QStringLiteral("on its way"));
        session.stopListening();
        QTRY_COMPARE_WITH_TIMEOUT(delivery->calls, 1, 1000);
        QTest::qWait(10);
        QCOMPARE(int(session.state()), int(DictationState::Delivering));
        QCOMPARE(delivered.count(), 0);
        QCOMPARE(message.count(), 0);

        delivery->answer();
        QCOMPARE(delivered.count(), 1);
        QCOMPARE(message.count(), 1);
        QCOMPARE(message.first().first().toString(), QStringLiteral("Sent to the app"));
    }

    // The shortcut waits while the words are on their way, and once they
    // have arrived starts the next dictation over the receipt.
    void aToggleStartsTheNextDictationOnceTheDeliveryHasAnswered()
    {
        SettingsStore settings;
        settings.raw().clear();
        settings.edit([](AppSettings &draft) {
            draft.refinement.enabled = false;
            return true;
        });
        auto audio = std::make_unique<FakeAudioInput>();
        auto media = std::make_unique<FakeMediaController>();
        auto delivery = std::make_unique<FakeDelivery>();
        delivery->holdsAnswer = true;
        ProviderRegistry registry;
        FakeSpeechTranscriber *speech = nullptr;
        registerFakeSpeechProvider(registry, &speech);
        DictationSession session(&settings, audio.get(), media.get(), delivery.get(), &registry);

        session.startListening();
        QTRY_COMPARE_WITH_TIMEOUT(int(session.state()), int(DictationState::Listening), 250);
        speech->emitFinalText(QStringLiteral("first"));
        session.stopListening();
        QTRY_COMPARE_WITH_TIMEOUT(delivery->calls, 1, 1000);
        session.toggle();
        QCOMPARE(int(session.state()), int(DictationState::Delivering));

        delivery->answer();
        QCOMPARE(int(session.state()), int(DictationState::Delivering));
        session.toggle();
        QTRY_COMPARE_WITH_TIMEOUT(int(session.state()), int(DictationState::Listening), 250);
    }

    // A quit as the session turns to Delivering sends nothing.
    void cancelForShutdownOnDeliveringSendsNothing()
    {
        SettingsStore settings;
        settings.raw().clear();
        settings.edit([](AppSettings &draft) {
            draft.refinement.enabled = false;
            return true;
        });
        auto audio = std::make_unique<FakeAudioInput>();
        auto media = std::make_unique<FakeMediaController>();
        auto delivery = std::make_unique<FakeDelivery>();
        ProviderRegistry registry;
        FakeSpeechTranscriber *speech = nullptr;
        registerFakeSpeechProvider(registry, &speech);
        DictationSession session(&settings, audio.get(), media.get(), delivery.get(), &registry);
        connect(&session, &DictationSession::stateChanged, &session, [&session](DictationState state) {
            if (state == DictationState::Delivering) session.cancelForShutdown();
        });

        session.startListening();
        QTRY_COMPARE_WITH_TIMEOUT(int(session.state()), int(DictationState::Listening), 250);
        speech->emitFinalText(QStringLiteral("quit must not paste this"));
        session.stopListening();
        QTRY_COMPARE_WITH_TIMEOUT(int(session.state()), int(DictationState::Idle), 1000);
        QTest::qWait(10);
        QCOMPARE(delivery->calls, 0);
    }

    // Quitting while the words are on their way: the delivery finishes, and
    // its answer brings no receipt, even once another dictation delivers.
    void cancelForShutdownWhileDeliveringDropsTheAnswer()
    {
        SettingsStore settings;
        settings.raw().clear();
        settings.edit([](AppSettings &draft) {
            draft.refinement.enabled = false;
            return true;
        });
        auto audio = std::make_unique<FakeAudioInput>();
        auto media = std::make_unique<FakeMediaController>();
        auto delivery = std::make_unique<FakeDelivery>();
        delivery->holdsAnswer = true;
        ProviderRegistry registry;
        FakeSpeechTranscriber *speech = nullptr;
        registerFakeSpeechProvider(registry, &speech);
        DictationSession session(&settings, audio.get(), media.get(), delivery.get(), &registry);
        QSignalSpy message(&session, &DictationSession::popupMessageRequested);

        session.startListening();
        QTRY_COMPARE_WITH_TIMEOUT(int(session.state()), int(DictationState::Listening), 250);
        speech->emitFinalText(QStringLiteral("quit while pasting"));
        session.stopListening();
        QTRY_COMPARE_WITH_TIMEOUT(delivery->calls, 1, 1000);
        session.cancelForShutdown();
        QCOMPARE(int(session.state()), int(DictationState::Idle));

        session.startListening();
        QTRY_COMPARE_WITH_TIMEOUT(int(session.state()), int(DictationState::Listening), 250);
        speech->emitFinalText(QStringLiteral("after the quit"));
        session.stopListening();
        QTRY_COMPARE_WITH_TIMEOUT(delivery->calls, 2, 1000);
        delivery->answer();
        QCOMPARE(message.count(), 0);
        QCOMPARE(int(session.state()), int(DictationState::Delivering));
        delivery->answer();
        QCOMPARE(message.count(), 1);
    }

    // Cancel throws the session away from Starting through Refining: nothing
    // is delivered or recorded, paused media resumes, the popup says
    // "Canceled", and a speech final or refinement result that lands
    // afterwards is stale.
    void cancelDiscardsTheSessionInEveryActiveState()
    {
        for (const DictationState target : {DictationState::Starting, DictationState::Listening,
                                            DictationState::Paused, DictationState::Stopping,
                                            DictationState::Refining}) {
            SettingsStore settings;
            settings.raw().clear();
            settings.edit([](AppSettings &draft) {
                draft.ui.pauseMediaDuringTranscription = true;
                draft.history.keeps = HistoryKeep::Text;
                draft.refinement.services.order = {QStringLiteral("openai")};
                draft.output.completionStatusDurationMs = 300;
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
            // Made now: a session canceled while starting never got as far
            // as asking for them, and the late events below still need them.
            registry.speechProvider(defaultSpeechServices().main());
            registry.refinementProvider(QStringLiteral("openai"));
            DictationSession session(&settings, audio.get(), media.get(), delivery.get(), &registry);
            QSignalSpy recorded(&session, &DictationSession::dictationFinished);
            QSignalSpy message(&session, &DictationSession::popupMessageRequested);
            QSignalSpy hidden(&session, &DictationSession::popupHideRequested);

            session.startListening();
            if (target != DictationState::Starting) {
                QTRY_COMPARE_WITH_TIMEOUT(int(session.state()), int(DictationState::Listening), 250);
                speech->emitFinalText(QStringLiteral("never pasted"));
            }
            if (target == DictationState::Stopping) {
                speech->autoCompleteOnFinish = false;
            }
            if (target == DictationState::Stopping || target == DictationState::Refining) {
                session.stopListening();
            }
            if (target == DictationState::Paused) {
                session.pause();
            }
            QTRY_COMPARE_WITH_TIMEOUT(int(session.state()), int(target), 250);

            QElapsedTimer sinceCancel;
            qint64 hiddenAfterMs = -1;
            connect(&session, &DictationSession::popupHideRequested, &session,
                    [&] { hiddenAfterMs = sinceCancel.elapsed(); });
            sinceCancel.start();
            session.cancel();

            QCOMPARE(int(session.state()), int(DictationState::Idle));
            QCOMPARE(message.count(), 1);
            QCOMPARE(message.first().at(0).toString(), QStringLiteral("Canceled"));
            QCOMPARE(message.first().at(1).value<PopupOutcome>(), PopupOutcome::Cancelled);
            QVERIFY(media->resumeCalls >= 1);
            if (target == DictationState::Refining) {
                QCOMPARE(refiner->cancelCalls, 1);
            }
            speech->emitFinalText(QStringLiteral("late final"));
            speech->emitCompletion();
            refiner->emitCompletedText(QStringLiteral("late refinement"));
            QTest::qWait(10);
            QCOMPARE(int(session.state()), int(DictationState::Idle));
            QCOMPARE(delivery->calls, 0);
            QCOMPARE(recorded.count(), 0);
            // With nothing said to undo, "Canceled" stays up for the result
            // duration setting, timed when it went rather than by a wait, which
            // load can stretch. Less 50 ms of slack for the timer, which still
            // fails a hide straight away.
            if (target == DictationState::Starting) {
                QTRY_COMPARE(hidden.count(), 1);
                QVERIFY2(hiddenAfterMs >= settings.dictationSnapshot().output.completionStatusDurationMs - 50,
                         qPrintable(QString::number(hiddenAfterMs)));
            }
        }
    }

    // An error is dismissed without a "Canceled"; idle and delivering, when
    // the text is already out, are left alone.
    void cancelDismissesAnErrorAndLeavesIdleAndDeliveringAlone()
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
        QSignalSpy message(&session, &DictationSession::popupMessageRequested);
        QSignalSpy states(&session, &DictationSession::stateChanged);

        session.cancel();
        QCOMPARE(states.count(), 0);

        session.startListening();
        QTRY_COMPARE_WITH_TIMEOUT(int(session.state()), int(DictationState::Listening), 250);
        speech->emitFinalText(QStringLiteral("delivered"));
        session.stopListening();
        QTRY_COMPARE_WITH_TIMEOUT(int(session.state()), int(DictationState::Delivering), 250);
        session.cancel();
        QCOMPARE(int(session.state()), int(DictationState::Delivering));
        QCOMPARE(delivery->calls, 1);
        QTRY_COMPARE_WITH_TIMEOUT(int(session.state()), int(DictationState::Idle), 3000);

        speech->prepareFailure = ProviderFailure{ProviderFailureKind::Unavailable, QStringLiteral("Sign in again")};
        message.clear();
        session.startListening();
        QTRY_COMPARE_WITH_TIMEOUT(int(session.state()), int(DictationState::Listening), 250);
        session.stopListening();
        QTRY_COMPARE_WITH_TIMEOUT(int(session.state()), int(DictationState::Error), 250);
        session.cancel();
        QCOMPARE(int(session.state()), int(DictationState::Idle));
        QCOMPARE(message.count(), 0);
    }
};

SPEECHER_TEST_SUITE(dictation_session_ending, DictationSessionEndingTests)

#include "test_dictation_session_ending.moc"
