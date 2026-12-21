#include "common/test_suites.h"
#include "common/fake_platform.h"
#include "common/transcription_fixtures.h"

#include "app/ApplicationController.h"
#include "app/IpcCommandHandler.h"
#include "app/TrayIcon.h"
#include "core/SettingsStore.h"
#include "core/history/HistoryStore.h"
#include "dictation/DictationSession.h"
#include "frontend/quick/host/QuickFrontEnd.h"
#include "recording/RecordingSession.h"
#include "transcribe/FileTranscriptionSession.h"
#include "transcribe/TranscribeQueue.h"

#include <QPointer>
#include <QScopeGuard>
#include <QTemporaryDir>

using namespace speecher;
using namespace speecher::test;

// A dictation's or recording's start, from the request to what it hears first.
class CaptureStartTests : public QObject {
    Q_OBJECT

private slots:
    void init()
    {
        SettingsStore().raw().clear();
    }

    // A start waiting for the microphone (macOS asks the first time) shows
    // as starting and a second toggle cancels it: the grant that comes after
    // starts nothing.
    void recordingPermissionWaitCanBeCancelled()
    {
        const auto platform = std::make_shared<FakePlatformComposition>(platformComposition());
        platform->audioInputs = [](QObject *parent) { return new test::FakeAudioInput(parent); };
        ApplicationController controller(true, platform);
        controller.settings()->setRecordingConsentNoticeShown(true);
        controller.toggleRecording();
        QVERIFY(platform->microphoneAnswer);
        QVERIFY(controller.recordingStartPending());
        QCOMPARE(controller.recording()->phase(), RecordingSession::Phase::Off);
        controller.toggleRecording();
        QVERIFY(!controller.recordingStartPending());
        const auto lateGrant = platform->microphoneAnswer;
        lateGrant(true);
        QCOMPARE(controller.recording()->phase(), RecordingSession::Phase::Off);
    }

#ifdef Q_OS_MACOS
    // Each dictation logs the macOS default input volume once it listens.
    void listeningLogsTheInputVolume()
    {
        const auto platform = std::make_shared<FakePlatformComposition>(platformComposition());
        platform->audioInputs = [](QObject *parent) { return new FakeAudioInput(parent); };
        platform->volume = 0.4f;
        ApplicationController controller(true, platform);
        SettingsStore *settings = controller.settings();
        const bool setupCompleted = settings->dictationSnapshot().setupCompleted;
        const auto restore = qScopeGuard([&] {
            settings->edit([&](AppSettings &draft) { draft.setupCompleted = setupCompleted; return true; });
        });
        settings->edit([](AppSettings &draft) { draft.setupCompleted = true; return true; });
        FakeSpeechTranscriber *speech = nullptr;
        registerFakeSpeechProvider(*controller.providerRegistry(), &speech);
        QTest::ignoreMessage(QtInfoMsg, "macOS default input volume=40%");
        controller.session()->startListening();
        QTRY_COMPARE(controller.session()->state(), DictationState::Listening);
        controller.cancel();
    }
#endif

    // A dictation goes on once the popup's first frame is on screen: the
    // front end hands the session's show to the popup and its answer back.
    void thePopupsFirstFrameLetsADictationListen()
    {
        const auto platform = std::make_shared<FakePlatformComposition>(platformComposition());
        platform->audioInputs = [](QObject *parent) { return new FakeAudioInput(parent); };
        ApplicationController controller(true, platform);
        SettingsStore *settings = controller.settings();
        const auto restore = qScopeGuard([] { DictationSession::setPopupPaintFallbackMs(50); });
        settings->edit([](AppSettings &draft) { draft.setupCompleted = true; return true; });
        FakeSpeechTranscriber *speech = nullptr;
        registerFakeSpeechProvider(*controller.providerRegistry(), &speech);
        // Without the popup's answer, startup would only go on after this.
        DictationSession::setPopupPaintFallbackMs(60000);
        TrayIcon tray(&controller);
        QuickFrontEnd ui(&controller, &tray);

        controller.session()->startListening();

        QTRY_COMPARE(controller.session()->state(), DictationState::Listening);
        controller.cancel();
    }

    void dictationAndFileTranscriptionExcludeEachOther()
    {
        const auto platform = std::make_shared<FakePlatformComposition>(platformComposition());
        ApplicationController controller(true, platform);
        controller.settings()->edit([](AppSettings &draft) { draft.setupCompleted = true; return true; });
        QTemporaryDir dir;
        const QString audio = dir.filePath(QStringLiteral("tone.wav"));
        writeWav(audio);
        RunOverrides run;
        run.speech = ServiceChoice{QStringLiteral("claude")};
        run.refinement = ServiceChoice{kNoRefinementProvider};
        TranscribeQueue queue(controller.settings(), controller.providerRegistry(), controller.fileTranscription(),
                              [&controller] { return controller.fileTranscriptionRefusal(); });
        queue.addFiles({audio});
        queue.setOverrides(run);

        // A batch in flight turns the dictation shortcut away.
        QVERIFY(queue.start());
        controller.toggle();
        QVERIFY(!platform->microphoneAnswer);
        controller.fileTranscription()->cancel();

        // A dictation waiting on the microphone turns a batch away.
        controller.toggle();
        QVERIFY(platform->microphoneAnswer);
        QVERIFY(!queue.start());
        QVERIFY(!queue.problem().isEmpty());
        controller.stopListening();
    }

    // A fresh profile on a daemon with no front end has no setup assistant to
    // finish, so dictation and recording go on to ask for the microphone.
    void freshProfileWithoutFrontEndSkipsSetup()
    {
        const auto platform = std::make_shared<FakePlatformComposition>(platformComposition());
        ApplicationController controller(true, platform);
        controller.settings()->edit([](AppSettings &draft) { draft.setupCompleted = false; return true; });

        controller.startListening();
        QVERIFY(platform->microphoneAnswer);
        controller.stopListening();

        platform->microphoneAnswer = nullptr;
        QTemporaryDir dir;
        IpcRequest recordStart{IpcCommand::RecordStart, {}, {dir.filePath(QStringLiteral("take.wav"))}};
        recordStart.microphoneOnly = true;
        controller.ipcCommands()->handle(recordStart, nullptr);
        QVERIFY(platform->microphoneAnswer);
    }

    // A line the file takes while the recording still starts belongs to it:
    // its History Entry gets the line once the start finishes. A start that
    // fails takes its lines with it, so the next recording has only its own.
    void linesWrittenWhileARecordingStartsGoToItsEntry()
    {
        const auto platform = std::make_shared<FakePlatformComposition>(platformComposition());
        platform->audioInputs = [](QObject *parent) { return new test::FakeAudioInput(parent); };
        platform->systemAudioInputs = [](QObject *parent) { return new test::FakeAudioInput(parent); };
        ApplicationController controller(true, platform);
        controller.settings()->edit([](AppSettings &draft) {
            draft.setupCompleted = true;
            draft.speech.services.order = {QStringLiteral("codex")};
            draft.history.keeps = HistoryKeep::Text;
            return true;
        });
        // One stream for the microphone and one for system audio; until the
        // second connects, the first already writes lines.
        QList<QPointer<test::FakeSpeechTranscriber>> streams;
        controller.providerRegistry()->registerSpeechProvider(
            {QStringLiteral("codex"), QStringLiteral("ChatGPT Codex")}, [&streams](QObject *parent) {
                auto *codex = new test::FakeSpeechTranscriber(parent);
                codex->providerId = QStringLiteral("codex");
                codex->streamsFinals = true;
                codex->onStartAttempt = [codex, &streams] { streams.append(codex); };
                return codex;
            });
        QTemporaryDir dir;
        const auto startWithOneStreamConnected = [&](const QString &name) {
            streams.clear();
            controller.startRecording({dir.filePath(name), {}}, [](const QString &) {});
            platform->microphoneAnswer(true);
            QTRY_COMPARE(streams.size(), 2);
            streams.first()->emitConnected();
            QCOMPARE(controller.recording()->phase(), RecordingSession::Phase::Starting);
        };

        startWithOneStreamConnected(QStringLiteral("failed.md"));
        streams.first()->emitFinalText(QStringLiteral("Lost with the start."));
        controller.recording()->stop();
        QCOMPARE(controller.recording()->phase(), RecordingSession::Phase::Off);

        startWithOneStreamConnected(QStringLiteral("call.md"));
        streams.first()->emitFinalText(QStringLiteral("Said while it started."));
        streams.last()->emitConnected();
        QVERIFY(controller.isRecording());
        streams.first()->emitFinalText(QStringLiteral("Said once it ran."));

        QStringList texts;
        for (const HistoryLine &line : controller.history()->lines(controller.recordingHistoryId())) {
            texts.append(line.text);
        }
        QCOMPARE(texts, (QStringList{QStringLiteral("Said while it started."), QStringLiteral("Said once it ran.")}));
        controller.recording()->stop();
        QTRY_COMPARE(controller.recording()->phase(), RecordingSession::Phase::Off);
    }
};

SPEECHER_TEST_SUITE(capture_start, CaptureStartTests)

#include "test_capture_start.moc"
