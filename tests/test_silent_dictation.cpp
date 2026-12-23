#include "common/test_prelude.h"
#include "common/test_doubles.h"

#include "core/LocalModelCatalog.h"
#include "core/ProviderTable.h"

using namespace speecher::test;

class SilentDictationTests : public QObject {
    Q_OBJECT

private slots:
    // The camera stands in for the microphone, which stays off and is never
    // said to be held, and what other apps play goes on. Only the model that
    // reads lips takes the frames, whatever dictation listens with, and they
    // aren't kept as the dictation's audio.
    void theCameraStandsInForTheMicrophone()
    {
        QTemporaryDir folder;
        SettingsStore settings;
        settings.raw().clear();
        settings.edit([](AppSettings &draft) {
            draft.refinement.enabled = false;
            draft.ui.pauseMediaDuringTranscription = true;
            draft.history.keeps = HistoryKeep::Audio;
            draft.speech.language = QStringLiteral("de");
            return true;
        });
        FakeAudioInput microphone;
        FakeAudioInput camera;
        FakeMediaController media;
        FakeDelivery delivery;
        ProviderRegistry registry;
        FakeSpeechTranscriber *listening = nullptr;
        registerFakeSpeechProvider(registry, &listening);
        FakeSpeechTranscriber *lips = nullptr;
        registerFakeSpeechProvider(registry, &lips, providerKey(ProviderId::Local));
        DictationSession session(&settings, &microphone, &media, &delivery, &registry);
        session.setCamera(&camera);
        session.setHistoryAudioFolder(folder.path());
        QSignalSpy held(&session, &DictationSession::microphoneChanged);

        session.startListeningWith({.silent = true});
        QTRY_COMPARE_WITH_TIMEOUT(int(session.state()), int(DictationState::Listening), 250);
        QVERIFY(session.silent());
        QVERIFY(camera.isActive());
        camera.pushAudio(QByteArrayLiteral("a frame"));
        QCOMPARE(lips->audioChunks.last(), QByteArrayLiteral("a frame"));
        QCOMPARE(lips->lastLocalModel, lipReadingModel().id);
        QCOMPARE(lips->lastLanguage, QStringLiteral("en"));
        lips->emitFinalText(QStringLiteral("read from lips"));
        session.stopListening();
        QTRY_COMPARE_WITH_TIMEOUT(delivery.calls, 1, 250);

        QCOMPARE(delivery.lastText, QStringLiteral("read from lips"));
        QVERIFY(!listening);
        QVERIFY(!microphone.started);
        QCOMPARE(media.pauseCalls, 0);
        QCOMPARE(held.count(), 0);
        QVERIFY(QDir(folder.path()).isEmpty(QDir::Files));

        // The next dictation listens again.
        QTRY_COMPARE_WITH_TIMEOUT(int(session.state()), int(DictationState::Idle), 1800);
        camera.started = false;
        session.startListening();
        QTRY_COMPARE_WITH_TIMEOUT(int(session.state()), int(DictationState::Listening), 250);
        QVERIFY(!session.silent());
        QVERIFY(microphone.started && !camera.started);
    }

    // Its own words, as neither a microphone nor its level is any help.
    void nothingReadSaysToFaceTheCamera()
    {
        SettingsStore settings;
        settings.raw().clear();
        FakeAudioInput microphone;
        FakeAudioInput camera;
        FakeMediaController media;
        FakeDelivery delivery;
        ProviderRegistry registry;
        FakeSpeechTranscriber *lips = nullptr;
        registerFakeSpeechProvider(registry, &lips, providerKey(ProviderId::Local));
        DictationSession session(&settings, &microphone, &media, &delivery, &registry);
        session.setCamera(&camera);
        session.startListeningWith({.silent = true});
        QTRY_COMPARE_WITH_TIMEOUT(int(session.state()), int(DictationState::Listening), 250);
        session.stopListening();
        QTRY_COMPARE_WITH_TIMEOUT(int(session.state()), int(DictationState::Error), 250);
        QCOMPARE(session.lastMessage(),
                 QStringLiteral("No words were read. Face the camera with your mouth in view, then try again."));
    }

    // A camera that fails before any words says so itself, however much the
    // mouth had moved.
    void aFailedCameraSaysWhy()
    {
        SettingsStore settings;
        settings.raw().clear();
        FakeAudioInput microphone;
        FakeAudioInput camera;
        FakeMediaController media;
        FakeDelivery delivery;
        ProviderRegistry registry;
        FakeSpeechTranscriber *lips = nullptr;
        registerFakeSpeechProvider(registry, &lips, providerKey(ProviderId::Local));
        DictationSession session(&settings, &microphone, &media, &delivery, &registry);
        session.setCamera(&camera);
        session.startListeningWith({.silent = true});
        QTRY_COMPARE_WITH_TIMEOUT(int(session.state()), int(DictationState::Listening), 250);
        emit camera.levelChanged(0.5f);
        emit camera.failed(QStringLiteral("The camera was unplugged."));
        QTRY_COMPARE_WITH_TIMEOUT(int(session.state()), int(DictationState::Error), 250);
        QCOMPARE(session.lastMessage(), QStringLiteral("The camera was unplugged."));
    }

    // Each follow-up to an edit is spoken or silent as it is asked for, with
    // the services that go with that.
    void aFollowUpMayChangeBetweenVoiceAndLips()
    {
        SettingsStore settings;
        settings.raw().clear();
        settings.edit([](AppSettings &draft) {
            draft.refinement.services.order = {QStringLiteral("openai")};
            return true;
        });
        FakeAudioInput microphone;
        FakeAudioInput camera;
        FakeMediaController media;
        FakeTargetProvider target;
        target.target.applicationId = QStringLiteral("org.kde.kate");
        target.target.selectedText = QStringLiteral("Meet on Wednesday.");
        target.target.selectionStart = 0;
        target.target.selectionEnd = 18;
        FakeDelivery delivery;
        ProviderRegistry registry;
        FakeSpeechTranscriber *listening = nullptr;
        FakeSpeechTranscriber *lips = nullptr;
        FakeRefiner *refiner = nullptr;
        registerFakeSpeechProvider(registry, &listening);
        registerFakeSpeechProvider(registry, &lips, providerKey(ProviderId::Local));
        registerFakeRefiner(registry, &refiner);
        DictationSession session(&settings, &microphone, &media, &target, &delivery, &registry);
        session.setCamera(&camera);

        int edits = 0;
        const auto edit = [&](bool silent) {
            microphone.started = camera.started = false;
            session.startListeningWith(edits == 0 ? RunOverrides{.spokenLanguage = QStringLiteral("de")} : RunOverrides{.silent = silent});
            QTRY_COMPARE(session.state(), DictationState::Listening);
            QCOMPARE(camera.started, silent);
            QCOMPARE(microphone.started, !silent);
            (silent ? lips : listening)->emitFinalText(QStringLiteral("make it Thursday"));
            session.stopListening();
            ++edits;
            QTRY_COMPARE(refiner->refineCalls, edits);
            refiner->emitCompletedText(QStringLiteral("Meet on Thursday."));
            QCOMPARE(session.state(), DictationState::Reviewing);
        };
        edit(false);
        edit(true);
        QCOMPARE(lips->lastLocalModel, lipReadingModel().id);
        QCOMPARE(lips->lastLanguage, QStringLiteral("en"));
        // Back to the microphone, in the language the edit began with.
        edit(false);
        QCOMPARE(listening->lastLanguage, QStringLiteral("de"));

        // One that comes to nothing leaves the edit as spoken as it was.
        session.startListeningWith({.silent = true});
        QTRY_COMPARE(session.state(), DictationState::Listening);
        QVERIFY(session.silent());
        session.cancel();
        QCOMPARE(session.state(), DictationState::Reviewing);
        QVERIFY(!session.silent());
    }
};

SPEECHER_TEST_SUITE(silent_dictation, SilentDictationTests)
#include "test_silent_dictation.moc"
