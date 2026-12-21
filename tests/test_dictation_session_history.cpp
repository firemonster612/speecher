#include "common/test_prelude.h"
#include "common/test_doubles.h"

using namespace speecher::test;

class DictationSessionHistoryTests : public QObject {
    Q_OBJECT

private slots:
    // The last transcript is the preview, then the delivered text, and
    // outlives the session: a new one starting keeps it until it hears words,
    // and a failed one leaves what it heard.
    void theControllerKeepsTheLastTranscriptAcrossSessions()
    {
        ApplicationController controller(true);
        QSignalSpy changed(&controller, &ApplicationController::lastTranscriptChanged);
        DictationSession *session = controller.session();

        emit session->previewChanged(QStringLiteral("draft words"));
        QCOMPARE(controller.lastTranscript(), QStringLiteral("draft words"));
        emit session->transcriptDelivered(QStringLiteral("Draft words."));
        QCOMPARE(controller.lastTranscript(), QStringLiteral("Draft words."));

        emit session->previewChanged(QString());
        QCOMPARE(controller.lastTranscript(), QStringLiteral("Draft words."));
        emit session->previewChanged(QStringLiteral("words of a failed attempt"));
        QCOMPARE(controller.lastTranscript(), QStringLiteral("words of a failed attempt"));
        QCOMPARE(changed.count(), 3);
    }

    void aFinishedDictationKeepsWhatHistoryAllows_data()
    {
        QTest::addColumn<HistoryKeep>("keeps");
        QTest::addColumn<bool>("delivered");
        QTest::addColumn<bool>("secure");
        QTest::addColumn<HistoryOutcome>("outcome");
        QTest::addColumn<HistoryKeep>("kept");
        QTest::newRow("text") << HistoryKeep::Text << true << false << HistoryOutcome::Delivered << HistoryKeep::Text;
        QTest::newRow("stats") << HistoryKeep::Stats << true << false << HistoryOutcome::Delivered << HistoryKeep::Stats;
        QTest::newRow("nothing") << HistoryKeep::Nothing << true << false << HistoryOutcome::Delivered
                                 << HistoryKeep::Nothing;
        QTest::newRow("delivery failed") << HistoryKeep::Text << false << false << HistoryOutcome::Undelivered
                                         << HistoryKeep::Text;
        QTest::newRow("password field") << HistoryKeep::Audio << true << true << HistoryOutcome::Delivered
                                        << HistoryKeep::Stats;
    }

    // Delivered or not, a dictation becomes a History entry holding what
    // What Speecher Keeps allows, and a password field's only its stats.
    void aFinishedDictationKeepsWhatHistoryAllows()
    {
        QFETCH(HistoryKeep, keeps);
        QFETCH(bool, delivered);
        QFETCH(bool, secure);
        QFETCH(HistoryOutcome, outcome);
        QFETCH(HistoryKeep, kept);
        SettingsStore settings;
        settings.raw().clear();
        settings.edit([&](AppSettings &draft) {
            draft.refinement.enabled = false;
            draft.history.keeps = keeps;
            return true;
        });

        auto audio = std::make_unique<FakeAudioInput>();
        auto media = std::make_unique<FakeMediaController>();
        auto targetProvider = std::make_unique<FakeTargetProvider>();
        targetProvider->target.applicationName = QStringLiteral("Kate");
        targetProvider->target.processName = QStringLiteral("kate");
        targetProvider->target.applicationId = QStringLiteral("org.kde.kate");
        targetProvider->target.secure = secure;
        auto delivery = std::make_unique<FakeDelivery>();
        if (!delivered) {
            delivery->result = {false, DeliveryReceipt::None, false, QStringLiteral("No target")};
        }
        ProviderRegistry registry;
        FakeSpeechTranscriber *speech = nullptr;
        registerFakeSpeechProvider(registry, &speech);
        DictationSession session(
            &settings, audio.get(), media.get(), targetProvider.get(), delivery.get(), &registry);
        QSignalSpy finished(&session, &DictationSession::dictationFinished);

        session.startListening();
        QTRY_COMPARE_WITH_TIMEOUT(int(session.state()), int(DictationState::Listening), 250);
        speech->emitFinalText(QStringLiteral("Hello, dear world."));
        // Long enough to count as time spent dictating.
        QTest::qWait(20);
        session.stopListening();
        QTRY_COMPARE_WITH_TIMEOUT(delivery->calls, 1, 1000);
        QTRY_COMPARE(delivery->answers, 1);

        QCOMPARE(finished.count(), 1);
        const auto entry = finished.first().first().value<HistoryEntry>();
        QCOMPARE(finished.first().at(1).toBool(), secure);
        QCOMPARE(entry.outcome, outcome);
        QCOMPARE(entry.kept, kept);
        // Nothing: only that it finished, for Paste Again.
        if (kept == HistoryKeep::Nothing) {
            QVERIFY(!entry.text);
            QCOMPARE(entry.stats.words, 0);
            return;
        }
        QCOMPARE(entry.kind, HistoryKind::Dictation);
        QCOMPARE(entry.stats.words, 3);
        QCOMPARE(entry.stats.appName, QStringLiteral("Kate"));
        QCOMPARE(entry.stats.applicationId, QStringLiteral("org.kde.kate"));
        QVERIFY(entry.stats.audioMs > 0);
        QCOMPARE(entry.text.has_value(), kept >= HistoryKeep::Text);
        if (entry.text) {
            QCOMPARE(*entry.text, QStringLiteral("Hello, dear world."));
            QCOMPARE(entry.rawText, entry.text);
        }
    }

    // With Text and audio, what the microphone heard is kept beside the
    // entry; a cancelled dictation leaves no audio behind.
    void audioIsKeptOnlyForADeliveredDictation()
    {
        QTemporaryDir folder;
        SettingsStore settings;
        settings.raw().clear();
        settings.edit([](AppSettings &draft) {
            draft.refinement.enabled = false;
            draft.history.keeps = HistoryKeep::Audio;
            return true;
        });
        auto audio = std::make_unique<FakeAudioInput>();
        auto media = std::make_unique<FakeMediaController>();
        auto delivery = std::make_unique<FakeDelivery>();
        ProviderRegistry registry;
        FakeSpeechTranscriber *speech = nullptr;
        registerFakeSpeechProvider(registry, &speech);
        DictationSession session(&settings, audio.get(), media.get(), delivery.get(), &registry);
        session.setHistoryAudioFolder(folder.path());
        QSignalSpy finished(&session, &DictationSession::dictationFinished);
        const auto hear = [&audio] {
            for (int i = 0; i < 5; ++i) {
                emit audio->audioChunk(QByteArray(3200, '\0'));
            }
        };

        session.startListening();
        QTRY_COMPARE_WITH_TIMEOUT(int(session.state()), int(DictationState::Listening), 250);
        hear();
        session.cancel();
        QTRY_COMPARE(int(session.state()), int(DictationState::Idle));
        QTRY_VERIFY(QDir(folder.path()).entryList(QDir::Files).isEmpty());
        QCOMPARE(finished.count(), 0);

        session.startListening();
        QTRY_COMPARE_WITH_TIMEOUT(int(session.state()), int(DictationState::Listening), 250);
        hear();
        speech->emitFinalText(QStringLiteral("Keep my voice."));
        session.stopListening();
        QTRY_COMPARE_WITH_TIMEOUT(delivery->calls, 1, 1000);
        QTRY_COMPARE(finished.count(), 1);
        const auto entry = finished.first().first().value<HistoryEntry>();
        QCOMPARE(entry.kept, HistoryKeep::Audio);
        QVERIFY(!entry.audioPath.isEmpty());
        QTRY_VERIFY_WITH_TIMEOUT(QFile::exists(QDir(folder.path()).filePath(entry.audioPath)), 10000);
        settings.raw().clear();
    }

    void aForcedWritingProfileHoldsForTheWholeSession()
    {
        SettingsStore settings;
        settings.raw().clear();
        settings.edit([](AppSettings &draft) { draft.refinement.enabled = false; return true; });
        AppSettings draft = settings.snapshot();
        draft.refinement.writingProfiles.append({QStringLiteral("custom_stand_up"), QStringLiteral("balanced"),
                                                 QStringLiteral("none"), {}, QStringLiteral("Stand up")});
        settings.applySnapshot(draft);

        auto audio = std::make_unique<FakeAudioInput>();
        auto media = std::make_unique<FakeMediaController>();
        auto targetProvider = std::make_unique<FakeTargetProvider>();
        targetProvider->target.applicationId = QStringLiteral("org.kde.kate");
        auto delivery = std::make_unique<FakeDelivery>();
        ProviderRegistry registry;
        FakeSpeechTranscriber *speech = nullptr;
        registerFakeSpeechProvider(registry, &speech);
        DictationSession session(
            &settings, audio.get(), media.get(), targetProvider.get(), delivery.get(), &registry);
        QSignalSpy recorded(&session, &DictationSession::dictationFinished);

        session.startListeningWith({.writingProfile = QStringLiteral("custom_stand_up")});
        QTRY_COMPARE_WITH_TIMEOUT(int(session.state()), int(DictationState::Listening), 250);
        // Deleting the profile mid-session leaves this session's copy alone.
        draft = settings.snapshot();
        draft.refinement.writingProfiles = defaultWritingProfileSettings();
        settings.applySnapshot(draft);
        speech->emitFinalText(QStringLiteral("Stand up notes"));
        session.stopListening();
        QTRY_COMPARE_WITH_TIMEOUT(delivery->calls, 1, 1000);
        QTRY_COMPARE(delivery->answers, 1);

        QCOMPARE(recorded.count(), 1);
        const auto record = recorded.first().first().value<HistoryEntry>().stats;
        QCOMPARE(record.profile, QStringLiteral("custom_stand_up"));
        QCOMPARE(record.profileName, QStringLiteral("Stand up"));
    }

    void selectionEditRecordsTheSpokenInstruction()
    {
        // The refiner returns the whole revised selection; the record counts
        // what was dictated, not that.
        SettingsStore settings;
        settings.raw().clear();
        settings.edit([](AppSettings &draft) {
            draft.refinement.services.order = {QStringLiteral("openai")};
            draft.history.keeps = HistoryKeep::Text;
            return true;
        });

        auto audio = std::make_unique<FakeAudioInput>();
        auto media = std::make_unique<FakeMediaController>();
        auto targetProvider = std::make_unique<FakeTargetProvider>();
        targetProvider->target.selectedText = QStringLiteral("the release is tomorrow");
        targetProvider->target.selectionStart = 0;
        targetProvider->target.selectionEnd = 23;
        auto delivery = std::make_unique<FakeDelivery>();
        ProviderRegistry registry;
        FakeSpeechTranscriber *speech = nullptr;
        FakeRefiner *refiner = nullptr;
        registerFakeSpeechProvider(registry, &speech);
        registerFakeRefiner(registry, &refiner);
        DictationSession session(
            &settings, audio.get(), media.get(), targetProvider.get(), delivery.get(), &registry);
        QSignalSpy recorded(&session, &DictationSession::dictationFinished);

        session.startListening();
        QTRY_COMPARE_WITH_TIMEOUT(int(session.state()), int(DictationState::Listening), 250);
        speech->emitFinalText(QStringLiteral("Make it louder"));
        refiner->autoComplete = true;
        refiner->autoCompleteText = QStringLiteral("THE RELEASE IS TOMORROW, EVERYONE, BE READY!");
        session.stopListening();
        QTRY_COMPARE_WITH_TIMEOUT(int(session.state()), int(DictationState::Reviewing), 1000);
        QCOMPARE(recorded.count(), 0);
        session.replaceSelection();
        QCOMPARE(delivery->calls, 1);
        QTRY_COMPARE(delivery->answers, 1);

        QCOMPARE(recorded.count(), 1);
        const auto edit = recorded.first().first().value<HistoryEntry>();
        QCOMPARE(edit.kind, HistoryKind::Edit);
        QCOMPARE(edit.stats.words, 3);
        QCOMPARE(edit.rawText, std::optional<QString>(QStringLiteral("Make it louder")));
        QCOMPARE(edit.text, std::optional<QString>(QStringLiteral("THE RELEASE IS TOMORROW, EVERYONE, BE READY!")));
    }

    void turningHistoryOffMidSessionKeepsNothing()
    {
        SettingsStore settings;
        settings.raw().clear();
        settings.edit([](AppSettings &draft) {
            draft.refinement.enabled = false;
            draft.history.keeps = HistoryKeep::Text;
            return true;
        });

        auto audio = std::make_unique<FakeAudioInput>();
        auto media = std::make_unique<FakeMediaController>();
        auto delivery = std::make_unique<FakeDelivery>();
        ProviderRegistry registry;
        FakeSpeechTranscriber *speech = nullptr;
        registerFakeSpeechProvider(registry, &speech);
        DictationSession session(&settings, audio.get(), media.get(), delivery.get(), &registry);
        QSignalSpy recorded(&session, &DictationSession::dictationFinished);

        session.startListening();
        QTRY_COMPARE_WITH_TIMEOUT(int(session.state()), int(DictationState::Listening), 250);
        speech->emitFinalText(QStringLiteral("Hello"));
        settings.edit([](AppSettings &draft) { draft.history.keeps = HistoryKeep::Nothing; return true; });
        session.stopListening();
        QTRY_COMPARE_WITH_TIMEOUT(delivery->calls, 1, 1000);

        QTRY_COMPARE(recorded.count(), 1);
        QCOMPARE(recorded.first().first().value<HistoryEntry>().kept, HistoryKeep::Nothing);
    }
};

SPEECHER_TEST_SUITE(dictation_session_history, DictationSessionHistoryTests)

#include "test_dictation_session_history.moc"
