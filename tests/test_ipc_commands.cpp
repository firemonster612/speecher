#include "common/test_suites.h"
#include "common/fake_platform.h"

#include "app/ApplicationController.h"
#include "app/IpcCommandHandler.h"
#include "app/ProviderAvailability.h"
#include "app/SingleInstanceIpc.h"
#include "core/SettingsStore.h"
#include "core/history/HistoryStore.h"
#include "dictation/DictationSession.h"

#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLocalServer>
#include <QLocalSocket>
#include <QPointer>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QUuid>

#include <algorithm>

using namespace speecher;
using namespace speecher::test;

namespace {

// A connection to the controller's own IPC, as a command line would make.
void connectToController(QLocalSocket &socket, const QString &ipcName)
{
    socket.connectToServer(ipcName);
    QVERIFY(socket.waitForConnected(2000));
}

// The lines socket is written: waits for the expected ones, then briefly for
// any that should not follow.
QList<QJsonObject> linesWritten(QLocalSocket &socket, qsizetype expected)
{
    QList<QJsonObject> lines;
    const auto read = [&] {
        while (socket.canReadLine()) {
            lines << QJsonDocument::fromJson(socket.readLine()).object();
        }
        return lines.size() >= expected;
    };
    if (QTest::qWaitFor(read)) {
        QTest::qWait(200);
        read();
    }
    return lines;
}

QString uniqueControllerIpcName()
{
    return QStringLiteral("spchr-c-%1").arg(QUuid::createUuid().toString(QUuid::Id128).left(12));
}

} // namespace

class IpcCommandTests : public QObject {
    Q_OBJECT

private slots:
    void init()
    {
        SettingsStore().raw().clear();
    }

    void quitAsksTheAppToQuit()
    {
        const auto platform = std::make_shared<FakePlatformComposition>(platformComposition());
        ApplicationController controller(true, platform);
        QSignalSpy requested(&controller, &ApplicationController::quitRequested);
        controller.ipcCommands()->handle({IpcCommand::Quit}, nullptr);
        QCOMPARE(requested.count(), 1);
    }

    // The running app answers history from History: what holds every word,
    // newest first, of the kind asked.
    void historyCommandSearchesHistory()
    {
        const auto platform = std::make_shared<FakePlatformComposition>(platformComposition());
        ApplicationController controller(true, platform);
        controller.history()->clear({}, {}, true);
        const auto add = [&controller](HistoryKind kind, const QString &text, int minutesAgo) {
            HistoryEntry entry;
            entry.kind = kind;
            entry.stats.finishedAt = QDateTime::currentDateTime().addSecs(-60 * minutesAgo);
            entry.stats.appName = QStringLiteral("Slack");
            entry.kept = HistoryKeep::Text;
            entry.text = text;
            controller.history()->add(entry);
        };
        add(HistoryKind::Dictation, QStringLiteral("the retry loop again"), 3);
        add(HistoryKind::File, QStringLiteral("a retry in the interview"), 2);
        add(HistoryKind::Dictation, QStringLiteral("lunch at noon"), 1);

        QLocalServer server;
        QVERIFY(server.listen(QStringLiteral("spchr-h-%1").arg(QUuid::createUuid().toString(QUuid::Id128).left(12))));
        QLocalSocket client;
        client.connectToServer(server.fullServerName());
        QVERIFY(server.waitForNewConnection(2000));
        IpcRequest request{IpcCommand::History};
        request.history.text = QStringLiteral("retry");
        request.history.kind = QStringLiteral("dictation");
        controller.ipcCommands()->handle(request, server.nextPendingConnection());
        QVERIFY(client.waitForReadyRead(2000));

        const QJsonArray found = QJsonDocument::fromJson(client.readLine()).object()[u"history"].toArray();
        QCOMPARE(found.size(), 1);
        QCOMPARE(found.first()[u"text"].toString(), QStringLiteral("the retry loop again"));
        QCOMPARE(found.first()[u"app"].toString(), QStringLiteral("Slack"));
        QCOMPARE(found.first()[u"kind"].toString(), QStringLiteral("dictation"));
        controller.history()->clear({}, {}, true);
    }

    // The running app answers providers with the sign-ins it has seen.
    void providersCommandAnswersWithTheSignInsTheAppHasSeen()
    {
        const auto platform = std::make_shared<FakePlatformComposition>(platformComposition());
        ApplicationController controller(true, platform);
        controller.providerAvailability()->noteSignIn(QStringLiteral("codex"), false);

        QLocalServer server;
        QVERIFY(server.listen(QStringLiteral("spchr-p-%1").arg(QUuid::createUuid().toString(QUuid::Id128).left(12))));
        QLocalSocket client;
        client.connectToServer(server.fullServerName());
        QVERIFY(server.waitForNewConnection(2000));
        controller.ipcCommands()->handle({IpcCommand::Providers}, server.nextPendingConnection());
        QVERIFY(client.waitForReadyRead(2000));

        const QJsonObject answer = QJsonDocument::fromJson(client.readLine()).object();
        QVERIFY(answer.value(QStringLiteral("ok")).toBool());
        const QJsonArray reports =
            QJsonDocument::fromJson(answer.value(QStringLiteral("text")).toString().toUtf8()).array();
        const auto codex = std::find_if(reports.cbegin(), reports.cend(), [](const QJsonValue &report) {
            return report[QStringLiteral("id")] == QStringLiteral("codex")
                && report[QStringLiteral("role")] == QStringLiteral("speech");
        });
        QVERIFY(codex != reports.cend());
        QCOMPARE((*codex)[QStringLiteral("signedIn")], QJsonValue(false));
        QCOMPARE((*codex)[QStringLiteral("problem")], QJsonValue(QStringLiteral("Not signed in to ChatGPT.")));
    }

    void theControllerRefusesARequestItCannotServe_data()
    {
        QTest::addColumn<QByteArray>("requestBytes");
        QTest::addColumn<QByteArray>("responseBytes");
        // Byte for byte what the previous release answered: its command line
        // reads "Unknown command" as an instance older than the command.
        QTest::newRow("unknown command")
            << QByteArrayLiteral(R"({"command":"rewind"})" "\n")
            << QByteArrayLiteral(R"({"message":"Unknown command","ok":false,"state":"idle"})" "\n");
        QTest::newRow("unknown command with a field of another shape")
            << QByteArrayLiteral(R"({"command":"rewind","files":"x","spokenLanguage":"xx"})" "\n")
            << QByteArrayLiteral(R"({"message":"Unknown command","ok":false,"state":"idle"})" "\n");
        QTest::newRow("unknown output format")
            << QByteArrayLiteral(R"({"command":"toggle","outputFormat":"rtf"})" "\n")
            << QByteArrayLiteral(R"({"message":"Unknown output format","ok":false,"state":"idle"})" "\n");
        // The previous release left this unanswered until the client gave up.
        QTest::newRow("not JSON")
            << QByteArrayLiteral("toggle\n")
            << QByteArrayLiteral(R"({"message":"Invalid request","ok":false,"state":"idle"})" "\n");
    }

    void theControllerRefusesARequestItCannotServe()
    {
        QFETCH(QByteArray, requestBytes);
        QFETCH(QByteArray, responseBytes);
        const auto platform = std::make_shared<FakePlatformComposition>(platformComposition());
        platform->ipcName = uniqueControllerIpcName();
        ApplicationController controller(true, platform);
        QCOMPARE(controller.ipcCommands()->listen(), IpcListenResult::Listening);

        QLocalSocket client;
        connectToController(client, platform->ipcName);
        client.write(requestBytes);
        QTRY_VERIFY(client.canReadLine());
        QCOMPARE(client.readLine(), responseBytes);
    }

    // A launch listens before it builds the controller, so one that finds
    // Speecher running builds nothing. A request that comes before the
    // controller exists is answered once it takes the socket.
    void theControllerAnswersOnTheSocketItIsHanded()
    {
        const auto platform = std::make_shared<FakePlatformComposition>(platformComposition());
        platform->ipcName = uniqueControllerIpcName();
        auto ipc = std::make_unique<SingleInstanceIpc>(platform);
        QCOMPARE(ipc->listen(), IpcListenResult::Listening);
        QLocalSocket client;
        connectToController(client, platform->ipcName);
        client.write(QByteArrayLiteral("{\"command\":\"status\"}\n"));

        ApplicationController controller(true, platform, std::move(ipc));

        QTRY_VERIFY(client.canReadLine());
        const QJsonObject answer = QJsonDocument::fromJson(client.readLine()).object();
        QCOMPARE(answer.value(QStringLiteral("state")).toString(), QStringLiteral("idle"));
    }

    // The controller answers status on its own IPC with the recording, and
    // writes a watcher a line on each change of the dictation state. A
    // watcher's further commands are ignored: none doubles its lines or ends
    // its watch.
    void theControllerWritesItsStatusToWatchers()
    {
        const auto platform = std::make_shared<FakePlatformComposition>(platformComposition());
        platform->ipcName = uniqueControllerIpcName();
        platform->audioInputs = [](QObject *parent) {
            auto *microphone = new test::FakeAudioInput(parent);
            microphone->startResult = false;
            return microphone;
        };
        ApplicationController controller(true, platform);
        QCOMPARE(controller.ipcCommands()->listen(), IpcListenResult::Listening);

        QLocalSocket status;
        connectToController(status, platform->ipcName);
        status.write(QByteArrayLiteral("{\"command\":\"status\"}\n"));
        QTRY_VERIFY(status.canReadLine());
        const QJsonObject answer = QJsonDocument::fromJson(status.readLine()).object();
        QCOMPARE(answer.value(QStringLiteral("state")).toString(), QStringLiteral("idle"));
        QCOMPARE(answer.value(QStringLiteral("recording"))[QStringLiteral("recording")], QJsonValue(false));

        QLocalSocket watcher;
        connectToController(watcher, platform->ipcName);
        watcher.write(QByteArrayLiteral("{\"command\":\"watchStatus\"}\n{\"command\":\"watchStatus\"}\n"));
        QTRY_VERIFY(watcher.canReadLine());
        watcher.write(QByteArrayLiteral("{\"command\":\"status\"}\n"));
        // The microphone fails the session as it starts.
        controller.session()->startListening();
        QTRY_COMPARE(controller.session()->stateName(), QStringLiteral("error"));

        QStringList states;
        for (const QJsonObject &line : linesWritten(watcher, 2)) {
            states << line.value(QStringLiteral("state")).toString();
        }
        QCOMPARE(states, QStringList({QStringLiteral("idle"), QStringLiteral("starting"), QStringLiteral("error")}));
        QCOMPARE(watcher.state(), QLocalSocket::ConnectedState);
    }

    // A recording's stream changing writes a watcher one line, and audio
    // lost past the buffer one more, however many chunks it goes on losing.
    void aRecordingWritesWatchersALinePerStreamChange()
    {
        const auto platform = std::make_shared<FakePlatformComposition>(platformComposition());
        platform->ipcName = uniqueControllerIpcName();
        QPointer<test::FakeAudioInput> microphone;
        platform->audioInputs = [&microphone](QObject *parent) {
            microphone = new test::FakeAudioInput(parent);
            return microphone.data();
        };
        ApplicationController controller(true, platform);
        controller.settings()->edit([](AppSettings &draft) {
            draft.setupCompleted = true;
            draft.recording.first = ServiceChoice{QStringLiteral("codex")};
            return true;
        });
        QPointer<test::FakeSpeechTranscriber> codex;
        controller.providerRegistry()->registerSpeechProvider(
            {QStringLiteral("codex"), QStringLiteral("ChatGPT Codex")}, [&codex](QObject *parent) {
                codex = new test::FakeSpeechTranscriber(parent);
                codex->providerId = QStringLiteral("codex");
                codex->streamsFinals = true;
                codex->onStartAttempt = [codex = codex.data()] { codex->emitConnected(); };
                return codex.data();
            });
        QCOMPARE(controller.ipcCommands()->listen(), IpcListenResult::Listening);
        QTemporaryDir dir;

        QLocalSocket start;
        connectToController(start, platform->ipcName);
        start.write(QJsonDocument(QJsonObject{{QStringLiteral("command"), QStringLiteral("recordStart")},
                                              {QStringLiteral("files"),
                                               QJsonArray{dir.filePath(QStringLiteral("call.md"))}}})
                        .toJson(QJsonDocument::Compact)
                    + '\n');
        QTRY_VERIFY(platform->microphoneAnswer);
        platform->microphoneAnswer(true);
        QTRY_VERIFY(start.canReadLine());
        QVERIFY(controller.isRecording());

        QLocalSocket watcher;
        connectToController(watcher, platform->ipcName);
        watcher.write(QByteArrayLiteral("{\"command\":\"watchStatus\"}\n"));
        QCOMPARE(linesWritten(watcher, 1).size(), 1);
        const auto stream = [](const QJsonObject &line) {
            return line.value(QStringLiteral("recording"))[QStringLiteral("streams")][0];
        };

        // The stream drops and does not come back.
        codex->onStartAttempt = nullptr;
        codex->emitFailure(QStringLiteral("Connection reset"), true, SpeechPhase::Streaming,
                           ProviderFailureKind::Network);
        const QList<QJsonObject> dropped = linesWritten(watcher, 1);
        QCOMPARE(dropped.size(), 1);
        QCOMPARE(stream(dropped.first())[QStringLiteral("state")], QJsonValue(QStringLiteral("reconnecting")));

        // Ten minutes wait for it, in ten-second chunks; the four past them
        // each lose audio.
        const QByteArray tenSeconds(10 * 16000 * 2, '\0');
        for (int chunk = 0; chunk < 64; ++chunk) {
            microphone->pushAudio(tenSeconds);
        }
        const QList<QJsonObject> losing = linesWritten(watcher, 1);
        QCOMPARE(losing.size(), 1);
        QVERIFY(stream(losing.first())[QStringLiteral("lostAudioMs")].toInteger() > 0);
    }

    // A meetings start whose command line stopped waiting, and so reported a
    // failure, leaves nothing recording and no file once the stream connects.
    void aRecordStartNoOneWaitsForIsDiscarded()
    {
        const auto platform = std::make_shared<FakePlatformComposition>(platformComposition());
        platform->audioInputs = [](QObject *parent) { return new test::FakeAudioInput(parent); };
        ApplicationController controller(true, platform);
        controller.settings()->edit([](AppSettings &draft) {
            draft.setupCompleted = true;
            draft.recording.first = ServiceChoice{QStringLiteral("codex")};
            return true;
        });
        bool connected = false;
        controller.providerRegistry()->registerSpeechProvider(
            {QStringLiteral("codex"), QStringLiteral("ChatGPT Codex")}, [&connected](QObject *parent) {
                auto *codex = new test::FakeSpeechTranscriber(parent);
                codex->providerId = QStringLiteral("codex");
                codex->streamsFinals = true;
                codex->onStartAttempt = [codex, &connected] {
                    codex->emitConnected();
                    connected = true;
                };
                return codex;
            });
        QTemporaryDir dir;
        const QString path = dir.filePath(QStringLiteral("call.md"));

        controller.ipcCommands()->handle({IpcCommand::RecordStart, {}, {path}}, nullptr);
        platform->microphoneAnswer(true);
        QTRY_VERIFY(connected);
        QVERIFY(!controller.isRecording());
        QVERIFY(!QFileInfo::exists(path));
    }
};

SPEECHER_TEST_SUITE(ipc_commands, IpcCommandTests)

#include "test_ipc_commands.moc"
