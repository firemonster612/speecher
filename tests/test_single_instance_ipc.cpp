#include "common/test_suites.h"
#include "app/CliClient.h"
#include "app/CompositionSockets.h"
#include "app/ProvidersCommand.h"
#include "app/SingleInstanceIpc.h"
#include "core/SettingsStore.h"
#include "platform/PopupPositioner.h"
#include "platform/PopupSurface.h"
#include "recording/RecordingPresentation.h"
#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLocalServer>
#include <QLocalSocket>
#include <QMutex>
#include <QScopeGuard>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QThread>
#include <QUuid>
#include <iostream>
#include <memory>
#include <sstream>
#ifdef Q_OS_WIN
#include <QSemaphore>
#include <functional>
#endif
#ifdef Q_OS_LINUX
#include <unistd.h>
#endif

#include <iostream>
#include <sstream>

using namespace speecher;

class FakeSingleInstancePlatform final : public SingleInstancePlatform {
public:
    FakeSingleInstancePlatform(QString listenName, QStringList candidates = {}, QString detachedPath = {})
        : m_listenName(std::move(listenName))
        , m_candidates(candidates.isEmpty() ? QStringList{m_listenName} : std::move(candidates))
        , m_detachedPath(detachedPath.isEmpty() ? QCoreApplication::applicationFilePath() : std::move(detachedPath))
    {
    }

    QString ipcListenName() const override
    {
        return m_listenName;
    }

    QStringList ipcConnectCandidates() const override
    {
#ifdef Q_OS_WIN
        if (beforeCandidates) beforeCandidates();
#endif
        return m_candidates;
    }
#ifdef Q_OS_WIN
    std::function<void()> beforeCandidates;
#endif

    QString detachedExecutablePath() const override
    {
        return m_detachedPath;
    }

private:
    QString m_listenName;
    QStringList m_candidates;
    QString m_detachedPath;
};

class FakePopupPositioner final : public PopupPositioner {
public:
    explicit FakePopupPositioner(QObject *parent = nullptr)
        : PopupPositioner(parent)
    {
    }

    void positionBottomCenter(PopupSurface &) override
    {
    }
};

static QString uniqueIpcName(const QString &suffix = {})
{
    // Keep names short: on macOS the socket lives under the deep $TMPDIR and
    // the whole path must fit sun_path's 104 bytes.
    QString name = QStringLiteral("spchr-t-%1")
                       .arg(QUuid::createUuid().toString(QUuid::Id128).left(12));
    if (!suffix.isEmpty()) {
        name += QStringLiteral("-") + suffix;
    }
    return name;
}

// What a command line prints, readable from another thread while it runs,
// as a std::ostringstream is not.
class SharedOutput final : public std::streambuf {
public:
    QString text() const
    {
        const QMutexLocker lock(&m_mutex);
        return QString::fromStdString(m_text);
    }

protected:
    // With no buffer of its own, every write comes through these two.
    int_type overflow(int_type character) override
    {
        if (!traits_type::eq_int_type(character, traits_type::eof())) {
            const QMutexLocker lock(&m_mutex);
            m_text.push_back(traits_type::to_char_type(character));
        }
        return traits_type::not_eof(character);
    }

    std::streamsize xsputn(const char *text, std::streamsize count) override
    {
        const QMutexLocker lock(&m_mutex);
        m_text.append(text, count);
        return count;
    }

private:
    mutable QMutex m_mutex;
    std::string m_text;
};

// Runs decision as the command line does, on a thread of its own as a
// separate process would, so this thread can answer for the instance. What
// it prints lands in out and err, read once it finishes unless they write to
// a SharedOutput, and its exit status in exitCode.
static std::unique_ptr<QThread> startCommandLine(const CommandLineDecision &decision,
                                                 const std::shared_ptr<const SingleInstancePlatform> &platform,
                                                 std::ostream &out,
                                                 std::ostream &err,
                                                 int &exitCode)
{
    std::unique_ptr<QThread> thread(QThread::create([decision, platform, &out, &err, &exitCode] {
        std::streambuf *const stdoutBuffer = std::cout.rdbuf(out.rdbuf());
        std::streambuf *const stderrBuffer = std::cerr.rdbuf(err.rdbuf());
        exitCode = runCliCommand(decision, platform);
        std::cout.rdbuf(stdoutBuffer);
        std::cerr.rdbuf(stderrBuffer);
    }));
    thread->start();
    return thread;
}

static CommandLineDecision statusDecision(IpcCommand command, bool json)
{
    CommandLineDecision decision;
    decision.mode = LaunchMode::RunCli;
    decision.ipcCommand = command;
    decision.json = json;
    return decision;
}

static QString stateOfLine(const QByteArray &line)
{
    return QJsonDocument::fromJson(line).object().value(QStringLiteral("state")).toString();
}

class SingleInstanceIpcTests : public QObject {
    Q_OBJECT

private slots:
#ifdef Q_OS_WIN
    void simultaneousStartupElectsOneOwner()
    {
        const QString name = uniqueIpcName();
        auto firstPlatform = std::make_shared<FakeSingleInstancePlatform>(name);
        auto secondPlatform = std::make_shared<FakeSingleInstancePlatform>(name);
        QSemaphore firstChecked, continueFirst, firstDone, secondDone, exitThreads;
        bool firstListening = false;
        bool secondListening = false;
        firstPlatform->beforeCandidates = [&] {
            // Stop between the connection probe and creation of the pipe.
            firstChecked.release();
            continueFirst.acquire();
        };
        std::unique_ptr<QThread> first(QThread::create([&] {
            SingleInstanceIpc ipc(firstPlatform);
            firstListening = ipc.listen() == IpcListenResult::Listening;
            firstDone.release();
            exitThreads.acquire();
        }));
        std::unique_ptr<QThread> second(QThread::create([&] {
            SingleInstanceIpc ipc(secondPlatform);
            secondListening = ipc.listen() == IpcListenResult::Listening;
            secondDone.release();
            exitThreads.acquire();
        }));
        const auto cleanup = qScopeGuard([&] {
            continueFirst.release();
            exitThreads.release(2);
            first->wait();
            second->wait();
        });
        first->start();
        QVERIFY(firstChecked.tryAcquire(1, 5000));
        second->start();
        QVERIFY(secondDone.tryAcquire(1, 5000));
        continueFirst.release();
        QVERIFY(firstDone.tryAcquire(1, 5000));
        QCOMPARE(int(firstListening) + int(secondListening), 1);
    }
#endif

    void singleInstanceIpcDoesNotStealLiveSocket()
    {
        const QString name = uniqueIpcName();
        QLocalServer::removeServer(name);
        QLocalServer existing;
        QVERIFY(existing.listen(name));

        const auto platform = std::make_shared<FakeSingleInstancePlatform>(name);
        SingleInstanceIpc second(platform);
        QString error;
        QCOMPARE(second.listen(&error), IpcListenResult::AnotherInstance);
        QVERIFY(error.contains(name));

        QLocalSocket socket;
        socket.connectToServer(name);
        QVERIFY(socket.waitForConnected(500));

        existing.close();
        QLocalServer::removeServer(name);
    }

    void singleInstanceIpcRefusesActiveLegacyCandidate()
    {
        const QString listenName = uniqueIpcName(QStringLiteral("stable"));
        const QString legacyName = uniqueIpcName(QStringLiteral("legacy"));
        QLocalServer::removeServer(listenName);
        QLocalServer::removeServer(legacyName);
        QLocalServer existing;
        QVERIFY(existing.listen(legacyName));

        const auto platform = std::make_shared<FakeSingleInstancePlatform>(
            listenName,
            QStringList{listenName, legacyName});
        SingleInstanceIpc second(platform);
        QString error;
        QCOMPARE(second.listen(&error), IpcListenResult::AnotherInstance);
        QVERIFY(error.contains(legacyName));

        QLocalSocket socket;
        socket.connectToServer(legacyName);
        QVERIFY(socket.waitForConnected(500));

        existing.close();
        QLocalServer::removeServer(listenName);
        QLocalServer::removeServer(legacyName);
    }

#ifdef Q_OS_LINUX
    // The socket's folder is this user's alone, unlike the shared /tmp.
    void theSocketsFolderIsTheUsersAlone()
    {
        const QFileInfo folder(QFileInfo(SingleInstanceIpc::socketName({})).absolutePath());
        QCOMPARE(folder.ownerId(), uint(getuid()));
        const QFile::Permissions openToOthers = QFile::ReadGroup | QFile::WriteGroup | QFile::ExeGroup
            | QFile::ReadOther | QFile::WriteOther | QFile::ExeOther;
        QCOMPARE((folder.permissions() & openToOthers).toInt(), 0);
    }

    // Without a runtime directory of the user's alone, Speecher doesn't
    // listen, rather than put its socket in the shared /tmp.
    void noPrivateRuntimeDirectoryMeansNoSocket()
    {
        if (getuid() == 0) {
            QSKIP("Root owns the folder that stands in for another user's");
        }
        // Root's /, which Qt's fallback under $TMPDIR can't be made in either.
        const QByteArray runtime = qgetenv("XDG_RUNTIME_DIR");
        const QByteArray temporary = qgetenv("TMPDIR");
        qputenv("SPEECHER_INSTANCE", uniqueIpcName().toUtf8());
        qputenv("XDG_RUNTIME_DIR", "/");
        qputenv("TMPDIR", "/");
        const auto restore = qScopeGuard([runtime, temporary] {
            qunsetenv("SPEECHER_INSTANCE");
            qputenv("XDG_RUNTIME_DIR", runtime);
            temporary.isNull() ? qunsetenv("TMPDIR") : qputenv("TMPDIR", temporary);
        });
        SingleInstanceIpc ipc;
        QString error;

        QCOMPARE(ipc.listen(&error), IpcListenResult::Failed);

        QVERIFY(error.contains(QStringLiteral("No folder private to this user")));
    }

    // A command run without $XDG_RUNTIME_DIR, from cron say, looks in
    // systemd's /run/user/<uid>, where the desktop session's Speecher listens.
    void aCommandWithoutTheRuntimeVariableLooksInTheSessionsFolder()
    {
        const QString session = QStringLiteral("/run/user/%1").arg(getuid());
        if (!QFileInfo(session).isDir()) {
            QSKIP("No systemd session folder here");
        }
        const QByteArray runtime = qgetenv("XDG_RUNTIME_DIR");
        qunsetenv("XDG_RUNTIME_DIR");
        const auto restore = qScopeGuard([runtime] { qputenv("XDG_RUNTIME_DIR", runtime); });

        QCOMPARE(QFileInfo(SingleInstanceIpc::socketName({})).absolutePath(), session);
    }

    // A Speecher from before the socket moved there listens in /tmp, and a
    // command still reaches it.
    void aCommandReachesASpeecherOnThePreviousSocket()
    {
        qputenv("SPEECHER_INSTANCE", uniqueIpcName().toUtf8());
        const auto restore = qScopeGuard([] { qunsetenv("SPEECHER_INSTANCE"); });
        QLocalServer older;
        QVERIFY(older.listen(appSocketName()));

        IpcResponse response;
        QCOMPARE(SingleInstanceIpc::sendRequest({IpcCommand::Status}, &response, 75), IpcCommandResult::NoResponse);
    }
#endif

#ifdef Q_OS_WIN
    // The pipe is named from the account's SID, so another account with the
    // same user name (MACHINE\alice and DOMAIN\alice) gets a pipe of its own.
    void thePipeNameDoesNotFollowTheUserName()
    {
        const QString pipe = appSocketName();
        const QByteArray user = qgetenv("USERNAME");
        qputenv("USERNAME", "someone-else");
        const auto restore = qScopeGuard([user] { qputenv("USERNAME", user); });

        QCOMPARE(appSocketName(), pipe);
    }

    // A Speecher from before listens on the pipe named from the user name,
    // and a command still reaches it.
    void aCommandReachesASpeecherOnTheUserNamePipe()
    {
        qputenv("SPEECHER_INSTANCE", uniqueIpcName().toUtf8());
        const auto restore = qScopeGuard([] { qunsetenv("SPEECHER_INSTANCE"); });
        QLocalServer older;
        QVERIFY(older.listen(legacyAppSocketName()));

        IpcResponse response;
        QCOMPARE(SingleInstanceIpc::sendRequest({IpcCommand::Status}, &response, 75), IpcCommandResult::NoResponse);
    }
#endif

    void singleInstanceIpcRemovesStaleSocketFile()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString name = dir.filePath(QStringLiteral("stale.sock"));
        QFile stale(name);
        QVERIFY(stale.open(QIODevice::WriteOnly));
        stale.close();
        QVERIFY(QFileInfo::exists(name));

        const auto platform = std::make_shared<FakeSingleInstancePlatform>(name);
        SingleInstanceIpc ipc(platform);
        QString error;
        QVERIFY2(ipc.listen(&error) == IpcListenResult::Listening, qPrintable(error));

        QLocalSocket socket;
        socket.connectToServer(name);
        QVERIFY(socket.waitForConnected(500));

        QLocalServer::removeServer(name);
    }

    void singleInstanceIpcReportsConnectedServerWithoutResponse()
    {
        const QString name = uniqueIpcName();
        QLocalServer::removeServer(name);
        QLocalServer existing;
        QVERIFY(existing.listen(name));

        const auto platform = std::make_shared<FakeSingleInstancePlatform>(name);
        IpcResponse response;
        QString error;
        const IpcCommandResult result =
            SingleInstanceIpc::sendRequest({IpcCommand::Toggle}, &response, 75, platform, &error);
        QCOMPARE(result, IpcCommandResult::NoResponse);
        QVERIFY(error.contains(QStringLiteral("did not respond")));

        existing.close();
        QLocalServer::removeServer(name);
    }

    void singleInstanceIpcBuffersFragmentedRequests()
    {
        const QString name = uniqueIpcName();
        QLocalServer::removeServer(name);
        const auto platform = std::make_shared<FakeSingleInstancePlatform>(name);
        SingleInstanceIpc ipc(platform);
        QCOMPARE(ipc.listen(), IpcListenResult::Listening);
        QSignalSpy commands(&ipc, &SingleInstanceIpc::requestReceived);

        QLocalSocket socket;
        socket.connectToServer(name);
        QVERIFY(socket.waitForConnected(500));
        socket.write(QByteArrayLiteral("{\"command\":\"tog"));
        socket.flush();
        QCoreApplication::processEvents();
        QCOMPARE(commands.count(), 0);

        socket.write(QByteArrayLiteral("gle\"}\n"));
        socket.flush();
        QTRY_COMPARE(commands.count(), 1);
        QCOMPARE(commands.first().at(0).value<IpcRequest>().command, IpcCommand::Toggle);
    }

    // An older client can send a request and only later its newline. The
    // request is read as soon as it is whole; the newline is not a request.
    void singleInstanceIpcIgnoresALateNewline()
    {
        const QString name = uniqueIpcName();
        QLocalServer::removeServer(name);
        const auto platform = std::make_shared<FakeSingleInstancePlatform>(name);
        SingleInstanceIpc ipc(platform);
        QCOMPARE(ipc.listen(), IpcListenResult::Listening);
        QSignalSpy commands(&ipc, &SingleInstanceIpc::requestReceived);
        QSignalSpy refusals(&ipc, &SingleInstanceIpc::requestRefused);

        QLocalSocket socket;
        socket.connectToServer(name);
        QVERIFY(socket.waitForConnected(500));
        socket.write(QByteArrayLiteral("{\"command\":\"recordStart\"}"));
        socket.flush();
        QTRY_COMPARE(commands.count(), 1);
        // Frames on one socket are handled in order, so once the next
        // command arrives the newline before it has been handled.
        socket.write(QByteArrayLiteral("\n{\"command\":\"stop\"}\n"));
        socket.flush();
        QTRY_COMPARE(commands.count(), 2);
        QCOMPARE(refusals.count(), 0);
    }

    void singleInstanceIpcReadsTwoFramedCommands()
    {
        const QString name = uniqueIpcName();
        QLocalServer::removeServer(name);
        const auto platform = std::make_shared<FakeSingleInstancePlatform>(name);
        SingleInstanceIpc ipc(platform);
        QCOMPARE(ipc.listen(), IpcListenResult::Listening);
        QSignalSpy commands(&ipc, &SingleInstanceIpc::requestReceived);

        QLocalSocket socket;
        socket.connectToServer(name);
        QVERIFY(socket.waitForConnected(500));
        socket.write(QByteArrayLiteral("{\"command\":\"start\"}\n{\"command\":\"stop\"}\n"));
        socket.flush();
        QTRY_COMPARE(commands.count(), 2);
        QCOMPARE(commands.at(0).at(0).value<IpcRequest>().command, IpcCommand::Start);
        QCOMPARE(commands.at(1).at(0).value<IpcRequest>().command, IpcCommand::Stop);
    }

    // A request and its answer as the previous release wrote them, byte for
    // byte, and what each means. Peers from either release must keep
    // understanding each other.
    void previousReleaseBytes_data()
    {
        QTest::addColumn<QByteArray>("requestBytes");
        QTest::addColumn<IpcRequest>("request");
        QTest::addColumn<QByteArray>("responseBytes");
        QTest::addColumn<IpcResponse>("response");

        IpcResponse echoed{true, QStringLiteral("starting"), {}};
        echoed.writingProfile = QStringLiteral("ai_coding");
        echoed.spokenLanguage = QStringLiteral("de");
        QTest::newRow("toggle with --format, --profile and --language")
            << QByteArrayLiteral(R"({"command":"toggle","outputFormat":"html","spokenLanguage":"de",)"
                                 R"("writingProfile":"ai_coding"})" "\n")
            << IpcRequest{IpcCommand::Toggle,
                          {.writingProfile = QStringLiteral("ai_coding"),
                           .spokenLanguage = QStringLiteral("de"),
                           .outputFormat = OutputFormat::Html}}
            << QByteArrayLiteral(R"({"message":null,"ok":true,"spokenLanguage":"de","state":"starting",)"
                                 R"("writingProfile":"ai_coding"})" "\n")
            << echoed;
        IpcResponse silent{true, QStringLiteral("starting"), {}};
        silent.silent = true;
        QTest::newRow("toggle with --silent")
            << QByteArrayLiteral(R"({"command":"toggle","silent":true})" "\n")
            << IpcRequest{IpcCommand::Toggle, {.silent = true}}
            << QByteArrayLiteral(R"({"message":null,"ok":true,"silent":true,"state":"starting"})" "\n")
            << silent;
        QTest::newRow("transcribe")
            << QByteArrayLiteral(R"({"command":"transcribe","files":["/tmp/a.wav","/tmp/b c.mp3"]})" "\n")
            << IpcRequest{IpcCommand::Transcribe, {}, {QStringLiteral("/tmp/a.wav"), QStringLiteral("/tmp/b c.mp3")}}
            << QByteArrayLiteral(R"({"message":null,"ok":true,"state":"idle"})" "\n")
            << IpcResponse{true, QStringLiteral("idle"), {}};
        QTest::newRow("meetings start")
            << QByteArrayLiteral(R"({"command":"recordStart","files":["/tmp/call.md"],"microphoneOnly":true,)"
                                 R"("terms":["kwin"]})" "\n")
            << IpcRequest{IpcCommand::RecordStart, {}, {QStringLiteral("/tmp/call.md")}, {QStringLiteral("kwin")}, true}
            << QByteArrayLiteral(R"({"message":"Not recording","ok":false,"state":"idle"})" "\n")
            << IpcResponse{false, QStringLiteral("idle"), QStringLiteral("Not recording")};
        IpcResponse skipped{true, QStringLiteral("idle"), {}};
        skipped.skippedTerms = {QStringLiteral("kwin")};
        QTest::newRow("vocabulary add")
            << QByteArrayLiteral(R"({"command":"addVocabulary","terms":["FileTranscriptionSession","kwin"]})" "\n")
            << IpcRequest{IpcCommand::AddVocabulary, {}, {},
                          {QStringLiteral("FileTranscriptionSession"), QStringLiteral("kwin")}}
            << QByteArrayLiteral(R"({"message":null,"ok":true,"skippedTerms":["kwin"],"state":"idle"})" "\n")
            << skipped;
        IpcResponse transcript{true, QStringLiteral("idle"), {}};
        transcript.text = QStringLiteral("Ship it on Friday.");
        QTest::newRow("last")
            << QByteArrayLiteral(R"({"command":"last"})" "\n") << IpcRequest{IpcCommand::Last}
            << QByteArrayLiteral(R"({"message":null,"ok":true,"state":"idle","text":"Ship it on Friday."})" "\n")
            << transcript;
        IpcResponse unknown{false, QStringLiteral("idle"), QStringLiteral("Unknown command")};
        unknown.unknownCommand = true;
        QTest::newRow("a command the instance doesn't know")
            << QByteArrayLiteral(R"({"command":"providers"})" "\n") << IpcRequest{IpcCommand::Providers}
            << QByteArrayLiteral(R"({"message":"Unknown command","ok":false,"state":"idle"})" "\n") << unknown;
    }

    // A command line from the previous release, talking to this instance.
    void previousReleaseBytes()
    {
        QFETCH(QByteArray, requestBytes);
        QFETCH(IpcRequest, request);
        QFETCH(QByteArray, responseBytes);
        QFETCH(IpcResponse, response);
        const QString name = uniqueIpcName();
        QLocalServer::removeServer(name);
        SingleInstanceIpc ipc(std::make_shared<FakeSingleInstancePlatform>(name));
        QCOMPARE(ipc.listen(), IpcListenResult::Listening);
        QList<IpcRequest> received;
        connect(&ipc, &SingleInstanceIpc::requestReceived, &ipc,
                [&received, response](const IpcRequest &request, QLocalSocket *socket) {
                    received << request;
                    SingleInstanceIpc::writeResponse(socket, response);
                });

        QLocalSocket client;
        client.connectToServer(name);
        QVERIFY(client.waitForConnected(500));
        client.write(requestBytes);
        client.flush();
        QTRY_VERIFY(client.canReadLine());
        QCOMPARE(received, QList{request});
        QCOMPARE(client.readLine(), responseBytes);
    }

    // This command line, talking to an instance from the previous release.
    void previousReleaseInstance_data()
    {
        previousReleaseBytes_data();
    }

    void previousReleaseInstance()
    {
        QFETCH(QByteArray, requestBytes);
        QFETCH(IpcRequest, request);
        QFETCH(QByteArray, responseBytes);
        QFETCH(IpcResponse, response);
        const QString name = uniqueIpcName();
        QLocalServer::removeServer(name);
        QLocalServer olderInstance;
        QVERIFY(olderInstance.listen(name));
        const auto platform = std::make_shared<FakeSingleInstancePlatform>(name);

        IpcResponse answer;
        IpcCommandResult result = IpcCommandResult::Unavailable;
        std::unique_ptr<QThread> client(QThread::create([&] {
            result = SingleInstanceIpc::sendRequest(request, &answer, 5000, platform);
        }));
        client->start();
        const auto joinClient = qScopeGuard([&client] { client->wait(); });
        QVERIFY(olderInstance.waitForNewConnection(5000));
        QLocalSocket *socket = olderInstance.nextPendingConnection();
        QByteArray sent;
        while (!sent.endsWith('\n') && socket->waitForReadyRead(5000)) {
            sent += socket->readAll();
        }
        QCOMPARE(sent, requestBytes);
        socket->write(responseBytes);
        socket->flush();
        QVERIFY(QTest::qWaitFor([&client] { return client->isFinished(); }, 5000));

        QCOMPARE(result, IpcCommandResult::Sent);
        QCOMPARE(answer.ok, response.ok);
        QCOMPARE(answer.state, response.state);
        QCOMPARE(answer.message, response.message);
        QCOMPARE(answer.unknownCommand, response.unknownCommand);
        QCOMPARE(answer.writingProfile, response.writingProfile);
        QCOMPARE(answer.spokenLanguage, response.spokenLanguage);
        QCOMPARE(answer.silent, response.silent);
        QCOMPARE(answer.text, response.text);
        QCOMPARE(answer.skippedTerms, response.skippedTerms);
    }

    // meetings start hands over its file and terms; every record command's answer
    // carries the recording, which meetings status prints.
    void recordCommandsCarryTheRecordingBothWays()
    {
        const QString name = uniqueIpcName();
        QLocalServer::removeServer(name);
        const auto platform = std::make_shared<FakeSingleInstancePlatform>(name);
        SingleInstanceIpc ipc(platform);
        QCOMPARE(ipc.listen(), IpcListenResult::Listening);
        QSignalSpy commands(&ipc, &SingleInstanceIpc::requestReceived);
        RecordingStatus reconnecting{
            true, QStringLiteral("/tmp/call.md"), 3723000,
            {{QStringLiteral("me"), RecordingStreamStatus::State::Reconnecting, QStringLiteral("Connection reset"),
              2000}}};
        reconnecting.title = QStringLiteral("Weekly sync");
        reconnecting.historyId = 42;
        const RecordingStatus stoppedIncomplete{true,
                                                QStringLiteral("/tmp/call.md"),
                                                3723000,
                                                {{QStringLiteral("me"), RecordingStreamStatus::State::Stopped}},
                                                2,
                                                QStringLiteral("Could not write /tmp/call.md: No space left on device")};
        const RecordingStatus started{true,
                                      QStringLiteral("/tmp/call.md"),
                                      0,
                                      {{QStringLiteral("me"), RecordingStreamStatus::State::Paused},
                                       {QStringLiteral("them"), RecordingStreamStatus::State::Stopped,
                                        QStringLiteral("No default output.")}},
                                      0,
                                      {},
                                      echoCancellationNotBuiltText()};
        connect(&ipc, &SingleInstanceIpc::requestReceived, &ipc,
                [&](const IpcRequest &request, QLocalSocket *socket) {
                    IpcResponse reply{true, QStringLiteral("idle"), {}};
                    reply.recording = request.command == IpcCommand::RecordStatus ? reconnecting
                        : request.command == IpcCommand::RecordStop               ? stoppedIncomplete
                                                                                  : started;
                    SingleInstanceIpc::writeResponse(socket, reply);
                });

        IpcResponse response;
        QThread *client = QThread::create([platform, &response] {
            SingleInstanceIpc::sendRequest({IpcCommand::RecordStart, {}, {QStringLiteral("/tmp/call.md")},
                                            {QStringLiteral("readSharedChoice")}, true, QStringLiteral("Weekly sync")},
                                           &response, 2000, platform);
        });
        client->start();
        QTRY_VERIFY(client->isFinished());
        delete client;
        const IpcRequest recordStart = commands.first().at(0).value<IpcRequest>();
        QCOMPARE(recordStart.command, IpcCommand::RecordStart);
        QCOMPARE(recordStart.files, QStringList{QStringLiteral("/tmp/call.md")});
        QCOMPARE(recordStart.terms, QStringList{QStringLiteral("readSharedChoice")});
        QVERIFY(recordStart.microphoneOnly);
        QCOMPARE(recordStart.title, QStringLiteral("Weekly sync"));
        QVERIFY(response.recording && response.recording->recording);

        std::ostringstream out;
        std::ostringstream err;
        // Runs a record command as the command line does; returns its exit
        // status, with what it printed in out and err.
        const auto run = [&](IpcCommand command, bool json) {
            CommandLineDecision decision;
            decision.mode = LaunchMode::RunCli;
            decision.ipcCommand = command;
            decision.json = json;
            out.str({});
            err.str({});
            int exitCode = -1;
            QThread *runner = QThread::create([&] {
                std::streambuf *const stdoutBuffer = std::cout.rdbuf(out.rdbuf());
                std::streambuf *const stderrBuffer = std::cerr.rdbuf(err.rdbuf());
                exitCode = runCliCommand(decision, platform);
                std::cout.rdbuf(stdoutBuffer);
                std::cerr.rdbuf(stderrBuffer);
            });
            runner->start();
            // The instance answers on this thread, so wait with its events.
            // A command still running after that never ends, and wait() would
            // block until ctest's timeout; QVERIFY can't return from this
            // lambda while the thread still writes to its captures, so stop.
            if (!QTest::qWaitFor([runner] { return runner->isFinished(); }, 5000)) {
                qFatal("The record command did not finish within 5 s");
            }
            runner->wait();
            delete runner;
            return exitCode;
        };
        // A start that runs with a problem still succeeds, and says what on
        // stderr: a system audio stream that failed, echo cancellation off.
        QCOMPARE(run(IpcCommand::RecordStart, false), 0);
        QCOMPARE(QString::fromStdString(out.str()), QStringLiteral("/tmp/call.md\n"));
        QCOMPARE(QString::fromStdString(err.str()),
                 QStringLiteral("The system audio stream stopped: No default output.\n") + echoCancellationNotBuiltText()
                     + QLatin1Char('\n'));
        QCOMPARE(recordingStatusText(started),
                 QStringLiteral("path: /tmp/call.md\nduration: 00:00:00\nmicrophone: paused\n"
                                "system audio: stopped, No default output.\nwarning: ")
                     + echoCancellationNotBuiltText());
        QCOMPARE(statusWatchText(QStringLiteral("Listening"), started),
                 QStringLiteral("Listening, recording 00:00:00, microphone paused, system audio stopped, echo "
                                "cancellation off"));
        const QJsonObject startedJson = recordingStatusJson(started);
        QCOMPARE(startedJson.value(QStringLiteral("echoCancellationWarning")).toString(),
                 echoCancellationNotBuiltText());
        QCOMPARE(recordingStatusFromJson(startedJson).streams.first().state, RecordingStreamStatus::State::Paused);
        QCOMPARE(recordingStatusFromJson(startedJson).echoCancellationWarning, echoCancellationNotBuiltText());

        QCOMPARE(run(IpcCommand::RecordStatus, true), 0);
        QCOMPARE(QJsonDocument::fromJson(QByteArray::fromStdString(out.str())).object(),
                 QJsonObject({{QStringLiteral("recording"), true},
                              {QStringLiteral("path"), QStringLiteral("/tmp/call.md")},
                              {QStringLiteral("title"), QStringLiteral("Weekly sync")},
                              {QStringLiteral("historyId"), 42},
                              {QStringLiteral("durationMs"), 3723000},
                              {QStringLiteral("streams"),
                               QJsonArray{QJsonObject{{QStringLiteral("speaker"), QStringLiteral("me")},
                                                      {QStringLiteral("state"), QStringLiteral("reconnecting")},
                                                      {QStringLiteral("problem"), QStringLiteral("Connection reset")},
                                                      {QStringLiteral("lostAudioMs"), 2000}}}}}));
        // The problem goes to stderr too, for a script that reads only stdout.
        QCOMPARE(QString::fromStdString(err.str()),
                 QStringLiteral("The microphone stream is reconnecting: Connection reset\n"
                                "The microphone stream was down so long that the oldest 00:00:02 of audio waiting for it "
                                "was dropped.\n"));

        QCOMPARE(run(IpcCommand::RecordStatus, false), 0);
        QCOMPARE(QString::fromStdString(out.str()),
                 QStringLiteral("path: /tmp/call.md\nduration: 01:02:03\n"
                                "microphone: reconnecting, Connection reset, lost 00:00:02 of audio\n"));

        // A recording whose file missed lines still prints the file, says
        // what it missed, and fails.
        QCOMPARE(run(IpcCommand::RecordStop, false), 1);
        QCOMPARE(QString::fromStdString(out.str()), QStringLiteral("/tmp/call.md\n"));
        QCOMPARE(QString::fromStdString(err.str()),
                 QStringLiteral("Could not write /tmp/call.md: No space left on device (2 lines missing)\n"));
        QCOMPARE(recordingStatusFromJson(recordingStatusJson(stoppedIncomplete)).writeError,
                 stoppedIncomplete.writeError);
    }

    void theCommandLineFailsWhenTheInstanceIgnoresTheProfile_data()
    {
        QTest::addColumn<bool>("echoes");
        QTest::newRow("current instance") << true;
        QTest::newRow("instance older than --profile") << false;
    }

    void theCommandLineFailsWhenTheInstanceIgnoresTheProfile()
    {
        QFETCH(bool, echoes);
        const QString name = uniqueIpcName();
        QLocalServer::removeServer(name);
        const auto platform = std::make_shared<FakeSingleInstancePlatform>(name);
        SingleInstanceIpc ipc(platform);
        QCOMPARE(ipc.listen(), IpcListenResult::Listening);
        connect(&ipc, &SingleInstanceIpc::requestReceived, &ipc,
                [echoes](const IpcRequest &request, QLocalSocket *socket) {
                    IpcResponse reply{true, QStringLiteral("starting"), {}};
                    if (echoes) {
                        reply.writingProfile = request.overrides.writingProfile.value_or(QString());
                    }
                    SingleInstanceIpc::writeResponse(socket, reply);
                });
        CommandLineDecision decision;
        decision.mode = LaunchMode::RunCli;
        decision.ipcCommand = IpcCommand::Toggle;
        decision.overrides.writingProfile = QStringLiteral("work");

        int exitCode = -1;
        QThread *client = QThread::create([&exitCode, &decision, platform] {
            exitCode = runCliCommand(decision, platform);
        });
        client->start();
        QTRY_VERIFY(client->isFinished());
        delete client;
        QCOMPARE(exitCode, echoes ? 0 : 1);
    }

    void lastPrintsTheRunningInstancesTranscript_data()
    {
        QTest::addColumn<QString>("text");
        QTest::addColumn<bool>("unknownCommand");
        QTest::addColumn<int>("exitCode");
        QTest::newRow("a transcript") << QStringLiteral("Ship it on Friday.") << false << 0;
        QTest::newRow("no transcript yet") << QString() << false << 1;
        QTest::newRow("instance older than last") << QString() << true << 1;
    }

    void lastPrintsTheRunningInstancesTranscript()
    {
        QFETCH(QString, text);
        QFETCH(bool, unknownCommand);
        QFETCH(int, exitCode);
        IpcResponse reply{!text.isEmpty(), QStringLiteral("idle"), {}};
        reply.text = text;
        reply.unknownCommand = unknownCommand;
        const QString name = uniqueIpcName();
        QLocalServer::removeServer(name);
        const auto platform = std::make_shared<FakeSingleInstancePlatform>(name);
        SingleInstanceIpc ipc(platform);
        QCOMPARE(ipc.listen(), IpcListenResult::Listening);
        connect(&ipc, &SingleInstanceIpc::requestReceived, &ipc,
                [reply](const IpcRequest &, QLocalSocket *socket) {
                    SingleInstanceIpc::writeResponse(socket, reply);
                });
        CommandLineDecision decision;
        decision.mode = LaunchMode::RunCli;
        decision.ipcCommand = IpcCommand::Last;

        std::ostringstream out;
        std::ostringstream err;
        int lastExitCode = -1;
        {
            std::streambuf *const stdoutBuffer = std::cout.rdbuf(out.rdbuf());
            std::streambuf *const stderrBuffer = std::cerr.rdbuf(err.rdbuf());
            const auto restoreStreams = qScopeGuard([stdoutBuffer, stderrBuffer] {
                std::cout.rdbuf(stdoutBuffer);
                std::cerr.rdbuf(stderrBuffer);
            });
            QThread *client = QThread::create([&lastExitCode, &decision, platform] {
                lastExitCode = runCliCommand(decision, platform);
            });
            client->start();
            QTRY_VERIFY(client->isFinished());
            delete client;
        }
        QCOMPARE(lastExitCode, exitCode);
        QCOMPARE(QString::fromStdString(out.str()), text.isEmpty() ? QString() : text + QLatin1Char('\n'));
        QCOMPARE(QString::fromStdString(err.str()).contains(QStringLiteral("older")), unknownCommand);
    }

    // A history search reaches the instance as asked, and its answer comes
    // back entry by entry.
    void historyTravelsBothWays()
    {
        IpcRequest request{IpcCommand::History};
        request.history = {QStringLiteral("retry loop"), QStringLiteral("file"), QDate(2026, 11, 1), 5};
        IpcResponse refusal;
        QByteArray frame = ipcRequestFrame(request);
        frame.chop(1);
        QCOMPARE(ipcRequestFromFrame(frame, &refusal), std::optional<IpcRequest>(request));

        IpcResponse reply{true, QStringLiteral("idle"), {}};
        reply.history = {QJsonObject{{QStringLiteral("id"), 7}, {QStringLiteral("text"), QStringLiteral("retry")}}};
        frame = ipcResponseFrame(reply);
        frame.chop(1);
        QCOMPARE(ipcResponseFromFrame(frame)->history, reply.history);
    }

    void historyPrintsALineAnEntry_data()
    {
        QTest::addColumn<bool>("json");
        QTest::addColumn<QString>("printed");
        QTest::newRow("lines") << false
                               << QStringLiteral("2026-11-08 14:02  Slack  Send me the deck, please.\n"
                                                 "2026-11-07 17:20  interview-03.m4a  We spoke about the budget.\n");
        QTest::newRow("json") << true
                              << QStringLiteral(R"([{"app":"Slack","finishedAt":"2026-11-08T14:02:00","kind":"dictation",)"
                                                R"("text":"Send me the deck,\nplease."},{"finishedAt":"2026-11-07T17:20:00",)"
                                                R"("kind":"file","text":"We spoke about the budget.","title":"interview-03.m4a"}])"
                                                "\n");
    }

    void historyPrintsALineAnEntry()
    {
        QFETCH(bool, json);
        QFETCH(QString, printed);
        IpcResponse reply{true, QStringLiteral("idle"), {}};
        reply.history = {
            QJsonObject{{QStringLiteral("kind"), QStringLiteral("dictation")},
                        {QStringLiteral("finishedAt"), QStringLiteral("2026-11-08T14:02:00")},
                        {QStringLiteral("app"), QStringLiteral("Slack")},
                        {QStringLiteral("text"), QStringLiteral("Send me the deck,\nplease.")}},
            QJsonObject{{QStringLiteral("kind"), QStringLiteral("file")},
                        {QStringLiteral("finishedAt"), QStringLiteral("2026-11-07T17:20:00")},
                        {QStringLiteral("title"), QStringLiteral("interview-03.m4a")},
                        {QStringLiteral("text"), QStringLiteral("We spoke about the budget.")}},
        };
        const QString name = uniqueIpcName();
        QLocalServer::removeServer(name);
        const auto platform = std::make_shared<FakeSingleInstancePlatform>(name);
        SingleInstanceIpc ipc(platform);
        QCOMPARE(ipc.listen(), IpcListenResult::Listening);
        HistorySearch asked;
        connect(&ipc, &SingleInstanceIpc::requestReceived, &ipc,
                [reply, &asked](const IpcRequest &request, QLocalSocket *socket) {
                    asked = request.history;
                    SingleInstanceIpc::writeResponse(socket, reply);
                });
        CommandLineDecision decision;
        decision.mode = LaunchMode::RunCli;
        decision.ipcCommand = IpcCommand::History;
        decision.historySearch.text = QStringLiteral("deck");
        decision.json = json;

        std::ostringstream out;
        int exitCode = -1;
        {
            std::streambuf *const stdoutBuffer = std::cout.rdbuf(out.rdbuf());
            const auto restore = qScopeGuard([stdoutBuffer] { std::cout.rdbuf(stdoutBuffer); });
            QThread *client = QThread::create([&exitCode, &decision, platform] {
                exitCode = runCliCommand(decision, platform);
            });
            client->start();
            QTRY_VERIFY(client->isFinished());
            delete client;
        }
        QCOMPARE(exitCode, 0);
        QCOMPARE(asked.text, QStringLiteral("deck"));
        QCOMPARE(QString::fromStdString(out.str()), printed);
    }

    void providersAsksTheRunningApp_data()
    {
        QTest::addColumn<bool>("answered");
        QTest::newRow("the app's reports") << true;
        QTest::newRow("app older than providers") << false;
    }

    // The running app's reports arrive as it judged them. One that doesn't
    // know the command leaves them to this process without a word.
    void providersAsksTheRunningApp()
    {
        QFETCH(bool, answered);
        const QList<ProviderReport> sent{
            {QStringLiteral("codex"), ProviderRole::Speech, QStringLiteral("ChatGPT Codex"), true, true, false, false,
             QStringLiteral("Not signed in to ChatGPT.")},
            {QStringLiteral("local"), ProviderRole::Refinement, QStringLiteral("Local Runner"), false, true,
             std::nullopt, true, {}},
        };
        IpcResponse reply{answered, QStringLiteral("idle"), {}};
        if (answered) {
            reply.text = QString::fromUtf8(providerReportsJson(sent));
        } else {
            reply.unknownCommand = true;
        }
        const QString name = uniqueIpcName();
        QLocalServer::removeServer(name);
        const auto platform = std::make_shared<FakeSingleInstancePlatform>(name);
        SingleInstanceIpc ipc(platform);
        QCOMPARE(ipc.listen(), IpcListenResult::Listening);
        QList<IpcCommand> commands;
        connect(&ipc, &SingleInstanceIpc::requestReceived, &ipc,
                [reply, &commands](const IpcRequest &received, QLocalSocket *socket) {
                    commands << received.command;
                    SingleInstanceIpc::writeResponse(socket, reply);
                });

        std::optional<QList<ProviderReport>> reports;
        QString error;
        QThread *client = QThread::create([&reports, &error, platform] {
            reports = runningAppProviderReports(platform, &error);
        });
        client->start();
        QTRY_VERIFY(client->isFinished());
        delete client;
        QCOMPARE(commands, QList{IpcCommand::Providers});
        QVERIFY2(error.isEmpty(), qPrintable(error));
        QCOMPARE(reports.has_value(), answered);
        if (answered) {
            QCOMPARE(providerReportsJson(*reports), providerReportsJson(sent));
        }
    }

    void providersFallsBackWithoutARunningApp()
    {
        const QString name = uniqueIpcName();
        QLocalServer::removeServer(name);
        QString error;
        QVERIFY(!runningAppProviderReports(std::make_shared<FakeSingleInstancePlatform>(name), &error));
        QVERIFY(error.isEmpty());
    }

    void vocabularyAddSendsTheTermsToTheRunningInstance_data()
    {
        QTest::addColumn<bool>("saved");
        QTest::addColumn<bool>("unknownCommand");
        QTest::addColumn<int>("exitCode");
        QTest::addColumn<QString>("stderrText");
        QTest::newRow("one already listed")
            << true << false << 0 << QStringLiteral("Already in the vocabulary: kwin\n");
        QTest::newRow("save failed")
            << false << false << 1 << QStringLiteral("Could not save the vocabulary to Speecher's settings.\n");
        QTest::newRow("instance older than vocabulary add")
            << false << true << 1
            << QStringLiteral("The running Speecher is older and doesn't know `vocabulary add`. Quit it with "
                              "`speecher quit` and run the command again.\n");
    }

    void vocabularyAddSendsTheTermsToTheRunningInstance()
    {
        QFETCH(bool, saved);
        QFETCH(bool, unknownCommand);
        QFETCH(int, exitCode);
        QFETCH(QString, stderrText);
        const QString name = uniqueIpcName();
        QLocalServer::removeServer(name);
        const auto platform = std::make_shared<FakeSingleInstancePlatform>(name);
        SingleInstanceIpc ipc(platform);
        QCOMPARE(ipc.listen(), IpcListenResult::Listening);
        QStringList received;
        connect(&ipc, &SingleInstanceIpc::requestReceived, &ipc,
                [&received, saved, unknownCommand](const IpcRequest &request, QLocalSocket *socket) {
                    received = request.terms;
                    IpcResponse reply{saved, QStringLiteral("idle"), {}};
                    reply.unknownCommand = unknownCommand;
                    if (saved) {
                        reply.skippedTerms = {QStringLiteral("kwin")};
                    }
                    SingleInstanceIpc::writeResponse(socket, reply);
                });
        CommandLineDecision decision;
        decision.mode = LaunchMode::RunCli;
        decision.ipcCommand = IpcCommand::AddVocabulary;
        decision.vocabularyTerms = {QStringLiteral("FileTranscriptionSession"), QStringLiteral("kwin")};

        std::ostringstream out;
        std::ostringstream err;
        int addExitCode = -1;
        {
            std::streambuf *const stdoutBuffer = std::cout.rdbuf(out.rdbuf());
            std::streambuf *const stderrBuffer = std::cerr.rdbuf(err.rdbuf());
            const auto restoreStreams = qScopeGuard([stdoutBuffer, stderrBuffer] {
                std::cout.rdbuf(stdoutBuffer);
                std::cerr.rdbuf(stderrBuffer);
            });
            QThread *client = QThread::create([&addExitCode, &decision, platform] {
                addExitCode = runCliCommand(decision, platform);
            });
            client->start();
            QTRY_VERIFY(client->isFinished());
            delete client;
        }
        QCOMPARE(received, decision.vocabularyTerms);
        QCOMPARE(addExitCode, exitCode);
        QCOMPARE(QString::fromStdString(out.str()), QString());
        QCOMPARE(QString::fromStdString(err.str()), stderrText);
    }

    // With no running instance, vocabulary add saves the terms itself.
    void vocabularyAddWithoutAnInstanceSavesTheTerms()
    {
        SettingsStore settings;
        settings.raw().clear();
        settings.edit([](AppSettings &draft) { draft.vocabulary = {{QStringLiteral("KWin")}}; return true; });
        settings.raw().sync();
        CommandLineDecision decision;
        decision.mode = LaunchMode::RunCli;
        decision.ipcCommand = IpcCommand::AddVocabulary;
        decision.vocabularyTerms = {QStringLiteral("FileTranscriptionSession"), QStringLiteral("kwin")};

        std::ostringstream err;
        std::streambuf *const stderrBuffer = std::cerr.rdbuf(err.rdbuf());
        const auto restoreStderr = qScopeGuard([stderrBuffer] { std::cerr.rdbuf(stderrBuffer); });
        QCOMPARE(runCliCommand(decision, std::make_shared<FakeSingleInstancePlatform>(uniqueIpcName())), 0);
        QCOMPARE(QString::fromStdString(err.str()), QStringLiteral("Already in the vocabulary: kwin\n"));
        settings.raw().sync();
        QCOMPARE(settings.dictationSnapshot().speech.vocabulary,
                 QStringList({QStringLiteral("FileTranscriptionSession"), QStringLiteral("KWin")}));
    }

    // A settings file that cannot be written fails the command.
    void vocabularyAddWithoutAnInstanceReportsAFailedSave()
    {
#ifdef Q_OS_WIN
        QSKIP("Windows keeps the settings in the registry");
#endif
        SettingsStore settings;
        settings.raw().clear();
        settings.raw().sync();
        const QString path = settings.raw().fileName();
        QVERIFY(QFile::remove(path));
        QVERIFY(QDir().mkdir(path));
        const auto removeDirectory = qScopeGuard([path] { QDir().rmdir(path); });
        CommandLineDecision decision;
        decision.mode = LaunchMode::RunCli;
        decision.ipcCommand = IpcCommand::AddVocabulary;
        decision.vocabularyTerms = {QStringLiteral("FileTranscriptionSession")};

        std::ostringstream err;
        std::streambuf *const stderrBuffer = std::cerr.rdbuf(err.rdbuf());
        const auto restoreStderr = qScopeGuard([stderrBuffer] { std::cerr.rdbuf(stderrBuffer); });
        QCOMPARE(runCliCommand(decision, std::make_shared<FakeSingleInstancePlatform>(uniqueIpcName())), 1);
        QCOMPARE(QString::fromStdString(err.str()),
                 QStringLiteral("Could not save the vocabulary to Speecher's settings.\n"));
    }

    // Watchers hold their sockets open, more of them than the accept cap,
    // and every other command is still answered.
    void statusWatchersHearEveryChangeWithoutTakingAcceptSlots()
    {
        const QString name = uniqueIpcName();
        QLocalServer::removeServer(name);
        const auto platform = std::make_shared<FakeSingleInstancePlatform>(name);
        SingleInstanceIpc ipc(platform);
        QCOMPARE(ipc.listen(), IpcListenResult::Listening);
        connect(&ipc, &SingleInstanceIpc::requestReceived, &ipc,
                [&ipc](const IpcRequest &request, QLocalSocket *socket) {
                    if (request.command == IpcCommand::WatchStatus) {
                        ipc.addStatusWatcher(socket, {true, QStringLiteral("idle"), {}});
                    } else {
                        SingleInstanceIpc::writeResponse(socket, {true, QStringLiteral("idle"), {}});
                    }
                });

        // Each connects once the one before has its answer. Nine connecting
        // at once would all be unanswered together, and Windows accepts
        // them in one go, so the cap turns the ninth away (status --watch
        // tries again) before any becomes a watcher.
        QLocalSocket watchers[9];
        for (QLocalSocket &watcher : watchers) {
            watcher.connectToServer(name);
            QVERIFY(watcher.waitForConnected(500));
            watcher.write(QByteArrayLiteral("{\"command\":\"watchStatus\"}\n"));
            watcher.flush();
            QTRY_VERIFY(watcher.canReadLine());
            QCOMPARE(stateOfLine(watcher.readLine()), QStringLiteral("idle"));
        }
        ipc.publishStatus({true, QStringLiteral("listening"), {}});
        for (QLocalSocket &watcher : watchers) {
            QTRY_VERIFY(watcher.canReadLine());
            QCOMPARE(stateOfLine(watcher.readLine()), QStringLiteral("listening"));
        }

        // One that leaves takes nothing from the rest.
        watchers[0].disconnectFromServer();
        QTest::qWait(50);
        ipc.publishStatus({true, QStringLiteral("refining"), {}});
        for (qsizetype index = 1; index < qsizetype(std::size(watchers)); ++index) {
            QTRY_VERIFY(watchers[index].canReadLine());
            QCOMPARE(stateOfLine(watchers[index].readLine()), QStringLiteral("refining"));
        }

        IpcCommandResult result = IpcCommandResult::Unavailable;
        std::unique_ptr<QThread> client(QThread::create([platform, &result] {
            result = SingleInstanceIpc::sendRequest({IpcCommand::Status}, nullptr, 2000, platform);
        }));
        client->start();
        QVERIFY(QTest::qWaitFor([&client] { return client->isFinished(); }, 5000));
        QCOMPARE(result, IpcCommandResult::Sent);
    }

    // A watcher that stops reading is dropped once its unread lines pile up,
    // rather than kept and buffered for.
    void aStatusWatcherThatStopsReadingIsDropped()
    {
        const QString name = uniqueIpcName();
        QLocalServer::removeServer(name);
        const auto platform = std::make_shared<FakeSingleInstancePlatform>(name);
        SingleInstanceIpc ipc(platform);
        QCOMPARE(ipc.listen(), IpcListenResult::Listening);
        QSignalSpy commands(&ipc, &SingleInstanceIpc::requestReceived);
        connect(&ipc, &SingleInstanceIpc::requestReceived, &ipc,
                [&ipc](const IpcRequest &, QLocalSocket *socket) {
                    ipc.addStatusWatcher(socket, {true, QStringLiteral("idle"), {}});
                });

        QLocalSocket stalled;
        // Qt reads no more of the socket than this, so the rest waits in the
        // server's buffer.
        stalled.setReadBufferSize(1);
        stalled.connectToServer(name);
        QVERIFY(stalled.waitForConnected(500));
        stalled.write(QByteArrayLiteral("{\"command\":\"watchStatus\"}\n"));
        stalled.flush();
        QTRY_COMPARE(commands.count(), 1);

        IpcResponse large{true, QStringLiteral("listening"), {}};
        large.text = QString(16 * 1024, QLatin1Char('x'));
        constexpr int publishes = 200;
        for (int index = 0; index < publishes; ++index) {
            ipc.publishStatus(large);
        }
        stalled.setReadBufferSize(0);
        qint64 received = 0;
        QVERIFY(QTest::qWaitFor([&stalled, &received] {
            received += stalled.readAll().size();
            return stalled.state() == QLocalSocket::UnconnectedState;
        }, 5000));
        received += stalled.readAll().size();
        QVERIFY2(received < publishes * large.text.size(), qPrintable(QString::number(received)));
    }

    void statusWatchPrintsALineForEachChange_data()
    {
        QTest::addColumn<bool>("json");
        QTest::addColumn<QString>("printed");
        QTest::newRow("text") << false
                              << QStringLiteral("idle\n"
                                                "recording 01:02:03, microphone reconnecting\n"
                                                "listening, recording 01:02:03, microphone reconnecting\n");
        const QString recording = QStringLiteral(
            R"("recording":{"durationMs":3723000,"path":"/tmp/call.md","recording":true,)"
            R"("streams":[{"lostAudioMs":2000,"problem":"Connection reset","speaker":"me","state":"reconnecting"}]})");
        QTest::newRow("json") << true
                              << QStringLiteral(R"({"recording":false,"state":"idle"})"
                                                "\n{%1,\"state\":\"idle\"}\n{%1,\"state\":\"listening\"}\n")
                                     .arg(recording);
    }

    // Started before Speecher, the watch prints the idle status, picks the
    // app up once it starts, prints each change it writes, and ends with
    // status 0 when the app quits.
    void statusWatchPrintsALineForEachChange()
    {
        QFETCH(bool, json);
        QFETCH(QString, printed);
        const QString name = uniqueIpcName();
        QLocalServer::removeServer(name);
        const auto platform = std::make_shared<FakeSingleInstancePlatform>(name);
        SharedOutput output;
        std::ostream out(&output);
        std::ostringstream err;
        int exitCode = -1;
        std::unique_ptr<QThread> cli =
            startCommandLine(statusDecision(IpcCommand::WatchStatus, json), platform, out, err, exitCode);
        // Past the first look for an app, which finds none and prints idle.
        // Waits without failing here: the watch runs until Speecher quits, so
        // the checks come once it has.
        const bool idleBeforeSpeecher =
            QTest::qWaitFor([&] { return output.text() == printed.left(printed.indexOf(QLatin1Char('\n')) + 1); }, 5000);

        auto ipc = std::make_unique<SingleInstanceIpc>(platform);
        QCOMPARE(ipc->listen(), IpcListenResult::Listening);
        QList<IpcCommand> commands;
        connect(ipc.get(), &SingleInstanceIpc::requestReceived, ipc.get(),
                [&ipc, &commands](const IpcRequest &request, QLocalSocket *socket) {
                    commands << request.command;
                    ipc->addStatusWatcher(socket, {true, QStringLiteral("idle"), {}});
                });
        QTRY_COMPARE_WITH_TIMEOUT(commands, QList{IpcCommand::WatchStatus}, 5000);
        IpcResponse recording{true, QStringLiteral("idle"), {}};
        recording.recording = RecordingStatus{
            true, QStringLiteral("/tmp/call.md"), 3723000,
            {{QStringLiteral("me"), RecordingStreamStatus::State::Reconnecting, QStringLiteral("Connection reset"),
              2000}}};
        ipc->publishStatus(recording);
        recording.state = QStringLiteral("listening");
        ipc->publishStatus(recording);
        // Quit only once the watch has printed both: Windows drops what the
        // watch has not read yet when Speecher's end of the pipe closes.
        (void)QTest::qWaitFor([&] { return output.text() == printed; }, 5000);
        ipc.reset();

        QVERIFY(QTest::qWaitFor([&cli] { return cli->isFinished(); }, 5000));
        QVERIFY(idleBeforeSpeecher);
        QCOMPARE(exitCode, 0);
        QCOMPARE(output.text(), printed);
        QCOMPARE(QString::fromStdString(err.str()), QString());
    }

    // A Speecher that takes the connection but closes it unanswered, as one
    // starting, quitting or with every slot taken does, is tried again.
    void statusWatchRetriesASpeecherThatHasNotAnswered()
    {
        const QString name = uniqueIpcName();
        QLocalServer::removeServer(name);
        const auto platform = std::make_shared<FakeSingleInstancePlatform>(name);
        auto ipc = std::make_unique<SingleInstanceIpc>(platform);
        QCOMPARE(ipc->listen(), IpcListenResult::Listening);
        int watches = 0;
        connect(ipc.get(), &SingleInstanceIpc::requestReceived, ipc.get(),
                [&ipc, &watches](const IpcRequest &, QLocalSocket *socket) {
                    if (++watches == 1) {
                        socket->disconnectFromServer();
                    } else {
                        ipc->addStatusWatcher(socket, {true, QStringLiteral("listening"), {}});
                    }
                });
        SharedOutput output;
        std::ostream out(&output);
        std::ostringstream err;
        int exitCode = -1;
        std::unique_ptr<QThread> cli =
            startCommandLine(statusDecision(IpcCommand::WatchStatus, false), platform, out, err, exitCode);
        // Running, it is not idle. Speecher quits only once the watch has
        // printed that, as Windows drops what it has not read; the checks
        // come once the watch has ended with it.
        (void)QTest::qWaitFor([&] { return output.text() == QStringLiteral("listening\n"); }, 10000);
        ipc.reset();

        QVERIFY(QTest::qWaitFor([&cli] { return cli->isFinished(); }, 5000));
        QCOMPARE(watches, 2);
        QCOMPARE(exitCode, 0);
        QCOMPARE(output.text(), QStringLiteral("listening\n"));
        QCOMPARE(QString::fromStdString(err.str()), QString());
    }

    // A watch whose reader has gone, as `| head -1`'s does, ends with status
    // 0 at its next line and leaves the Speecher's watcher slot.
    void statusWatchEndsWhenStdoutFails()
    {
        const QString name = uniqueIpcName();
        QLocalServer::removeServer(name);
        const auto platform = std::make_shared<FakeSingleInstancePlatform>(name);
        SingleInstanceIpc ipc(platform);
        QCOMPARE(ipc.listen(), IpcListenResult::Listening);
        QPointer<QLocalSocket> watcher;
        connect(&ipc, &SingleInstanceIpc::requestReceived, &ipc,
                [&ipc, &watcher](const IpcRequest &, QLocalSocket *socket) {
                    watcher = socket;
                    ipc.addStatusWatcher(socket, {true, QStringLiteral("idle"), {}});
                });
        int exitCode = -1;
        std::unique_ptr<QThread> cli(QThread::create([platform, &exitCode] {
            // No buffer: every write fails, as one to a closed pipe does.
            std::streambuf *const stdoutBuffer = std::cout.rdbuf(nullptr);
            exitCode = runCliCommand(statusDecision(IpcCommand::WatchStatus, false), platform);
            std::cout.rdbuf(stdoutBuffer);
        }));
        cli->start();
        QVERIFY(QTest::qWaitFor([&cli] { return cli->isFinished(); }, 5000));
        QCOMPARE(exitCode, 0);
        QTRY_VERIFY(!watcher || watcher->state() == QLocalSocket::UnconnectedState);
    }

    // The start of a request sent with watchStatus is not one, so it does
    // not expire the watcher as an incomplete request would.
    void aStatusWatcherKeepsWatchingPastAPartialRequest()
    {
        const QString name = uniqueIpcName();
        QLocalServer::removeServer(name);
        SingleInstanceIpc ipc(std::make_shared<FakeSingleInstancePlatform>(name));
        QCOMPARE(ipc.listen(), IpcListenResult::Listening);
        connect(&ipc, &SingleInstanceIpc::requestReceived, &ipc,
                [&ipc](const IpcRequest &, QLocalSocket *socket) {
                    ipc.addStatusWatcher(socket, {true, QStringLiteral("idle"), {}});
                });
        QLocalSocket watcher;
        watcher.connectToServer(name);
        QVERIFY(watcher.waitForConnected(500));
        watcher.write(QByteArrayLiteral("{\"command\":\"watchStatus\"}\n{"));
        watcher.flush();
        QTRY_VERIFY(watcher.canReadLine());
        QCOMPARE(stateOfLine(watcher.readLine()), QStringLiteral("idle"));

        // Past the incomplete-request timeout and a sweep.
        QTest::qWait(3000);
        QCOMPARE(watcher.state(), QLocalSocket::ConnectedState);
        ipc.publishStatus({true, QStringLiteral("listening"), {}});
        QTRY_VERIFY(watcher.canReadLine());
        QCOMPARE(stateOfLine(watcher.readLine()), QStringLiteral("listening"));
    }

    // status --json with no Speecher running prints the idle status.
    void statusJsonWithoutSpeecherIsIdle()
    {
        const QString name = uniqueIpcName();
        QLocalServer::removeServer(name);
        std::ostringstream out;
        std::ostringstream err;
        int exitCode = -1;
        std::unique_ptr<QThread> cli = startCommandLine(statusDecision(IpcCommand::Status, true),
                                                        std::make_shared<FakeSingleInstancePlatform>(name), out, err,
                                                        exitCode);
        QVERIFY(QTest::qWaitFor([&cli] { return cli->isFinished(); }, 5000));
        QCOMPARE(exitCode, 0);
        QCOMPARE(QString::fromStdString(out.str()), QStringLiteral(R"({"recording":false,"state":"idle"})" "\n"));
    }

    void statusWatchRefusesAnOlderInstance()
    {
        const QString name = uniqueIpcName();
        QLocalServer::removeServer(name);
        const auto platform = std::make_shared<FakeSingleInstancePlatform>(name);
        SingleInstanceIpc ipc(platform);
        QCOMPARE(ipc.listen(), IpcListenResult::Listening);
        connect(&ipc, &SingleInstanceIpc::requestReceived, &ipc,
                [](const IpcRequest &, QLocalSocket *socket) {
                    IpcResponse refusal{false, QStringLiteral("idle"), {}};
                    refusal.unknownCommand = true;
                    SingleInstanceIpc::writeResponse(socket, refusal);
                });
        std::ostringstream out;
        std::ostringstream err;
        int exitCode = -1;
        std::unique_ptr<QThread> cli =
            startCommandLine(statusDecision(IpcCommand::WatchStatus, false), platform, out, err, exitCode);
        QVERIFY(QTest::qWaitFor([&cli] { return cli->isFinished(); }, 5000));
        QCOMPARE(exitCode, 1);
        QCOMPARE(QString::fromStdString(out.str()), QString());
        QCOMPARE(QString::fromStdString(err.str()),
                 QStringLiteral("The running Speecher is older and doesn't know `status --watch`. Quit it with "
                                "`speecher quit` and run the command again.\n"));
    }

    void singleInstanceIpcExpiresIncompleteRequests_data()
    {
        QTest::addColumn<QByteArray>("bytes");
        QTest::newRow("partial request") << QByteArrayLiteral("{");
        QTest::newRow("blank line") << QByteArrayLiteral("\n");
    }

    void singleInstanceIpcExpiresIncompleteRequests()
    {
        QFETCH(QByteArray, bytes);
        const QString name = uniqueIpcName();
        QLocalServer::removeServer(name);
        const auto platform = std::make_shared<FakeSingleInstancePlatform>(name);
        SingleInstanceIpc ipc(platform);
        QCOMPARE(ipc.listen(), IpcListenResult::Listening);
        QSignalSpy commands(&ipc, &SingleInstanceIpc::requestReceived);

        QLocalSocket socket;
        socket.connectToServer(name);
        QVERIFY(socket.waitForConnected(500));
        socket.write(bytes);
        socket.flush();

        // The server holds the incomplete request briefly, then expires the
        // connection instead of keeping the socket and buffer forever.
        QTRY_VERIFY_WITH_TIMEOUT(socket.state() == QLocalSocket::UnconnectedState, 5000);
        QCOMPARE(commands.count(), 0);
    }

    void singleInstanceIpcExpiresSilentConnectionsBeforeTheyWedgeAdmission()
    {
        // Eight clients that connect and never write a byte fill the accept
        // cap. The deadline armed at accept must expire them so a later
        // legitimate client is still admitted and answered.
        const QString name = uniqueIpcName();
        QLocalServer::removeServer(name);
        const auto platform = std::make_shared<FakeSingleInstancePlatform>(name);
        SingleInstanceIpc ipc(platform);
        QCOMPARE(ipc.listen(), IpcListenResult::Listening);
        QSignalSpy commands(&ipc, &SingleInstanceIpc::requestReceived);

        QLocalSocket silent[8];
        for (QLocalSocket &socket : silent) {
            socket.connectToServer(name);
            QVERIFY(socket.waitForConnected(500));
        }
        for (QLocalSocket &socket : silent) {
            QTRY_VERIFY_WITH_TIMEOUT(socket.state() == QLocalSocket::UnconnectedState, 5000);
        }

        QLocalSocket client;
        client.connectToServer(name);
        QVERIFY(client.waitForConnected(500));
        client.write(QByteArrayLiteral("{\"command\":\"toggle\"}\n"));
        client.flush();
        QTRY_COMPARE(commands.count(), 1);
        QCOMPARE(commands.first().at(0).value<IpcRequest>().command, IpcCommand::Toggle);
    }

    void singleInstanceIpcSurvivesAClientThatDisconnectsAfterSending()
    {
        // A CLI client can send its command and drop the connection without
        // waiting. The command may then arrive from inside the socket's own
        // dying state change; answering it must not write into the teardown.
        const QString name = uniqueIpcName();
        QLocalServer::removeServer(name);
        const auto platform = std::make_shared<FakeSingleInstancePlatform>(name);
        SingleInstanceIpc ipc(platform);
        QCOMPARE(ipc.listen(), IpcListenResult::Listening);
        QSignalSpy commands(&ipc, &SingleInstanceIpc::requestReceived);
        connect(&ipc, &SingleInstanceIpc::requestReceived, &ipc,
                [&ipc](const IpcRequest &, QLocalSocket *socket) {
                    ipc.writeResponse(socket, {true, QStringLiteral("idle"), {}});
                });

        QLocalSocket socket;
        socket.connectToServer(name);
        QVERIFY(socket.waitForConnected(500));
        socket.write(QByteArrayLiteral("{\"command\":\"stop\"}\n"));
        // flush() queues the bytes to the OS; on Windows named pipes the write
        // completes synchronously so waitForBytesWritten would see nothing left.
        socket.flush();
        socket.disconnectFromServer();
        QTRY_COMPARE(commands.count(), 1);
        // Surviving the response write is the assertion; a crash fails the run.
        QCoreApplication::processEvents();
        QCoreApplication::processEvents();
    }
};

SPEECHER_TEST_SUITE(single_instance_ipc, SingleInstanceIpcTests)

#include "test_single_instance_ipc.moc"
