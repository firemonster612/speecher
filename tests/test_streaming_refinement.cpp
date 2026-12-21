#include "common/test_prelude.h"
#include "common/test_http.h"
#include "providers/StreamingRefinement.h"

#include <QNetworkInformation>
#include <QSslSocket>

using namespace speecher::test;

// OpenAI's Responses refiner or Anthropic's Messages one, run alike by the
// stream tests, each speaking its own SSE dialect.
struct EitherRefiner {
    explicit EitherRefiner(bool anthropic, int requestTimeoutMs = 20000, int absoluteDeadlineMs = 120000)
        : anthropic(anthropic)
        , openAi(nullptr, requestTimeoutMs, absoluteDeadlineMs)
        , claude(nullptr, requestTimeoutMs, absoluteDeadlineMs)
    {
    }
    QObject *object() { return anthropic ? static_cast<QObject *>(&claude) : &openAi; }
    // fast asks for Fast: OpenAI's priority tier, Opus's fast mode.
    void refine(quint16 port, bool fast = false)
    {
        const QString endpoint = QStringLiteral("http://127.0.0.1:%1/v1").arg(port);
        if (anthropic) {
            claude.refine(QStringLiteral("hello"), {}, QStringLiteral("token"), endpoint,
                          fast ? QStringLiteral("claude-opus-5") : QStringLiteral("claude-test"),
                          QStringLiteral("low"), fast, QStringLiteral("balanced"), {});
        } else {
            openAi.refine(QStringLiteral("hello"), {}, QStringLiteral("token"), {}, {}, endpoint,
                          fast ? QStringLiteral("acct-id") : QString(), QStringLiteral("gpt-test"),
                          QStringLiteral("low"), fast ? QStringLiteral("fast") : QStringLiteral("standard"),
                          QStringLiteral("balanced"), {});
        }
    }
    void cancel()
    {
        if (anthropic) claude.cancel();
        else openAi.cancel();
    }
    QByteArray textFrame(const QByteArray &text) const
    {
        return anthropic
            ? "event: content_block_delta\ndata: {\"delta\":{\"type\":\"text_delta\",\"text\":\"" + text + "\"}}\n\n"
            : "event: response.output_text.delta\ndata: {\"delta\":\"" + text + "\"}\n\n";
    }
    QByteArray doneFrame() const
    {
        return anthropic ? QByteArrayLiteral("event: message_stop\ndata: {}\n\n")
                         : QByteArrayLiteral("event: response.completed\ndata: {}\n\n");
    }

    bool anthropic;
    OpenAiRefiner openAi;
    AnthropicApiRefiner claude;
};

// The JSON body of an HTTP request.
static QJsonObject requestBody(const QByteArray &request)
{
    return QJsonDocument::fromJson(request.mid(request.indexOf("\r\n\r\n") + 4)).object();
}

class StreamingRefinementTests : public QObject {
    Q_OBJECT

private slots:
    // Both refiners stream through StreamingRefinement, so the tests of what
    // it alone decides drive one of them.
    void timeoutDuringDeltaStopsBufferedEvents()
    {
        QTcpServer server;
        QVERIFY(server.listen(QHostAddress::LocalHost));
        EitherRefiner refiner(false, 500, 5000);
        QSignalSpy completed(&refiner.openAi, &OpenAiRefiner::completed);
        QSignalSpy failed(&refiner.openAi, &OpenAiRefiner::failed);
        QSignalSpy deltas(&refiner.openAi, &OpenAiRefiner::delta);
        connect(&refiner.openAi, &OpenAiRefiner::delta, this, [&] {
            if (deltas.size() == 1) QVERIFY(failed.wait(1500));
        });
        refiner.refine(server.serverPort());
        QTRY_VERIFY(server.hasPendingConnections());
        QTcpSocket *socket = server.nextPendingConnection();
        QVERIFY(!readHttpRequest(socket, 1000).isEmpty());
        socket->write("HTTP/1.1 200 OK\r\nContent-Type: text/event-stream\r\n\r\n"
                      + refiner.textFrame("partial") + refiner.textFrame("partial") + refiner.doneFrame());
        QVERIFY(socket->waitForBytesWritten(1000));
        QTRY_COMPARE_WITH_TIMEOUT(failed.size(), 1, 1500);
        QCoreApplication::processEvents();
        QCOMPARE(completed.size(), 0);
        QCOMPARE(deltas.size(), 1);
        QCOMPARE(failed.size(), 1);
        QVERIFY(failed.first().first().value<ProviderFailure>().message.contains(QStringLiteral("timed out")));
        QCOMPARE(failed.first().first().value<ProviderFailure>().kind, ProviderFailureKind::Timeout);
    }

    void nonTextProgressKeepsStreamAlive_data()
    {
        QTest::addColumn<bool>("anthropic");
        QTest::newRow("openai") << false;
        QTest::newRow("anthropic") << true;
    }

    void nonTextProgressKeepsStreamAlive()
    {
        QFETCH(bool, anthropic);
        QTcpServer server;
        QVERIFY(server.listen(QHostAddress::LocalHost));
        // Fed every 50 ms, a 1.5 s limit lapses only if the progress stops, not
        // when a busy runner holds this thread back for a moment. The overall
        // deadline, which fails with the same message, stays out of the way.
        EitherRefiner refiner(anthropic, 1500, 60000);
        QSignalSpy failed(refiner.object(), SIGNAL(failed(speecher::ProviderFailure)));
        QSignalSpy deltas(refiner.object(), SIGNAL(delta(QString)));
        refiner.refine(server.serverPort());
        QTRY_VERIFY(server.hasPendingConnections());
        QTcpSocket *socket = server.nextPendingConnection();
        QVERIFY(!readHttpRequest(socket, 1000).isEmpty());
        socket->write("HTTP/1.1 200 OK\r\nContent-Type: text/event-stream\r\n\r\n");
        const QByteArray progress = anthropic
            ? QByteArrayLiteral("event: content_block_delta\ndata: {\"delta\":{\"type\":\"thinking_delta\",\"thinking\":\"working\"}}\n\n")
            : QByteArrayLiteral("event: response.in_progress\ndata: {}\n\n");
        QTimer activity;
        connect(&activity, &QTimer::timeout, socket, [socket, progress] { socket->write(progress); });
        activity.start(50);
        QTest::qWait(2000);
        QCOMPARE(failed.size(), 0);
        QCOMPARE(deltas.size(), 0);
        // SSE comments are no progress: a server that sends only keepalives
        // times out all the same.
        activity.stop();
        QTimer keepalive;
        connect(&keepalive, &QTimer::timeout, socket, [socket] { socket->write(": keepalive\n\n"); });
        keepalive.start(10);
        QTRY_COMPARE_WITH_TIMEOUT(failed.size(), 1, 5000);
        QVERIFY(failed.first().first().value<ProviderFailure>().message.contains(QStringLiteral("timed out")));
    }

    // After the network changes, the next request opens a new connection:
    // one kept from before, over Wi-Fi that has since turned off, may be
    // dead and would only time out.
    void aNetworkChangeDropsKeptConnections()
    {
        if (!QNetworkInformation::loadBackendByFeatures(QNetworkInformation::Feature::Reachability)) {
            QSKIP("no network information backend");
        }
        // The system's backend reports its first state, and any real change,
        // when it likes: GLib's once the event loop runs, Apple's from a queue
        // of its own. A report between the first two requests drops the kept
        // connection, so hold them back until this test makes its own change.
        QSignalBlocker systemReports(QNetworkInformation::instance());
        QTcpServer server;
        QVERIFY(server.listen(QHostAddress::LocalHost));
        OpenAiRefiner refiner(nullptr, 5000, 5000);
        QSignalSpy completed(&refiner, &OpenAiRefiner::completed);
        const QString endpoint = QStringLiteral("http://127.0.0.1:%1/v1").arg(server.serverPort());
        const QByteArray body = "event: response.output_text.delta\ndata: {\"delta\":\"Hi.\"}\n\n"
                                "event: response.completed\ndata: {}\n\n";
        QTcpSocket *socket = nullptr;
        const auto refine = [&] {
            refiner.refine("hi", {}, "token", {}, {}, endpoint, {}, "gpt-test", "low", "standard", "balanced", {});
            QTRY_VERIFY(server.hasPendingConnections() || (socket && socket->bytesAvailable()));
            if (server.hasPendingConnections()) socket = server.nextPendingConnection();
            QVERIFY(!readHttpRequest(socket, 1000).isEmpty());
            socket->write("HTTP/1.1 200 OK\r\nContent-Type: text/event-stream\r\nContent-Length: "
                          + QByteArray::number(body.size()) + "\r\n\r\n" + body);
        };
        refine();
        QTcpSocket *const first = socket;
        QTRY_COMPARE(completed.size(), 1);
        refine();
        QTRY_COMPARE(completed.size(), 2);
        QCOMPARE(socket, first);
        systemReports.unblock();
        emit QNetworkInformation::instance()->reachabilityChanged(QNetworkInformation::Reachability::Disconnected);
        refine();
        QTRY_COMPARE(completed.size(), 3);
        QVERIFY(socket != first);
    }

    void stallFallbackDoesNotDisableFastMode()
    {
        QTcpServer server;
        QVERIFY(server.listen(QHostAddress::LocalHost));
        EitherRefiner refiner(false, 500, 5000);
        QSignalSpy completed(&refiner.openAi, &OpenAiRefiner::completed);
        QSignalSpy failed(&refiner.openAi, &OpenAiRefiner::failed);
        refiner.refine(server.serverPort(), true);
        for (int attempt = 0; attempt < 3; ++attempt) {
            QTRY_VERIFY_WITH_TIMEOUT(server.hasPendingConnections(), 1500);
            QTcpSocket *socket = server.nextPendingConnection();
            const QByteArray request = readHttpRequest(socket, 1000);
            QVERIFY(!request.isEmpty());
            QCOMPARE(requestBody(request).contains(QStringLiteral("service_tier")), attempt != 1);
            if (attempt != 1) continue;
            socket->write("HTTP/1.1 200 OK\r\nContent-Type: text/event-stream\r\n\r\n"
                          + refiner.textFrame("ok") + refiner.doneFrame());
            QVERIFY(socket->waitForBytesWritten(1000));
            QTRY_COMPARE_WITH_TIMEOUT(completed.size(), 1, 1000);
            QCOMPARE(completed.first().first().toString(), QStringLiteral("ok"));
            refiner.refine(server.serverPort(), true);
        }
        refiner.cancel();
        QCOMPARE(failed.size(), 0);
    }

    void cancellationInvalidatesStream_data()
    {
        QTest::addColumn<QString>("onDelta");
        QTest::newRow("cancelled at once") << QStringLiteral("cancel");
        QTest::newRow("cancelled on the next turn") << QStringLiteral("cancel later");
        QTest::newRow("started again") << QStringLiteral("refine");
    }

    // The frames after the delta that stopped the stream are already read.
    void cancellationInvalidatesStream()
    {
        QFETCH(QString, onDelta);
        QTcpServer server;
        QVERIFY(server.listen(QHostAddress::LocalHost));
        EitherRefiner refiner(false);
        QSignalSpy completed(&refiner.openAi, &OpenAiRefiner::completed);
        QSignalSpy failed(&refiner.openAi, &OpenAiRefiner::failed);
        QSignalSpy deltas(&refiner.openAi, &OpenAiRefiner::delta);
        connect(&refiner.openAi, &OpenAiRefiner::delta, this, [&] {
            if (onDelta == u"cancel") refiner.cancel();
            else if (onDelta == u"refine") refiner.refine(server.serverPort());
            else QMetaObject::invokeMethod(&refiner.openAi, [&refiner] { refiner.cancel(); }, Qt::QueuedConnection);
        });
        refiner.refine(server.serverPort());
        QTRY_VERIFY(server.hasPendingConnections());
        QTcpSocket *socket = server.nextPendingConnection();
        QVERIFY(!readHttpRequest(socket, 1000).isEmpty());
        socket->write("HTTP/1.1 200 OK\r\nContent-Type: text/event-stream\r\n\r\n"
                      + refiner.textFrame("old") + refiner.doneFrame());
        QVERIFY(socket->waitForBytesWritten(1000));
        QTRY_COMPARE(deltas.size(), 1);
        QCoreApplication::processEvents();
        QCOMPARE(completed.size(), 0);
        QCOMPARE(failed.size(), 0);
        refiner.cancel();
    }

    // Errors streamed under HTTP 200 are classified from the event.
    void unsuccessfulTerminalEvent_data()
    {
        QTest::addColumn<bool>("anthropic");
        QTest::addColumn<QByteArray>("terminal");
        QTest::addColumn<QString>("detail");
        QTest::addColumn<ProviderFailureKind>("kind");
        QTest::newRow("max_tokens") << true
            << QByteArray("event: message_delta\ndata: {\"delta\":{\"stop_reason\":\"max_tokens\"}}\n\nevent: message_stop\ndata: {}\n\n")
            << QStringLiteral("max_tokens") << ProviderFailureKind::InvalidResult;
        QTest::newRow("overloaded") << true
            << QByteArray("event: error\ndata: {\"type\":\"error\",\"error\":{\"type\":\"overloaded_error\",\"message\":\"Overloaded\"}}\n\n")
            << QStringLiteral("Overloaded") << ProviderFailureKind::Server;
        QTest::newRow("anthropic-authentication") << true
            << QByteArray("event: error\ndata: {\"type\":\"error\",\"error\":{\"type\":\"authentication_error\",\"message\":\"invalid token\"}}\n\n")
            << QStringLiteral("invalid token") << ProviderFailureKind::Authentication;
        QTest::newRow("failed") << false << QByteArray("event: response.failed\ndata: {\"response\":{\"error\":{\"code\":\"server_error\",\"message\":\"provider unavailable\"}}}\n\n") << QStringLiteral("provider unavailable") << ProviderFailureKind::Server;
        QTest::newRow("incomplete") << false << QByteArray("event: response.incomplete\ndata: {\"response\":{\"incomplete_details\":{\"reason\":\"max_output_tokens\"}}}\n\n") << QStringLiteral("max_output_tokens") << ProviderFailureKind::InvalidResult;
        QTest::newRow("rate-limited") << false
            << QByteArray("event: error\ndata: {\"type\":\"error\",\"error\":{\"code\":\"rate_limit_exceeded\",\"message\":\"slow down\"}}\n\n")
            << QStringLiteral("slow down") << ProviderFailureKind::RateLimited;
    }

    void unsuccessfulTerminalEvent()
    {
        QFETCH(bool, anthropic);
        QFETCH(QByteArray, terminal);
        QFETCH(QString, detail);
        QFETCH(ProviderFailureKind, kind);
        QTcpServer server;
        QVERIFY(server.listen(QHostAddress::LocalHost));
        EitherRefiner refiner(anthropic);
        QSignalSpy completed(refiner.object(), SIGNAL(completed(QString)));
        QSignalSpy failed(refiner.object(), SIGNAL(failed(speecher::ProviderFailure)));
        refiner.refine(server.serverPort());
        QTRY_VERIFY(server.hasPendingConnections());
        QTcpSocket *socket = server.nextPendingConnection();
        QVERIFY(!readHttpRequest(socket, 1000).isEmpty());
        socket->write("HTTP/1.1 200 OK\r\nContent-Type: text/event-stream\r\n\r\n" + refiner.textFrame("partial") + terminal);
        QVERIFY(socket->waitForBytesWritten(1000));
        QTRY_COMPARE_WITH_TIMEOUT(failed.size(), 1, 1000);
        const ProviderFailure failure = failed.first().first().value<ProviderFailure>();
        QVERIFY(failure.message.contains(detail));
        QCOMPARE(failure.kind, kind);
        QCOMPARE(failure.httpStatus, 200);
        QCOMPARE(completed.size(), 0);
    }

    void failedRequestIsClassifiedByItsAnswer_data()
    {
        QTest::addColumn<QByteArray>("response");
        QTest::addColumn<ProviderFailureKind>("kind");
        QTest::addColumn<int>("httpStatus");
        const auto response = [](const QByteArray &status, const QByteArray &body) {
            return "HTTP/1.1 " + status + "\r\nContent-Type: application/json\r\nConnection: close\r\n\r\n" + body;
        };
        const QByteArray error = "{\"error\":{\"message\":\"nope\"}}";
        QTest::newRow("401") << response("401 Unauthorized", error) << ProviderFailureKind::Authentication << 401;
        QTest::newRow("403") << response("403 Forbidden", error) << ProviderFailureKind::Authentication << 403;
        QTest::newRow("429") << response("429 Too Many Requests", error) << ProviderFailureKind::RateLimited << 429;
        QTest::newRow("503") << response("503 Service Unavailable", error) << ProviderFailureKind::Server << 503;
        // Only a self-hosted server's 404 means the model is gone.
        QTest::newRow("404") << response("404 Not Found", error) << ProviderFailureKind::Other << 404;
        QTest::newRow("refused") << QByteArray() << ProviderFailureKind::Network << 0;
    }

    // An empty response means no server: the request is refused.
    void failedRequestIsClassifiedByItsAnswer()
    {
        QFETCH(QByteArray, response);
        QFETCH(ProviderFailureKind, kind);
        QFETCH(int, httpStatus);
        QTcpServer server;
        QVERIFY(server.listen(QHostAddress::LocalHost));
        // With no response, port 1, where nothing listens: a port let go
        // could be taken by a server in another test process.
        const QString endpoint =
            QStringLiteral("http://127.0.0.1:%1/v1").arg(response.isEmpty() ? 1 : server.serverPort());
        connect(&server, &QTcpServer::newConnection, this, [&server, response] {
            QTcpSocket *socket = server.nextPendingConnection();
            connect(socket, &QTcpSocket::readyRead, socket, [socket, response] {
                if (!hasWholeRequest(socket)) return;
                socket->readAll();
                socket->write(response);
                socket->disconnectFromHost();
            });
        });
        OpenAiRefiner refiner;
        QSignalSpy failed(&refiner, &OpenAiRefiner::failed);
        refiner.refine("hello", {}, "token", {}, {}, endpoint, {}, "gpt-test", "low", "standard", "balanced", {});
        // Windows retries a refused connection for a few seconds before it
        // reports it; the 10 s connect budget is not what fails it.
        QTRY_COMPARE_WITH_TIMEOUT(failed.size(), 1, 8000);
        const ProviderFailure failure = failed.first().first().value<ProviderFailure>();
        QCOMPARE(failure.kind, kind);
        QCOMPARE(failure.httpStatus, httpStatus);
    }

    // The connect budget ends once the request is out, so a TLS handshake
    // that never finishes times out, and a slow first token does not.
    void connectBudgetEndsWhenTheRequestIsSent_data()
    {
        QTest::addColumn<bool>("tls");
        QTest::newRow("tls-handshake-stalls") << true;
        QTest::newRow("first-token-is-slow") << false;
    }

    void connectBudgetEndsWhenTheRequestIsSent()
    {
        QFETCH(bool, tls);
        if (tls && !QSslSocket::supportsSsl()) QSKIP("No TLS backend");
        QTcpServer server;
        QVERIFY(server.listen(QHostAddress::LocalHost));
        using Event = StreamingRefinement::Event;
        StreamingRefinement stream(QStringLiteral("Test"),
            [](const QByteArray &name, const QByteArray &data) -> Event {
                return name == "done" ? Event{Event::Complete, {}} : Event{Event::Delta, QString::fromUtf8(data)};
            },
            [](const QByteArray &, const QString &fallback) { return fallback; },
            5000, 10000, nullptr, 200);
        QSignalSpy completed(&stream, &StreamingRefinement::completed);
        QSignalSpy failed(&stream, &StreamingRefinement::failed);
        const QUrl url(QStringLiteral("%1://127.0.0.1:%2/").arg(tls ? "https" : "http").arg(server.serverPort()));
        stream.start([url](bool) { return StreamingRefinement::Request{QNetworkRequest(url), "{}"}; }, {});
        QTRY_VERIFY(server.hasPendingConnections());
        QTcpSocket *socket = server.nextPendingConnection();
        if (tls) {
            QTRY_COMPARE_WITH_TIMEOUT(failed.size(), 1, 2000);
            const ProviderFailure failure = failed.first().first().value<ProviderFailure>();
            QCOMPARE(failure.kind, ProviderFailureKind::Timeout);
            QVERIFY2(failure.message.contains(QStringLiteral("could not connect")), qPrintable(failure.message));
            return;
        }
        QVERIFY(!readHttpRequest(socket, 1000).isEmpty());
        QTest::qWait(400);
        socket->write("HTTP/1.1 200 OK\r\nContent-Type: text/event-stream\r\n\r\n"
                      "data: hello\n\nevent: done\ndata: {}\n\n");
        QTRY_COMPARE_WITH_TIMEOUT(completed.size(), 1, 2000);
        QCOMPARE(completed.first().first().toString(), QStringLiteral("hello"));
        QCOMPARE(failed.size(), 0);
    }

    // A completion marker with no text ends the request at once, even while
    // the server holds the stream open.
    void emptyCompletionOnAnOpenStreamIsAnInvalidResult()
    {
        QTcpServer server;
        QVERIFY(server.listen(QHostAddress::LocalHost));
        using Event = StreamingRefinement::Event;
        StreamingRefinement stream(QStringLiteral("Test"),
            [](const QByteArray &name, const QByteArray &) {
                return name == "done" ? Event{Event::Complete, {}} : Event{};
            },
            [](const QByteArray &, const QString &fallback) { return fallback; },
            5000, 10000);
        QSignalSpy completed(&stream, &StreamingRefinement::completed);
        QSignalSpy failed(&stream, &StreamingRefinement::failed);
        const QUrl url(QStringLiteral("http://127.0.0.1:%1/").arg(server.serverPort()));
        stream.start([url](bool) { return StreamingRefinement::Request{QNetworkRequest(url), "{}"}; }, {});
        QTRY_VERIFY(server.hasPendingConnections());
        QTcpSocket *socket = server.nextPendingConnection();
        QVERIFY(!readHttpRequest(socket, 1000).isEmpty());
        const QByteArray done = "event: done\ndata: {}\n\n";
        socket->write("HTTP/1.1 200 OK\r\nContent-Type: text/event-stream\r\nTransfer-Encoding: chunked\r\n\r\n"
                      + QByteArray::number(done.size(), 16) + "\r\n" + done + "\r\n");
        QTRY_COMPARE_WITH_TIMEOUT(failed.size(), 1, 1000);
        const ProviderFailure failure = failed.first().first().value<ProviderFailure>();
        QCOMPARE(failure.kind, ProviderFailureKind::InvalidResult);
        QCOMPARE(failure.httpStatus, 200);
        QVERIFY2(failure.message.contains(QStringLiteral("empty response")), qPrintable(failure.message));
        QTRY_COMPARE_WITH_TIMEOUT(socket->state(), QAbstractSocket::UnconnectedState, 1000);
        QCOMPARE(completed.size(), 0);
    }

    void aTerminalEventEndsAnOpenStream_data()
    {
        QTest::addColumn<bool>("error");
        QTest::newRow("completed") << false;
        QTest::newRow("error") << true;
    }

    // The terminal event ends the request while the server still holds the
    // chunked stream open, and a handler that deletes the reply at once is
    // safe.
    void aTerminalEventEndsAnOpenStream()
    {
        QFETCH(bool, error);
        QTcpServer server;
        QVERIFY(server.listen(QHostAddress::LocalHost));
        EitherRefiner refiner(false);
        QSignalSpy completed(&refiner.openAi, &OpenAiRefiner::completed);
        QSignalSpy failed(&refiner.openAi, &OpenAiRefiner::failed);
        connect(&refiner.openAi, &OpenAiRefiner::failed, this,
                [] { QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete); });
        refiner.refine(server.serverPort());
        QTRY_VERIFY_WITH_TIMEOUT(server.hasPendingConnections(), 1000);
        QTcpSocket *socket = server.nextPendingConnection();
        QVERIFY(!readHttpRequest(socket, 1000).isEmpty());
        const QByteArray frames = refiner.textFrame("complete")
            + (error ? QByteArrayLiteral("event: error\ndata: {\"type\":\"error\",\"error\":{\"message\":\"failed\"}}\n\n")
                     : refiner.doneFrame());
        socket->write("HTTP/1.1 200 OK\r\nContent-Type: text/event-stream\r\nTransfer-Encoding: chunked\r\n\r\n"
                      + QByteArray::number(frames.size(), 16) + "\r\n" + frames + "\r\n");
        QTRY_COMPARE_WITH_TIMEOUT(socket->state(), QAbstractSocket::UnconnectedState, 1000);
        QCOMPARE(failed.size(), error ? 1 : 0);
        QCOMPARE(completed.size(), error ? 0 : 1);
        if (!error) QCOMPARE(completed.first().first().toString(), QStringLiteral("complete"));
    }

    void signOutStopsAStandardSpeedRetry()
    {
        FakeServer server;
        server.route("POST /responses", httpResponse("400 Bad Request", "application/json", "{}"));
        StreamingRefinement stream(QStringLiteral("ChatGPT"),
            [](const QByteArray &, const QByteArray &) { return StreamingRefinement::Event{}; },
            [](const QByteArray &, const QString &fallback) { return fallback; },
            2000, 5000);
        QSignalSpy failed(&stream, &StreamingRefinement::failed);
        bool signedIn = true;
        stream.start([&](bool) -> std::optional<StreamingRefinement::Request> {
            if (!signedIn) return std::nullopt;
            return StreamingRefinement::Request{QNetworkRequest(QUrl(server.origin() + "/responses")), "{}"};
        }, QStringLiteral("priority"));
        signedIn = false;
        QTRY_COMPARE(failed.size(), 1);
        QCOMPARE(failed.first().first().value<ProviderFailure>().kind, ProviderFailureKind::Authentication);
        QCOMPARE(server.requests.size(), 1);
    }

    void openAiRefinerRetriesAtStandardSpeedAndLatchesOnlyTheRefusedTier()
    {
        QTcpServer server;
        QVERIFY(server.listen(QHostAddress::LocalHost));
        OpenAiRefiner refiner;
        QSignalSpy completed(&refiner, &OpenAiRefiner::completed);
        const auto refine = [&](const QString &speed) {
            refiner.refine(QStringLiteral("hello"), {}, QStringLiteral("token"), {}, {},
                           QStringLiteral("http://127.0.0.1:%1/v1").arg(server.serverPort()), QStringLiteral("acct-id"),
                           QStringLiteral("gpt-6-astra"), QStringLiteral("low"), speed, QStringLiteral("balanced"), {});
        };
        const auto nextRequest = [&server](QTcpSocket **socket) {
            if (!QTest::qWaitFor([&server] { return server.hasPendingConnections(); }, 1000)) return QJsonObject();
            *socket = server.nextPendingConnection();
            return requestBody(readHttpRequest(*socket, 1000));
        };
        QTcpSocket *socket = nullptr;

        refine(QStringLiteral("ultrafast"));
        QCOMPARE(nextRequest(&socket).value(QStringLiteral("service_tier")).toString(), QStringLiteral("ultrafast"));
        socket->write(httpResponse("400 Bad Request", "application/json",
                                   R"({"error":{"message":"fast mode unavailable"}})"));
        QVERIFY(!nextRequest(&socket).contains(QStringLiteral("service_tier")));
        socket->write(httpResponse("200 OK", "text/event-stream",
                                   "event: response.output_text.delta\ndata: {\"delta\":\"standard-ok\"}\n\n"
                                   "event: response.completed\ndata: {}\n\n"));
        QTRY_COMPARE_WITH_TIMEOUT(completed.size(), 1, 1000);
        QCOMPARE(completed.first().first().toString(), QStringLiteral("standard-ok"));

        // Ultrafast was refused, not Fast, so Fast is still asked for.
        refine(QStringLiteral("fast"));
        QCOMPARE(nextRequest(&socket).value(QStringLiteral("service_tier")).toString(), QStringLiteral("priority"));
        refiner.cancel();
    }

    void fastFallbackSharesTheAbsoluteDeadline()
    {
        QTcpServer server;
        QVERIFY(server.listen(QHostAddress::LocalHost));
        EitherRefiner refiner(false, 1500, 2000);
        QSignalSpy failed(&refiner.openAi, &OpenAiRefiner::failed);

        QElapsedTimer elapsed;
        elapsed.start();
        refiner.refine(server.serverPort(), true);
        for (int attempt = 0; attempt < 2; ++attempt) {
            QTRY_VERIFY_WITH_TIMEOUT(server.hasPendingConnections(), 2500);
            QVERIFY(!readHttpRequest(server.nextPendingConnection(), 1000).isEmpty());
        }
        QTRY_COMPARE_WITH_TIMEOUT(failed.size(), 1, 4000);
        // A reset deadline would leave the second attempt running until its
        // inactivity timeout at 3000 ms. Leave 750 ms of scheduling headroom.
        QVERIFY2(elapsed.elapsed() < 2750, qPrintable(QString::number(elapsed.elapsed())));
    }

    void anthropicApiRefinerSendsFastModeForOpusAndRetriesWithout()
    {
        QTcpServer server;
        QVERIFY(server.listen(QHostAddress::LocalHost));
        EitherRefiner refiner(true);
        QSignalSpy completed(&refiner.claude, &AnthropicApiRefiner::completed);
        const auto nextRequest = [&server](QTcpSocket **socket) {
            if (!QTest::qWaitFor([&server] { return server.hasPendingConnections(); }, 1000)) return QByteArray();
            *socket = server.nextPendingConnection();
            return readHttpRequest(*socket, 1000);
        };
        const auto asksForFast = [](const QByteArray &request) {
            const bool header = request.left(request.indexOf("\r\n\r\n")).toLower().contains("anthropic-beta: fast-mode-2026-02-01");
            const bool speed = requestBody(request).value(QStringLiteral("speed")).toString() == QStringLiteral("fast");
            return header && speed;
        };
        QTcpSocket *socket = nullptr;

        refiner.refine(server.serverPort(), true);
        QVERIFY(asksForFast(nextRequest(&socket)));
        socket->write(httpResponse("200 OK", "text/event-stream",
                                   "event: error\ndata: {\"type\":\"error\",\"error\":{\"type\":\"invalid_request_error\","
                                   "\"message\":\"speed unsupported\"}}\n\n"));
        const QByteArray standard = nextRequest(&socket);
        QVERIFY(!standard.isEmpty() && !asksForFast(standard));
        socket->write(httpResponse("200 OK", "text/event-stream", refiner.textFrame("standard-ok") + refiner.doneFrame()));
        QTRY_COMPARE_WITH_TIMEOUT(completed.size(), 1, 1000);
        QCOMPARE(completed.first().first().toString(), QStringLiteral("standard-ok"));

        // The rejection latches: the next request skips the per-dictation
        // fast-mode probe instead of paying a failed round trip again.
        refiner.refine(server.serverPort(), true);
        QVERIFY(!requestBody(nextRequest(&socket)).contains(QStringLiteral("speed")));
        refiner.cancel();
    }

    void openAiRefinerFailsOnceWhenBothSpeedsFail()
    {
        QTcpServer server;
        QVERIFY(server.listen(QHostAddress::LocalHost));
        EitherRefiner refiner(false);
        QSignalSpy completed(&refiner.openAi, &OpenAiRefiner::completed);
        QSignalSpy failed(&refiner.openAi, &OpenAiRefiner::failed);
        refiner.refine(server.serverPort(), true);

        for (int attempt = 0; attempt < 2; ++attempt) {
            QTRY_VERIFY_WITH_TIMEOUT(server.hasPendingConnections(), 1000);
            QTcpSocket *socket = server.nextPendingConnection();
            QCOMPARE(requestBody(readHttpRequest(socket, 1000)).contains(QStringLiteral("service_tier")), attempt == 0);
            socket->write(httpResponse("400 Bad Request", "application/json", R"({"error":{"message":"nope"}})"));
        }

        QTRY_COMPARE_WITH_TIMEOUT(failed.size(), 1, 1000);
        QCOMPARE(completed.size(), 0);
        QVERIFY(!appRequestArrived(server, 100));
        QCOMPARE(failed.size(), 1);
    }

    // A delta reaches the live preview before the stream errors: retrying
    // would replay it, so the failure must be terminal.
    void anthropicApiRefinerDoesNotRetryAfterStreamedOutput()
    {
        QTcpServer server;
        QVERIFY(server.listen(QHostAddress::LocalHost));
        EitherRefiner refiner(true);
        QSignalSpy delta(&refiner.claude, &AnthropicApiRefiner::delta);
        QSignalSpy completed(&refiner.claude, &AnthropicApiRefiner::completed);
        QSignalSpy failed(&refiner.claude, &AnthropicApiRefiner::failed);
        refiner.refine(server.serverPort(), true);

        QTRY_VERIFY_WITH_TIMEOUT(server.hasPendingConnections(), 1000);
        QTcpSocket *socket = server.nextPendingConnection();
        QVERIFY(!readHttpRequest(socket, 1000).isEmpty());
        socket->write(httpResponse("200 OK", "text/event-stream",
                                   refiner.textFrame("partial")
                                       + "event: error\ndata: {\"type\":\"error\",\"error\":{\"message\":\"fast lane dropped\"}}\n\n"));

        QTRY_COMPARE_WITH_TIMEOUT(failed.size(), 1, 1000);
        QCOMPARE(delta.size(), 1);
        QCOMPARE(completed.size(), 0);
        QVERIFY(!appRequestArrived(server, 100));
    }
};

SPEECHER_TEST_SUITE(streaming_refinement, StreamingRefinementTests)

#include "test_streaming_refinement.moc"
