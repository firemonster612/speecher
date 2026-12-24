#include "common/test_suites.h"
#include "common/fake_platform.h"
#include "common/test_manifest_updater_access.h"
#include "common/transcription_fixtures.h"

#include "app/ApplicationController.h"
#include "app/IpcCommandHandler.h"
#include "core/SettingsStore.h"
#include "dictation/DictationSession.h"
#include "frontend/quick/host/QuickTranscription.h"
#include "transcribe/FileTranscriptionSession.h"
#include "transcribe/TranscribeQueue.h"

#include <QJsonDocument>
#include <QJsonObject>
#include <QLocalServer>
#include <QLocalSocket>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QUuid>

using namespace speecher;
using namespace speecher::test;

class UpdateRestartTests : public QObject {
    Q_OBJECT

private slots:
    void init()
    {
        SettingsStore().raw().clear();
    }

    // An update restart asked for mid-recording waits for the recording, and
    // the stop's reply still reaches its caller before the app goes away.
    void anUpdateRestartWaitsForARecordingToStop()
    {
        const auto platform = std::make_shared<FakePlatformComposition>(platformComposition());
        platform->audioInputs = [](QObject *parent) { return new test::FakeAudioInput(parent); };
        ApplicationController controller(true, platform);
        auto *updater = restartWatchableUpdater(controller);
        if (!updater) {
            QSKIP("Only the AppImage updater's restart can be watched without quitting");
        }
        controller.settings()->edit([](AppSettings &draft) {
            draft.setupCompleted = true;
            draft.recording.first = ServiceChoice{QStringLiteral("codex")};
            return true;
        });
        controller.providerRegistry()->registerSpeechProvider(
            {QStringLiteral("codex"), QStringLiteral("ChatGPT Codex")}, [](QObject *parent) {
                auto *codex = new test::FakeSpeechTranscriber(parent);
                codex->providerId = QStringLiteral("codex");
                codex->streamsFinals = true;
                codex->onStartAttempt = [codex] { codex->emitConnected(); };
                return codex;
            });
        QLocalServer server;
        QVERIFY(server.listen(QStringLiteral("spchr-u-%1").arg(QUuid::createUuid().toString(QUuid::Id128).left(12))));
        QTemporaryDir dir;

        ManifestUpdaterTestAccess::setState(*updater, UpdateController::State::ReadyToRestart);
        QLocalSocket startClient;
        startClient.connectToServer(server.fullServerName());
        QVERIFY(server.waitForNewConnection(2000));
        controller.ipcCommands()->handle({IpcCommand::RecordStart, {}, {dir.filePath(QStringLiteral("call.md"))}},
                                         server.nextPendingConnection());
        platform->microphoneAnswer(true);
        QTRY_VERIFY(controller.isRecording());
        QCOMPARE(updater->restartBlocker(), UpdateController::RestartBlocker::Recording);

        QLocalSocket *stopReply = nullptr;
        bool stopRepliedFirst = false;
        connect(updater, &UpdateController::openReleasePageRequested, this, [&] {
            stopRepliedFirst = stopReply && stopReply->state() != QLocalSocket::ConnectedState;
        });
        QSignalSpy restartAttempts(updater, &UpdateController::openReleasePageRequested);
        updater->installAndRestart();
        QCOMPARE(updater->state(), UpdateController::State::RestartPending);
        QVERIFY(restartAttempts.isEmpty());

        QLocalSocket stopClient;
        stopClient.connectToServer(server.fullServerName());
        QVERIFY(server.waitForNewConnection(2000));
        stopReply = server.nextPendingConnection();
        controller.ipcCommands()->handle({IpcCommand::RecordStop}, stopReply);
        QTRY_COMPARE(restartAttempts.count(), 1);
        QVERIFY(stopRepliedFirst);
        QTRY_VERIFY(stopClient.canReadLine());
        QVERIFY(QJsonDocument::fromJson(stopClient.readLine()).object().value(QStringLiteral("ok")).toBool());
    }

    // While a cancelled dictation can still be undone, only this process has
    // it: a restart waits for the offer to pass, also through the next start.
    void anUpdateRestartWaitsForAnUndo()
    {
        const auto platform = std::make_shared<FakePlatformComposition>(platformComposition());
        platform->audioInputs = [](QObject *parent) { return new test::FakeAudioInput(parent); };
        ApplicationController controller(true, platform);
        auto *updater = restartWatchableUpdater(controller);
        if (!updater) {
            QSKIP("Only the AppImage updater's restart can be watched without quitting");
        }
        controller.settings()->edit([](AppSettings &draft) {
            draft.setupCompleted = true;
            draft.speech.services.order = {QStringLiteral("claude")};
            return true;
        });
        controller.providerRegistry()->registerSpeechProvider(
            {QStringLiteral("claude"), QStringLiteral("Claude")},
            [](QObject *parent) { return new test::FakeSpeechTranscriber(parent); });
        DictationSession *session = controller.session();
        session->startListening();
        QTRY_COMPARE(session->state(), DictationState::Listening);
        auto *audio = static_cast<test::FakeAudioInput *>(controller.findChild<AudioInput *>());
        emit audio->levelChanged(0.5f);
        audio->pushAudio(QByteArray(32000, '\1'));

        ManifestUpdaterTestAccess::setState(*updater, UpdateController::State::ReadyToRestart);
        QSignalSpy restartAttempts(updater, &UpdateController::openReleasePageRequested);
        updater->installAndRestart();
        session->cancel();
        QCOMPARE(updater->state(), UpdateController::State::RestartPending);
        session->startListening();
        QTRY_COMPARE(session->state(), DictationState::Listening);
        QVERIFY(restartAttempts.isEmpty());
        emit audio->levelChanged(0.5f);
        audio->pushAudio(QByteArray(32000, '\1'));
        session->cancel();
        QVERIFY(restartAttempts.isEmpty());
        QTRY_COMPARE_WITH_TIMEOUT(restartAttempts.count(), 1, 10000);
    }

    // An update restart asked for while files are transcribed waits for the
    // batch to finish.
    void anUpdateRestartWaitsForAFileTranscription()
    {
        const auto platform = std::make_shared<FakePlatformComposition>(platformComposition());
        ApplicationController controller(true, platform);
        auto *updater = restartWatchableUpdater(controller);
        if (!updater) {
            QSKIP("Only the AppImage updater's restart can be watched without quitting");
        }
        controller.settings()->edit([](AppSettings &draft) { draft.setupCompleted = true; return true; });
        QTemporaryDir dir;
        const QString audio = dir.filePath(QStringLiteral("tone.wav"));
        writeWav(audio);
        RunOverrides run;
        run.speech = ServiceChoice{QStringLiteral("claude")};
        run.refinement = ServiceChoice{kNoRefinementProvider};
        QVERIFY(controller.fileTranscription()->start({audio}, run));
        QCOMPARE(updater->restartBlocker(), UpdateController::RestartBlocker::FileTranscription);

        ManifestUpdaterTestAccess::setState(*updater, UpdateController::State::ReadyToRestart);
        QSignalSpy restartAttempts(updater, &UpdateController::openReleasePageRequested);
        updater->installAndRestart();
        QCOMPARE(updater->state(), UpdateController::State::RestartPending);
        QVERIFY(restartAttempts.isEmpty());

        controller.fileTranscription()->cancel();
        QCOMPARE(restartAttempts.count(), 1);
    }

#ifdef Q_OS_LINUX
    // A restart that waited for a batch keeps waiting while a transcript the
    // batch made is only on screen, and goes once the Transcribe page exports
    // it or goes back to setup.
    void anUpdateRestartWaitsForAnUnsavedTranscript_data()
    {
        QTest::addColumn<QString>("release");
        QTest::newRow("export-one") << QStringLiteral("export-one");
        QTest::newRow("export-all") << QStringLiteral("export-all");
        QTest::newRow("back-to-setup") << QStringLiteral("back-to-setup");
    }

    void anUpdateRestartWaitsForAnUnsavedTranscript()
    {
        QFETCH(QString, release);
        const auto platform = std::make_shared<FakePlatformComposition>(platformComposition());
        ApplicationController controller(true, platform);
        auto *updater = restartWatchableUpdater(controller);
        if (!updater) {
            QSKIP("Only the AppImage updater's restart can be watched without quitting");
        }
        controller.settings()->edit([](AppSettings &draft) { draft.setupCompleted = true; return true; });
        controller.providerRegistry()->registerSpeechProvider(
            {QStringLiteral("claude"), QStringLiteral("Claude")}, [](QObject *parent) {
                auto *claude = new test::FakeSpeechTranscriber(parent);
                claude->onStartAttempt = [claude] { claude->emitFinalText(QStringLiteral("hello")); };
                return claude;
            });
        QTemporaryDir dir;
        const QString audio = dir.filePath(QStringLiteral("tone.wav"));
        writeWav(audio);
        TranscribeQueue &queue = *controller.transcribeQueue();
        queue.addFiles({audio});
        RunOverrides run;
        run.speech = ServiceChoice{QStringLiteral("claude")};
        run.refinement = ServiceChoice{kNoRefinementProvider};
        queue.setOverrides(run);
        queue.setOptions({TranscriptDestination::None});
        QVERIFY(queue.start());

        ManifestUpdaterTestAccess::setState(*updater, UpdateController::State::ReadyToRestart);
        QSignalSpy restartAttempts(updater, &UpdateController::openReleasePageRequested);
        updater->installAndRestart();
        QTRY_COMPARE(queue.step(), TranscribeQueue::Step::Export);
        QVERIFY(!queue.results().first().failed());
        QCOMPARE(updater->restartBlocker(), UpdateController::RestartBlocker::UnsavedTranscripts);
        QCOMPARE(updater->state(), UpdateController::State::RestartPending);
        QVERIFY(restartAttempts.isEmpty());

        QuickTranscription transcription(&controller);
        if (release == QStringLiteral("export-one")) {
            transcription.exportResult(0, QStringLiteral("text"),
                                       QUrl::fromLocalFile(dir.filePath(QStringLiteral("tone.txt"))));
        } else if (release == QStringLiteral("export-all")) {
            transcription.exportAll(QStringLiteral("text"), QUrl::fromLocalFile(dir.path()));
        } else {
            transcription.reset();
        }
        QCOMPARE(restartAttempts.count(), 1);
    }
#endif

private:
    // Outside an AppImage, the AppImage updater's restart opens the release
    // page instead, which a test can count. The other updaters quit or start
    // an installer.
    static ManifestUpdater *restartWatchableUpdater(ApplicationController &controller)
    {
        return controller.updates()->inherits("speecher::AppImageUpdater")
            ? static_cast<ManifestUpdater *>(controller.updates())
            : nullptr;
    }
};

SPEECHER_TEST_SUITE(update_restart, UpdateRestartTests)

#include "test_update_restart.moc"
