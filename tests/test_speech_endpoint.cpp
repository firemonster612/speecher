#include "common/test_prelude.h"
#include "common/test_http.h"
#include "core/EndpointSettings.h"
#include "providers/CustomEndpoints.h"
#include "providers/EndpointSpeechTranscriber.h"
#include "providers/SpeechAudio.h"

#include <QHttpMultiPart>
#include <QNetworkAccessManager>
#include <QNetworkReply>

using namespace speecher::test;

namespace {

void dictate(EndpointSpeechTranscriber &transcriber, const QString &origin, quint64 attempt = 1,
             const QStringList &vocabulary = {})
{
    SpeechSettings settings;
    settings.server.baseUrl = origin;
    settings.vocabulary = vocabulary;
    transcriber.startAttempt(attempt, settings, {});
    transcriber.sendAudio(attempt, QByteArray(640, '\0'));
    transcriber.finishInput(attempt);
}

} // namespace

class SpeechEndpointTests : public QObject {
    Q_OBJECT

private slots:
    void speechUploadIsA16kMonoWavWithTheOpenAiFields()
    {
        ServerSettings endpoint;
        endpoint.path = QStringLiteral("/inference");
        endpoint.apiKey = QStringLiteral("speech-key");
        const QByteArray pcm(3200, '\x01');

        FakeServer server;
        server.route("POST /inference", httpResponse("200 OK", "application/json", "{\"text\":\"ok\"}"));
        endpoint.baseUrl = server.origin();
        const SpeechEndpointUpload upload = speechEndpointUpload(endpoint, QStringLiteral("whisper-large-v3-turbo"), pcm, {},
                                                                 QStringLiteral("de"));
        QNetworkAccessManager network;
        QNetworkReply *reply = network.post(upload.request, upload.parts);
        upload.parts->setParent(reply);
        QTRY_VERIFY_WITH_TIMEOUT(reply->isFinished(), 2000);
        reply->deleteLater();

        QCOMPARE(server.requests.size(), 1);
        const QByteArray request = server.requests.first();
        QVERIFY(request.startsWith("POST /inference HTTP/1.1"));
        QVERIFY(headersOf(request).contains("authorization: bearer speech-key"));
        QVERIFY(headersOf(request).contains("content-type: multipart/form-data"));
        const QByteArray body = request.mid(request.indexOf("\r\n\r\n") + 4);
        QVERIFY(body.contains("name=\"file\"; filename=\"dictation.wav\""));
        QVERIFY(body.toLower().contains("content-type: audio/wav"));
        // RIFF header for 16 kHz, mono, 16-bit, followed by the samples.
        const int wav = body.indexOf("RIFF");
        QVERIFY(wav >= 0);
        QCOMPARE(body.mid(wav + 22, 2), QByteArray("\x01\x00", 2));
        QCOMPARE(body.mid(wav + 24, 4), QByteArray("\x80\x3e\x00\x00", 4));
        QCOMPARE(body.mid(wav + 34, 2), QByteArray("\x10\x00", 2));
        QCOMPARE(body.mid(wav + 44, pcm.size()), pcm);
        for (const QByteArray &field : {QByteArray("model\"\r\n\r\nwhisper-large-v3-turbo"),
                                       QByteArray("response_format\"\r\n\r\njson"),
                                       QByteArray("language\"\r\n\r\nde"),
                                       QByteArray("stream\"\r\n\r\ntrue")}) {
            QVERIFY2(body.contains(field), field.constData());
        }
        QVERIFY(!body.contains("name=\"prompt\""));
    }

    void speechUploadLeavesTheLanguageToTheServerForAutomatic()
    {
        FakeServer server;
        server.route("POST /v1/audio/transcriptions", httpResponse("200 OK", "application/json", "{\"text\":\"ok\"}"));
        EndpointSpeechTranscriber transcriber;
        QSignalSpy completed(&transcriber, &SpeechTranscriber::attemptCompleted);
        SpeechSettings settings;
        settings.server.baseUrl = server.origin();
        settings.language = QStringLiteral("auto");
        transcriber.startAttempt(1, settings, {});
        transcriber.sendAudio(1, QByteArray(640, '\0'));
        transcriber.finishInput(1);
        QTRY_COMPARE_WITH_TIMEOUT(completed.size(), 1, 2000);
        QVERIFY(!server.requests.first().contains("name=\"language\""));
    }

    // The endpoint gets what Claude Voice gets: 101 short terms send 100.
    void speechPromptUsesTheKeyTermLimits()
    {
        QStringList terms;
        for (int index = 1; index <= 101; ++index) {
            terms << QStringLiteral("term%1").arg(index, 4, 10, QLatin1Char('0'));
        }
        FakeServer server;
        server.route("POST /v1/audio/transcriptions", httpResponse("200 OK", "application/json", "{\"text\":\"ok\"}"));
        EndpointSpeechTranscriber transcriber;
        QSignalSpy completed(&transcriber, &SpeechTranscriber::attemptCompleted);
        dictate(transcriber, server.origin(), 1, terms);
        QTRY_COMPARE_WITH_TIMEOUT(completed.size(), 1, 2000);
        const QByteArray request = server.requests.first();
        QVERIFY(request.contains("term0001, term0002, "));
        QVERIFY(request.contains(", term0100\r\n"));
        QVERIFY(!request.contains("term0101"));
    }

    void endpointsRejectCrossOriginRedirects()
    {
        FakeServer destination;
        FakeServer server;
        const QByteArray redirect = "HTTP/1.1 307 Temporary Redirect\r\nLocation: " + destination.origin().toUtf8()
            + "/stolen\r\nContent-Length: 0\r\nConnection: close\r\n\r\n";
        server.route("POST /v1/audio/transcriptions", redirect);
        server.route("GET /v1/models", redirect);
        EndpointSpeechTranscriber transcriber;
        QSignalSpy failed(&transcriber, &SpeechTranscriber::failed);
        QSignalSpy completed(&transcriber, &SpeechTranscriber::attemptCompleted);
        dictate(transcriber, server.origin());
        QTRY_COMPARE_WITH_TIMEOUT(failed.size(), 1, 2000);
        QCOMPARE(completed.size(), 0);
        const auto failure = failed.first().first().value<SpeechFailure>();
        QVERIFY2(failure.message.contains(QStringLiteral("redirect"), Qt::CaseInsensitive), qPrintable(failure.message));

        ServerSettings endpoint;
        endpoint.baseUrl = server.origin();
        const auto check = checkSpeechEndpoint(endpoint);
        QVERIFY(!check.ok);
        QVERIFY2(check.message.contains(QStringLiteral("redirect"), Qt::CaseInsensitive), qPrintable(check.message));
        QCOMPARE(server.requests.size(), 2);
        QCOMPARE(destination.requests.size(), 0);
    }

    // Your server lists its models beside the transcriptions path it is set
    // to. One that answers without a list, as a server serving only the
    // transcription route does, works and asks for a model's name; a 5xx
    // fails.
    void theServerCheckFollowsItsPath_data()
    {
        QTest::addColumn<QString>("path");
        QTest::addColumn<QByteArray>("route");
        QTest::addColumn<QByteArray>("status");
        QTest::addColumn<bool>("ok");
        QTest::addColumn<QString>("message");
        QTest::newRow("listed") << QStringLiteral("/v1/audio/transcriptions") << QByteArray("GET /v1/models")
                                << QByteArray("200 OK") << true << QStringLiteral("Connected. Models available: 1.");
        QTest::newRow("under a prefix") << QStringLiteral("/api/v1/audio/transcriptions")
                                        << QByteArray("GET /api/v1/models") << QByteArray("200 OK") << true
                                        << QStringLiteral("Connected. Models available: 1.");
        QTest::newRow("refused") << QStringLiteral("/v1/audio/transcriptions") << QByteArray("GET /v1/models")
                                 << QByteArray("401 Unauthorized") << false
                                 << QStringLiteral("The server refused the API key (HTTP 401).");
        const QString noList = QStringLiteral("The server answered, but it lists no models. Type the model's name.");
        QTest::newRow("not found") << QStringLiteral("/v1/audio/transcriptions") << QByteArray("GET /nothing")
                                   << QByteArray("200 OK") << true << noList;
        QTest::newRow("server error") << QStringLiteral("/v1/audio/transcriptions") << QByteArray("GET /v1/models")
                                      << QByteArray("503 Service Unavailable") << false
                                      << QStringLiteral("The server answered HTTP 503.");
        QTest::newRow("whisper.cpp") << QStringLiteral("/inference") << QByteArray("GET /") << QByteArray("200 OK")
                                     << true << noList;
    }

    void theServerCheckFollowsItsPath()
    {
        QFETCH(QString, path);
        QFETCH(QByteArray, route);
        QFETCH(QByteArray, status);
        QFETCH(bool, ok);
        QFETCH(QString, message);
        FakeServer server;
        server.route(route, httpResponse(status, route == "GET /" ? "text/html" : "application/json",
                                         route == "GET /" ? "<html></html>" : "{\"data\":[{\"id\":\"whisper-1\"}]}"));
        ServerSettings endpoint;
        endpoint.baseUrl = server.origin();
        endpoint.path = path;
        const EndpointCheck check = checkSpeechEndpoint(endpoint);
        QCOMPARE(check.ok, ok);
        QCOMPARE(check.message, message);
    }

    void speechEndpointReadsAJsonTranscriptOnce()
    {
        FakeServer server;
        server.route("POST /v1/audio/transcriptions",
                     httpResponse("200 OK", "application/json", "{\"text\":\" Hello there. \"}"));
        EndpointSpeechTranscriber transcriber;
        QSignalSpy transcript(&transcriber, &SpeechTranscriber::attemptTranscript);
        QSignalSpy completed(&transcriber, &SpeechTranscriber::attemptCompleted);

        dictate(transcriber, server.origin(), 7);

        QTRY_COMPARE_WITH_TIMEOUT(completed.size(), 1, 2000);
        QCOMPARE(transcript.size(), 1);
        QCOMPARE(transcript.first().at(0).toULongLong(), 7ull);
        QCOMPARE(transcript.first().at(1).toString(), QStringLiteral("Hello there."));
        QCOMPARE(server.requests.size(), 1);
    }

    void speechEndpointReadsAStreamedTranscript_data()
    {
        QTest::addColumn<QByteArray>("stream");
        QTest::addColumn<QStringList>("partials");
        QTest::addColumn<QString>("text");
        QTest::newRow("openai")
            << QByteArray("event: transcript.text.delta\ndata: {\"type\":\"transcript.text.delta\",\"delta\":\"Hello\"}\n\n"
                          "data: {\"type\":\"transcript.text.delta\",\"delta\":\" world\"}\n\n"
                          "data: {\"type\":\"transcript.text.done\",\"text\":\"Hello, world.\"}\n\n")
            << QStringList{QStringLiteral("Hello"), QStringLiteral("Hello world")} << QStringLiteral("Hello, world.");
        // Speaches 0.9 sends one delta per segment and an empty done text.
        QTest::newRow("speaches-0.9")
            << QByteArray("data: {\"type\":\"transcript.text.delta\",\"delta\":\" Hello there.\",\"logprobs\":null}\n\n"
                          "data: {\"type\":\"transcript.text.delta\",\"delta\":\" How are you?\",\"logprobs\":null}\n\n"
                          "data: {\"type\":\"transcript.text.done\",\"text\":\"\",\"logprobs\":null}\n\n")
            << QStringList{QStringLiteral(" Hello there."), QStringLiteral(" Hello there. How are you?")}
            << QStringLiteral("Hello there. How are you?");
        // Speaches 0.8 sends each segment trimmed, as an untyped json transcription.
        QTest::newRow("speaches-0.8")
            << QByteArray("data: {\"text\":\"Hello there.\"}\n\ndata: {\"text\":\"How are you?\"}\n\n")
            << QStringList{QStringLiteral("Hello there."), QStringLiteral("Hello there. How are you?")}
            << QStringLiteral("Hello there. How are you?");
        QTest::newRow("speaches-0.8-chinese")
            << QByteArray("data: {\"text\":\"你好。\"}\n\ndata: {\"text\":\"2026年开始。\"}\n\n")
            << QStringList{QStringLiteral("你好。"), QStringLiteral("你好。2026年开始。")}
            << QStringLiteral("你好。2026年开始。");
    }

    void speechEndpointReadsAStreamedTranscript()
    {
        QFETCH(QByteArray, stream);
        QFETCH(QStringList, partials);
        QFETCH(QString, text);
        FakeServer server;
        server.route("POST /v1/audio/transcriptions", httpResponse("200 OK", "text/event-stream", stream));
        EndpointSpeechTranscriber transcriber;
        QSignalSpy partial(&transcriber, &SpeechTranscriber::partialTranscript);
        QSignalSpy transcript(&transcriber, &SpeechTranscriber::attemptTranscript);
        QSignalSpy completed(&transcriber, &SpeechTranscriber::attemptCompleted);

        dictate(transcriber, server.origin());

        QTRY_COMPARE_WITH_TIMEOUT(completed.size(), 1, 2000);
        QStringList streamed;
        for (const QList<QVariant> &signal : partial) streamed << signal.at(1).toString();
        QCOMPARE(streamed, partials);
        QCOMPARE(transcript.size(), 1);
        QCOMPARE(transcript.first().at(1).toString(), text);
    }

    // Rule A7: a failed upload is not sent again, and text the stream already
    // produced is kept as the dictation.
    void speechEndpointFailuresKeepStreamedTextAndAreNotRetried_data()
    {
        const QByteArray keepThis = "data: {\"type\":\"transcript.text.delta\",\"delta\":\"Keep this\"}\n\n";
        const QByteArray sseError = "event: error\ndata: {\"type\":\"error\",\"message\":\"model failed\"}\n\n";
        QTest::addColumn<QByteArray>("response");
        QTest::addColumn<QString>("message");
        QTest::addColumn<QString>("kept");
        QTest::addColumn<ProviderFailureKind>("kind");
        QTest::newRow("http-500") << httpResponse("500 Internal Server Error", "application/json",
                                                  "{\"error\":{\"message\":\"model not loaded\"}}")
                                  << "model not loaded" << QString() << ProviderFailureKind::Server;
        QTest::newRow("sse-error-before-output")
            << httpResponse("200 OK", "text/event-stream", sseError) << "model failed" << QString()
            << ProviderFailureKind::Server;
        QTest::newRow("sse-error-after-output")
            << httpResponse("200 OK", "text/event-stream", keepThis + sseError) << "model failed" << "Keep this"
            << ProviderFailureKind::Server;
        // The specific code outranks the generic type.
        QTest::newRow("sse-code-names-the-key")
            << httpResponse("200 OK", "text/event-stream",
                            "event: error\ndata: {\"type\":\"error\",\"error\":{\"type\":\"invalid_request_error\","
                            "\"code\":\"invalid_api_key\",\"message\":\"bad key\"}}\n\n")
            << "bad key" << QString() << ProviderFailureKind::Authentication;
        // A server that answers with anything but the transcript failed.
        QTest::newRow("http-200-html") << httpResponse("200 OK", "text/html", "<html>Sign in</html>")
                                       << "held no transcript" << QString() << ProviderFailureKind::InvalidResult;
        QTest::newRow("dropped-stream") << "HTTP/1.1 200 OK\r\nContent-Type: text/event-stream\r\n"
                                           "Content-Length: 10000\r\nConnection: close\r\n\r\n" + keepThis
                                        << QString() << "Keep this" << ProviderFailureKind::Network;
    }

    void speechEndpointFailuresKeepStreamedTextAndAreNotRetried()
    {
        QFETCH(QByteArray, response);
        QFETCH(QString, message);
        QFETCH(QString, kept);
        QFETCH(ProviderFailureKind, kind);
        FakeServer server;
        server.route("POST /v1/audio/transcriptions", response);
        EndpointSpeechTranscriber transcriber;
        QSignalSpy failed(&transcriber, &SpeechTranscriber::failed);
        QSignalSpy transcript(&transcriber, &SpeechTranscriber::attemptTranscript);
        QSignalSpy completed(&transcriber, &SpeechTranscriber::attemptCompleted);
        dictate(transcriber, server.origin());
        QTRY_COMPARE_WITH_TIMEOUT(failed.size(), 1, 2000);
        const SpeechFailure failure = failed.first().first().value<SpeechFailure>();
        QVERIFY2(failure.message.contains(message), qPrintable(failure.message));
        QCOMPARE(failure.kind, kind);
        QCOMPARE(failure.phase, SpeechPhase::Finalize);
        QVERIFY(!failure.retryable);
        QCOMPARE(transcript.size(), kept.isEmpty() ? 0 : 1);
        if (!kept.isEmpty()) QCOMPARE(transcript.first().at(1).toString(), kept);
        QTest::qWait(100);
        QCOMPARE(completed.size(), 0);
        QCOMPARE(server.requests.size(), 1);
    }

    // The server keeps the connection busy past the inactivity limit, then
    // goes quiet: the streamed text so far is the dictation.
    void speechEndpointKeepsStreamingPastTheInactivityLimitAndKeepsTextWhenItStalls()
    {
        QTcpServer server;
        QVERIFY(server.listen(QHostAddress::LocalHost));
        EndpointSpeechTranscriber transcriber(nullptr, 300, 5000);
        QSignalSpy partial(&transcriber, &SpeechTranscriber::partialTranscript);
        QSignalSpy transcript(&transcriber, &SpeechTranscriber::attemptTranscript);
        QSignalSpy completed(&transcriber, &SpeechTranscriber::attemptCompleted);
        QSignalSpy failed(&transcriber, &SpeechTranscriber::failed);

        dictate(transcriber, QStringLiteral("http://127.0.0.1:%1").arg(server.serverPort()));
        QTRY_VERIFY_WITH_TIMEOUT(server.hasPendingConnections(), 2000);
        QTcpSocket *socket = server.nextPendingConnection();
        QTRY_VERIFY_WITH_TIMEOUT(hasWholeRequest(socket), 2000);
        socket->write("HTTP/1.1 200 OK\r\nContent-Type: text/event-stream\r\n\r\n");
        for (const char *word : {"One", " two", " three", " four"}) {
            socket->write("data: {\"type\":\"transcript.text.delta\",\"delta\":\"" + QByteArray(word) + "\"}\n\n");
            socket->flush();
            QTest::qWait(150);
        }
        QCOMPARE(partial.last().at(1).toString(), QStringLiteral("One two three four"));
        QCOMPARE(failed.size(), 0);
        QCOMPARE(completed.size(), 0);

        QTRY_COMPARE_WITH_TIMEOUT(failed.size(), 1, 2000);
        QCOMPARE(completed.size(), 0);
        const auto failure = failed.first().first().value<SpeechFailure>();
        QCOMPARE(failure.phase, SpeechPhase::Finalize);
        QVERIFY(failure.message.contains(QStringLiteral("sent nothing")));
        QCOMPARE(failure.kind, ProviderFailureKind::Timeout);
        QVERIFY(!failure.retryable);
        QVERIFY(!appRequestArrived(server));
        QCOMPARE(transcript.size(), 1);
        QCOMPARE(transcript.first().at(1).toString(), QStringLiteral("One two three four"));
    }

    void speechEndpointCancelledMidFlightEmitsNothing()
    {
        QTcpServer server;
        QVERIFY(server.listen(QHostAddress::LocalHost));
        EndpointSpeechTranscriber transcriber;
        QSignalSpy partial(&transcriber, &SpeechTranscriber::partialTranscript);
        QSignalSpy transcript(&transcriber, &SpeechTranscriber::attemptTranscript);
        QSignalSpy completed(&transcriber, &SpeechTranscriber::attemptCompleted);
        QSignalSpy failed(&transcriber, &SpeechTranscriber::failed);

        dictate(transcriber, QStringLiteral("http://127.0.0.1:%1").arg(server.serverPort()), 4);
        QTRY_VERIFY_WITH_TIMEOUT(server.hasPendingConnections(), 2000);
        QTcpSocket *socket = server.nextPendingConnection();
        QTRY_VERIFY_WITH_TIMEOUT(hasWholeRequest(socket), 2000);
        transcriber.cancelAttempt(4);
        socket->write(httpResponse("200 OK", "application/json", "{\"text\":\"too late\"}"));
        socket->flush();

        QTest::qWait(200);
        QCOMPARE(partial.size() + transcript.size() + completed.size() + failed.size(), 0);
    }

    // A recording's utterances go up one at a time, each once the one before
    // has answered, with the key terms and then the last 200 characters of
    // the text before it, from a word's start, as its prompt. Each text is a
    // final, and the quiet outside the utterances is not sent.
    void speechEndpointTranscribesEachUtteranceInTurnAfterTheTextBefore()
    {
        QTcpServer server;
        QVERIFY(server.listen(QHostAddress::LocalHost));
        EndpointSpeechTranscriber transcriber;
        QSignalSpy finals(&transcriber, &SpeechTranscriber::finalTranscript);
        QSignalSpy transcript(&transcriber, &SpeechTranscriber::attemptTranscript);
        QSignalSpy completed(&transcriber, &SpeechTranscriber::attemptCompleted);
        SpeechSettings settings;
        settings.server.baseUrl = QStringLiteral("http://127.0.0.1:%1").arg(server.serverPort());
        settings.vocabulary = {QStringLiteral("Speecher")};
        transcriber.startAttempt(1, settings, {.cutIntoUtterances = true});
        transcriber.beginUtterance(1);
        transcriber.sendAudio(1, QByteArray(640, 'a'));
        transcriber.endUtterance(1);
        transcriber.beginUtterance(1);
        transcriber.sendAudio(1, QByteArray(640, 'b'));
        transcriber.endUtterance(1);
        transcriber.sendAudio(1, QByteArray(640, 'c'));
        transcriber.finishInput(1);

        QTRY_VERIFY_WITH_TIMEOUT(server.hasPendingConnections(), 2000);
        QTcpSocket *first = server.nextPendingConnection();
        const QByteArray firstRequest = readHttpRequest(first, 2000);
        QVERIFY(firstRequest.contains(QByteArray(640, 'a')));
        QVERIFY(!firstRequest.contains(QByteArray(640, 'b')));
        QVERIFY(firstRequest.contains("name=\"prompt\"\r\n\r\nSpeecher\r\n"));
        QVERIFY(!appRequestArrived(server, 100));
        // 282 characters: the tail starts 200 from the end, part way into a
        // "word", so at the next.
        const QString firstText = QStringLiteral("word ").repeated(50) + QStringLiteral("Can you look at the retry logic?");
        first->write(httpResponse("200 OK", "application/json", QJsonDocument(QJsonObject{{QStringLiteral("text"), firstText}}).toJson()));
        first->flush();

        QTRY_VERIFY_WITH_TIMEOUT(server.hasPendingConnections(), 2000);
        QTcpSocket *second = server.nextPendingConnection();
        const QByteArray secondRequest = readHttpRequest(second, 2000);
        QVERIFY(secondRequest.contains(QByteArray(640, 'b')));
        const QByteArray prompt = "name=\"prompt\"\r\n\r\nSpeecher. " + QByteArray("word ").repeated(33)
            + "Can you look at the retry logic?\r\n";
        QVERIFY2(secondRequest.contains(prompt), secondRequest.constData());
        second->write(httpResponse("200 OK", "application/json", "{\"text\":\" It drops the last chunk. \"}"));
        second->flush();

        QTRY_COMPARE_WITH_TIMEOUT(completed.size(), 1, 2000);
        QCOMPARE(finals.size(), 2);
        QCOMPARE(finals.at(0).at(1).toString(), firstText);
        QCOMPARE(finals.at(1).at(1).toString(), QStringLiteral("It drops the last chunk."));
        QCOMPARE(transcript.size(), 0);
        QVERIFY(!appRequestArrived(server, 100));
    }

    // A server slower than the speech falls at most two minutes behind: past
    // that the oldest utterance waiting goes, reported, and the next goes up.
    void speechEndpointDropsTheOldestUtteranceWaitingPastTwoMinutes()
    {
        FakeServer server;
        server.route("POST /v1/audio/transcriptions", httpResponse("200 OK", "application/json", "{\"text\":\"Yes.\"}"));
        EndpointSpeechTranscriber transcriber;
        QSignalSpy finals(&transcriber, &SpeechTranscriber::finalTranscript);
        QSignalSpy dropped(&transcriber, &SpeechTranscriber::utteranceFailed);
        SpeechSettings settings;
        settings.server.baseUrl = server.origin();
        transcriber.startAttempt(1, settings, {.cutIntoUtterances = true});
        // The first goes up at once; the rest wait for it to answer.
        const auto utterance = [&transcriber](char fill, int seconds) {
            transcriber.beginUtterance(1);
            transcriber.sendAudio(1, QByteArray(seconds * kSpeechBytesPerSecond, fill));
            transcriber.endUtterance(1);
        };
        utterance('a', 1);
        utterance('b', 60);
        utterance('c', 60);
        QCOMPARE(dropped.size(), 0);
        utterance('d', 1);
        QCOMPARE(dropped.size(), 1);
        QCOMPARE(dropped.first().first().value<SpeechFailure>().message,
                 QStringLiteral("Speech endpoint fell behind the speech; 60 s of it went untranscribed"));

        QTRY_COMPARE_WITH_TIMEOUT(finals.size(), 3, 5000);
        QCOMPARE(server.requests.size(), 3);
        QVERIFY(server.requests.at(0).contains(QByteArray(640, 'a')));
        QVERIFY(server.requests.at(1).contains(QByteArray(640, 'c')));
        QVERIFY(server.requests.at(2).contains(QByteArray(640, 'd')));
    }

    // An utterance the server hears no words in is still answered: its final
    // is empty.
    void speechEndpointAnswersAnUtteranceWithNoWordsWithAnEmptyFinal()
    {
        FakeServer server;
        server.route("POST /v1/audio/transcriptions", httpResponse("200 OK", "application/json", "{\"text\":\" \"}"));
        EndpointSpeechTranscriber transcriber;
        QSignalSpy finals(&transcriber, &SpeechTranscriber::finalTranscript);
        SpeechSettings settings;
        settings.server.baseUrl = server.origin();
        transcriber.startAttempt(1, settings, {.cutIntoUtterances = true});
        transcriber.beginUtterance(1);
        transcriber.sendAudio(1, QByteArray(640, 'a'));
        transcriber.endUtterance(1);

        QTRY_COMPARE_WITH_TIMEOUT(finals.size(), 1, 2000);
        QCOMPARE(finals.first().at(1).toString(), QString());
    }
};

SPEECHER_TEST_SUITE(speech_endpoint, SpeechEndpointTests)

#include "test_speech_endpoint.moc"
