#include "common/test_prelude.h"
#include "common/test_auth.h"
#include "common/test_doubles.h"
#include "common/test_http.h"

#include <QScopeGuard>
#include <QTcpServer>

#include <cmath>
#include "providers/ClaudeSpeechTranscriber.h"
#include "providers/AudioPieces.h"
#include "providers/CodexDictationClient.h"
#include "providers/CodexSpeechTranscriber.h"

using namespace speecher::test;

class CodexDictationTests : public QObject {
    Q_OBJECT

private slots:
#ifdef SPEECHER_WITH_QT_WEBSOCKETS
    void clientMatchesTheCodexDictationProtocol()
    {
        QWebSocketServer server(QStringLiteral("speecher-test"), QWebSocketServer::NonSecureMode);
        server.setSupportedSubprotocols({QStringLiteral("openai-bearer.test-token")});
        QVERIFY(server.listen(QHostAddress::LocalHost));

        QWebSocket *peer = nullptr;
        QStringList messages;
        connect(&server, &QWebSocketServer::newConnection, this, [&] {
            peer = server.nextPendingConnection();
            connect(peer, &QWebSocket::textMessageReceived, this,
                    [&messages](const QString &message) { messages.append(message); });
        });

        CodexDictationClient client;
        QSignalSpy connected(&client, &CodexDictationClient::connected);
        QSignalSpy final(&client, &CodexDictationClient::finalTranscript);
        QSignalSpy completed(&client, &CodexDictationClient::completed);
        QSignalSpy failed(&client, &CodexDictationClient::failed);
        client.start(QUrl(QStringLiteral("ws://127.0.0.1:%1/dictation/stream")
                              .arg(server.serverPort())),
                     QStringLiteral("test-token"),
                     16000, QStringLiteral("auto"));

        QTRY_VERIFY_WITH_TIMEOUT(peer, 1000);
        QCOMPARE(peer->subprotocol(), QStringLiteral("openai-bearer.test-token"));
        QVERIFY(peer->request().header(QNetworkRequest::UserAgentHeader)
                    .toString().contains(QStringLiteral("Chrome/")));
        QTRY_COMPARE_WITH_TIMEOUT(messages.size(), 1, 1000);
        const QJsonObject start = QJsonDocument::fromJson(messages.takeFirst().toUtf8()).object();
        QCOMPARE(start.value(QStringLiteral("type")).toString(), QStringLiteral("session.start"));
        const QJsonObject config = start.value(QStringLiteral("config")).toObject();
        QCOMPARE(config.value(QStringLiteral("input_audio_format")).toString(), QStringLiteral("pcm16"));
        QCOMPARE(config.value(QStringLiteral("sample_rate_hz")).toInt(), 16000);
        QCOMPARE(config.value(QStringLiteral("num_channels")).toInt(), 1);
        QCOMPARE(config.value(QStringLiteral("max_buffer_size_bytes")).toInt(), 4 * 1024 * 1024);
        QCOMPARE(config.value(QStringLiteral("max_utterance_duration_ms")).toInt(), 30000);
        QCOMPARE(config.value(QStringLiteral("session_ttl_ms")).toInt(), 300000);
        QCOMPARE(config.value(QStringLiteral("provider_mode")).toString(), QStringLiteral("streaming_sse"));
        QCOMPARE(config.value(QStringLiteral("transcript_delivery_mode")).toString(), QStringLiteral("segment"));
        QVERIFY(!config.contains(QStringLiteral("language")));
        const QJsonObject vad = config.value(QStringLiteral("vad")).toObject();
        QCOMPARE(vad.value(QStringLiteral("type")).toString(), QStringLiteral("server_vad"));
        QCOMPARE(vad.value(QStringLiteral("threshold")).toDouble(), 0.5);
        QCOMPARE(vad.value(QStringLiteral("prefix_padding_ms")).toInt(), 300);
        QCOMPARE(vad.value(QStringLiteral("silence_duration_ms")).toInt(), 500);

        peer->sendTextMessage(QStringLiteral(
            R"({"type":"session.started","sequence_no":1,"session":{"session_id":"s1","status":"active","config":{"provider_mode":"streaming_sse","transcript_delivery_mode":"final_only"}}})"));
        QTRY_COMPARE_WITH_TIMEOUT(connected.count(), 1, 1000);

        const QByteArray pcm = QByteArray::fromHex("0102ff00");
        client.sendAudio(pcm);
        QTRY_COMPARE_WITH_TIMEOUT(messages.size(), 1, 1000);
        const QJsonObject append = QJsonDocument::fromJson(messages.takeFirst().toUtf8()).object();
        QCOMPARE(append.value(QStringLiteral("type")).toString(), QStringLiteral("audio.append"));
        QCOMPARE(QByteArray::fromBase64(append.value(QStringLiteral("audio")).toString().toUtf8()), pcm);

        QSignalSpy partial(&client, &CodexDictationClient::partialTranscript);
        peer->sendTextMessage(QStringLiteral(
            R"({"type":"transcript.segment","sequence_no":2,"utterance_id":"u1","revision":1,"text":" hello"})"));
        QTRY_COMPARE_WITH_TIMEOUT(partial.count(), 1, 1000);
        QCOMPARE(partial.first().first().toString(), QStringLiteral("hello"));
        peer->sendTextMessage(QStringLiteral(
            R"({"type":"transcript.segment","sequence_no":2,"utterance_id":"u1","revision":2,"text":" hello from"})"));
        QTRY_COMPARE_WITH_TIMEOUT(partial.count(), 2, 1000);
        QCOMPARE(partial.last().first().toString(), QStringLiteral("hello from"));

        peer->sendTextMessage(QStringLiteral(
            R"({"type":"transcript.final","sequence_no":2,"utterance_id":"u1","revision":1,"text":"hello from Codex"})"));
        QTRY_COMPARE_WITH_TIMEOUT(final.count(), 1, 1000);
        QCOMPARE(final.first().first().toString(), QStringLiteral("hello from Codex"));
        peer->sendTextMessage(QStringLiteral(
            R"({"type":"transcript.final","sequence_no":2,"utterance_id":"u1","revision":1,"text":"hello from Codex"})"));
        QTest::qWait(20);
        QCOMPARE(final.count(), 1);
        peer->sendTextMessage(QStringLiteral(
            R"({"type":"transcript.segment","sequence_no":3,"utterance_id":"u1","revision":3,"text":" stale segment"})"));
        QTest::qWait(20);
        QCOMPARE(partial.count(), 2);

        client.stop();
        QTRY_COMPARE_WITH_TIMEOUT(messages.size(), 2, 1000);
        QCOMPARE(QJsonDocument::fromJson(messages.at(0).toUtf8()).object(),
                 QJsonObject({{QStringLiteral("type"), QStringLiteral("audio.flush")},
                              {QStringLiteral("reason"), QStringLiteral("client")}}));
        QCOMPARE(QJsonDocument::fromJson(messages.at(1).toUtf8()).object(),
                 QJsonObject({{QStringLiteral("type"), QStringLiteral("session.close")}}));
        peer->sendTextMessage(QStringLiteral(
            R"({"type":"session.updated","sequence_no":3,"session":{"session_id":"s1","status":"closed","config":{"provider_mode":"streaming_sse","transcript_delivery_mode":"final_only"}}})"));
        QTRY_COMPARE_WITH_TIMEOUT(completed.count(), 1, 1000);
        QCOMPARE(failed.count(), 0);
        peer->deleteLater();
    }

    void codexSessionStartNamesAFixedSpokenLanguage()
    {
        QWebSocketServer server(QStringLiteral("speecher-test"), QWebSocketServer::NonSecureMode);
        server.setSupportedSubprotocols({QStringLiteral("openai-bearer.test-token")});
        QVERIFY(server.listen(QHostAddress::LocalHost));
        QStringList messages;
        connect(&server, &QWebSocketServer::newConnection, this, [&] {
            connect(server.nextPendingConnection(), &QWebSocket::textMessageReceived, this,
                    [&messages](const QString &message) { messages.append(message); });
        });
        CodexDictationClient client;
        client.start(QUrl(QStringLiteral("ws://127.0.0.1:%1/dictation/stream").arg(server.serverPort())),
                     QStringLiteral("test-token"), 16000, QStringLiteral("de"));
        QTRY_COMPARE_WITH_TIMEOUT(messages.size(), 1, 1000);
        const QJsonObject config =
            QJsonDocument::fromJson(messages.first().toUtf8()).object().value(QStringLiteral("config")).toObject();
        QCOMPARE(config.value(QStringLiteral("language")).toString(), QStringLiteral("de"));
    }

    // A file is sent faster than real time, so the service is still
    // transcribing it when the client asks to close. Text arriving meanwhile
    // keeps the close waiting; only a service that goes quiet times out.
    void codexCloseWaitsWhileTextKeepsComing()
    {
        QWebSocketServer server(QStringLiteral("speecher-test"), QWebSocketServer::NonSecureMode);
        server.setSupportedSubprotocols({QStringLiteral("openai-bearer.test-token")});
        QVERIFY(server.listen(QHostAddress::LocalHost));
        CodexDictationClient client(nullptr, 300);
        QSignalSpy connected(&client, &CodexDictationClient::connected);
        QSignalSpy failed(&client, &CodexDictationClient::failed);
        client.start(QUrl(QStringLiteral("ws://127.0.0.1:%1/dictation/stream").arg(server.serverPort())),
                     QStringLiteral("test-token"), 16000, QStringLiteral("auto"));
        QTRY_VERIFY_WITH_TIMEOUT(server.hasPendingConnections(), 1000);
        std::unique_ptr<QWebSocket> peer(server.nextPendingConnection());
        peer->sendTextMessage(QStringLiteral(
            R"({"type":"session.started","sequence_no":1,"session":{"session_id":"s1","status":"active","config":{}}})"));
        QTRY_COMPARE_WITH_TIMEOUT(connected.count(), 1, 1000);

        client.stop();
        // Twice the close timeout in all, text every 150 ms.
        for (int i = 0; i < 4; ++i) {
            QTest::qWait(150);
            peer->sendTextMessage(QStringLiteral(
                R"({"type":"transcript.segment","sequence_no":2,"utterance_id":"u%1","text":"still going"})").arg(i));
        }
        QTest::qWait(100);
        QCOMPARE(failed.count(), 0);

        QTRY_COMPARE_WITH_TIMEOUT(failed.count(), 1, 1000);
        QCOMPARE(failed.first().at(2).value<SpeechPhase>(), SpeechPhase::Finalize);
    }

    // The service drops a session once session_ttl_ms passes with no audio and
    // says nothing; the next audio.append gets session_not_found. A stream
    // that stops sending audio keeps it alive with silence until the client
    // asks to close, and never mixes silence into audio that is flowing.
    void codexIdleStreamKeepsTheSessionAlive()
    {
        QWebSocketServer server(QStringLiteral("speecher-test"), QWebSocketServer::NonSecureMode);
        server.setSupportedSubprotocols({QStringLiteral("openai-bearer.test-token")});
        QVERIFY(server.listen(QHostAddress::LocalHost));
        CodexDictationClient client(nullptr, 8000, 300);
        QSignalSpy connected(&client, &CodexDictationClient::connected);
        client.start(QUrl(QStringLiteral("ws://127.0.0.1:%1/dictation/stream").arg(server.serverPort())),
                     QStringLiteral("test-token"), 16000, QStringLiteral("auto"));
        QTRY_VERIFY_WITH_TIMEOUT(server.hasPendingConnections(), 1000);
        std::unique_ptr<QWebSocket> peer(server.nextPendingConnection());
        QList<QByteArray> audio;
        bool closeRequested = false;
        connect(peer.get(), &QWebSocket::textMessageReceived, this, [&](const QString &message) {
            const QJsonObject event = QJsonDocument::fromJson(message.toUtf8()).object();
            const QString type = event.value(QStringLiteral("type")).toString();
            if (type == QStringLiteral("audio.append")) {
                audio.append(QByteArray::fromBase64(event.value(QStringLiteral("audio")).toString().toLatin1()));
            }
            closeRequested = closeRequested || type == QStringLiteral("session.close");
        });
        peer->sendTextMessage(QStringLiteral(
            R"({"type":"session.started","sequence_no":1,"session":{"session_id":"s1","status":"active","config":{}}})"));
        QTRY_COMPARE_WITH_TIMEOUT(connected.count(), 1, 1000);

        // Audio every 50 ms for about three keep-alive intervals.
        const QByteArray speech = QByteArray::fromHex("0102ff00");
        const QByteArray silence(3200, '\0');
        constexpr int speechFrames = 16;
        for (int i = 0; i < speechFrames; ++i) {
            client.sendAudio(speech);
            QTest::qWait(50);
        }
        QTRY_VERIFY_WITH_TIMEOUT(audio.count(speech) == speechFrames, 1000);
        const qsizetype firstSilence = audio.indexOf(silence);
        QVERIFY2(firstSilence == -1 || firstSilence >= speechFrames,
                 "a keep-alive was sent while audio was flowing");

        // Idle: a keep-alive every interval.
        QTRY_VERIFY_WITH_TIMEOUT(audio.size() >= speechFrames + 2, 2000);
        QCOMPARE(audio.mid(speechFrames), QList<QByteArray>(audio.size() - speechFrames, silence));

        client.stop();
        QTRY_VERIFY_WITH_TIMEOUT(closeRequested, 1000);
        const qsizetype sent = audio.size();
        QTest::qWait(300);
        QCOMPARE(audio.size(), sent);
    }

    // A recording ends each utterance with a flush and keeps the session: no
    // close, and an idle stream still gets its keep-alive. Ends asked for
    // before session.started each follow the audio that waited for them.
    void codexEndsAnUtteranceAndKeepsTheSession()
    {
        QWebSocketServer server(QStringLiteral("speecher-test"), QWebSocketServer::NonSecureMode);
        server.setSupportedSubprotocols({QStringLiteral("openai-bearer.test-token")});
        QVERIFY(server.listen(QHostAddress::LocalHost));
        CodexDictationClient client(nullptr, 8000, 300);
        QSignalSpy connected(&client, &CodexDictationClient::connected);
        client.start(QUrl(QStringLiteral("ws://127.0.0.1:%1/dictation/stream").arg(server.serverPort())),
                     QStringLiteral("test-token"), 16000, QStringLiteral("auto"));
        QTRY_VERIFY_WITH_TIMEOUT(server.hasPendingConnections(), 1000);
        std::unique_ptr<QWebSocket> peer(server.nextPendingConnection());
        QStringList types;
        connect(peer.get(), &QWebSocket::textMessageReceived, this, [&](const QString &message) {
            const QString type =
                QJsonDocument::fromJson(message.toUtf8()).object().value(QStringLiteral("type")).toString();
            if (type != QStringLiteral("session.start")) {
                types << type;
            }
        });

        const QByteArray speech = QByteArray::fromHex("0102ff00");
        for (int utterance = 0; utterance < 2; ++utterance) {
            client.sendAudio(speech);
            client.endUtterance();
        }
        peer->sendTextMessage(QStringLiteral(
            R"({"type":"session.started","sequence_no":1,"session":{"session_id":"s1","status":"active","config":{}}})"));
        QTRY_COMPARE_WITH_TIMEOUT(connected.count(), 1, 1000);
        client.sendAudio(speech);
        client.endUtterance();
        QTRY_COMPARE_WITH_TIMEOUT(types.size(), 6, 1000);
        const QStringList utterance{QStringLiteral("audio.append"), QStringLiteral("audio.flush")};
        QCOMPARE(types, utterance + utterance + utterance);

        // Idle after the flush: the keep-alive's silence, and still no close.
        QTRY_VERIFY_WITH_TIMEOUT(types.size() >= 7, 1000);
        QCOMPARE(types.at(6), QStringLiteral("audio.append"));
        QVERIFY(!types.contains(QStringLiteral("session.close")));
    }

    void codexDictationClientEndsAStreamOnAnyServiceEnd_data()
    {
        QTest::addColumn<bool>("sessionStarted");
        QTest::addColumn<bool>("dropped");
        QTest::addColumn<bool>("finishing");
        QTest::addColumn<std::optional<SpeechPhase>>("failedPhase");
        QTest::newRow("clean close while streaming") << true << false << false << std::optional<SpeechPhase>();
        QTest::newRow("dropped while streaming") << true << true << false << std::optional<SpeechPhase>();
        QTest::newRow("dropped while finalizing") << true << true << true << std::optional(SpeechPhase::Finalize);
        QTest::newRow("dropped before session.started") << false << true << false << std::optional(SpeechPhase::Connect);
    }

    // Qt cannot tell a service's clean close from a drop, so any end of a live
    // session is the service ending it; before session.started, or once the
    // client asked to finish, an end is still a failure.
    void codexDictationClientEndsAStreamOnAnyServiceEnd()
    {
        QFETCH(bool, sessionStarted);
        QFETCH(bool, dropped);
        QFETCH(bool, finishing);
        QFETCH(std::optional<SpeechPhase>, failedPhase);
        QWebSocketServer server(QStringLiteral("speecher-test"), QWebSocketServer::NonSecureMode);
        server.setSupportedSubprotocols({QStringLiteral("openai-bearer.test-token")});
        QVERIFY(server.listen(QHostAddress::LocalHost));

        CodexDictationClient client;
        QSignalSpy connected(&client, &CodexDictationClient::connected);
        QSignalSpy completed(&client, &CodexDictationClient::completed);
        QSignalSpy failed(&client, &CodexDictationClient::failed);
        QSignalSpy closed(&client, &CodexDictationClient::closed);
        client.start(QUrl(QStringLiteral("ws://127.0.0.1:%1/dictation/stream")
                              .arg(server.serverPort())),
                     QStringLiteral("test-token"),
                     16000, QStringLiteral("auto"));
        QTRY_VERIFY_WITH_TIMEOUT(server.hasPendingConnections(), 1000);
        std::unique_ptr<QWebSocket> peer(server.nextPendingConnection());
        QSignalSpy serverMessages(peer.get(), &QWebSocket::textMessageReceived);
        if (sessionStarted) {
            peer->sendTextMessage(QStringLiteral(
                R"({"type":"session.started","sequence_no":1,"session":{"session_id":"s1","status":"active","config":{"provider_mode":"streaming_sse","transcript_delivery_mode":"final_only"}}})"));
            QTRY_COMPARE_WITH_TIMEOUT(connected.count(), 1, 1000);
        }
        if (finishing) {
            client.stop();
            QTRY_VERIFY_WITH_TIMEOUT(serverMessages.contains(
                                         QVariantList{QStringLiteral("{\"type\":\"session.close\"}")}), 1000);
        }

        if (dropped) {
            peer->abort();
        } else {
            peer->close();
        }
        QTRY_COMPARE_WITH_TIMEOUT(closed.count(), 1, 1000);
        if (!failedPhase) {
            QCOMPARE(completed.count(), 1);
            QCOMPARE(failed.count(), 0);
        } else {
            QCOMPARE(completed.count(), 0);
            QCOMPARE(failed.count(), 1);
            QCOMPARE(failed.first().at(1).toBool(), true);
            QCOMPARE(failed.first().at(2).value<SpeechPhase>(), *failedPhase);
        }
    }

    void codexDictationClientClassifiesARefusedConnection_data()
    {
        QTest::addColumn<QByteArray>("statusLine");
        QTest::addColumn<SpeechPhase>("phase");
        QTest::addColumn<ProviderFailureKind>("kind");
        QTest::newRow("403") << QByteArray("403 Forbidden") << SpeechPhase::Authentication
                             << ProviderFailureKind::Authentication;
        QTest::newRow("429") << QByteArray("429 Too Many Requests") << SpeechPhase::Connect
                             << ProviderFailureKind::RateLimited;
        QTest::newRow("503") << QByteArray("503 Service Unavailable") << SpeechPhase::Connect
                             << ProviderFailureKind::Server;
        QTest::newRow("no server") << QByteArray() << SpeechPhase::Connect << ProviderFailureKind::Network;
    }

    // The upgrade is refused with statusLine, or nothing listens without one.
    void codexDictationClientClassifiesARefusedConnection()
    {
        QFETCH(QByteArray, statusLine);
        QFETCH(SpeechPhase, phase);
        QFETCH(ProviderFailureKind, kind);
        QTcpServer server;
        QVERIFY(server.listen(QHostAddress::LocalHost));
        // Without a status line, port 1, where nothing listens.
        const quint16 port = statusLine.isEmpty() ? 1 : server.serverPort();
        connect(&server, &QTcpServer::newConnection, this, [&server, statusLine] {
            QTcpSocket *socket = server.nextPendingConnection();
            connect(socket, &QTcpSocket::readyRead, socket, [socket, statusLine] {
                socket->readAll();
                socket->write("HTTP/1.1 " + statusLine + "\r\nContent-Length: 0\r\n\r\n");
            });
        });

        CodexDictationClient client;
        QSignalSpy failed(&client, &CodexDictationClient::failed);
        client.start(QUrl(QStringLiteral("ws://127.0.0.1:%1/dictation/stream").arg(port)),
                     QStringLiteral("invalid-token"),
                     16000,
                     QStringLiteral("auto"));

        // Windows retries a refused loopback connect for about 2 s.
        QTRY_COMPARE_WITH_TIMEOUT(failed.count(), 1, 8000);
        QCOMPARE(failed.first().at(1).toBool(), kind != ProviderFailureKind::Authentication);
        QCOMPARE(failed.first().at(2).value<SpeechPhase>(), phase);
        QCOMPARE(failed.first().at(3).value<ProviderFailureKind>(), kind);
    }

    void codexSessionEndedByTheServiceRollsOverWithoutLosingDictation_data()
    {
        QTest::addColumn<bool>("retranscribe");
        QTest::newRow("streamed transcript") << false;
        QTest::newRow("final retranscribe") << true;
    }

    // The service can end a session mid-dictation with a clean close
    // (session.updated status=closed) while the person is still talking.
    void codexSessionEndedByTheServiceRollsOverWithoutLosingDictation()
    {
        QFETCH(bool, retranscribe);
        QTemporaryDir credentials;
        QVERIFY(writeCliProxyAccount(credentials.path(), QStringLiteral("codex-a@example.com.json"),
                                     QStringLiteral("codex"), QStringLiteral("codex-token"),
                                     QDateTime::currentDateTimeUtc().addSecs(3600)));
        QWebSocketServer server(QStringLiteral("speecher-test"), QWebSocketServer::NonSecureMode);
        server.setSupportedSubprotocols({QStringLiteral("chatgpt-dictation")});
        QVERIFY(server.listen(QHostAddress::LocalHost));
        QTcpServer http;
        QVERIFY(http.listen(QHostAddress::LocalHost));
        qputenv("SPEECHER_CODEX_DICTATION_URL",
                QStringLiteral("ws://127.0.0.1:%1/dictation/stream")
                    .arg(server.serverPort()).toUtf8());
        qputenv("SPEECHER_CODEX_TRANSCRIBE_URL",
                QStringLiteral("http://127.0.0.1:%1/transcribe").arg(http.serverPort()).toUtf8());
        const int stableAttemptMs = SpeechAttemptPolicy::stableAttemptMs();
        SpeechAttemptPolicy::setStableAttemptMs(0);
        const auto restore = qScopeGuard([stableAttemptMs] {
            qunsetenv("SPEECHER_CODEX_DICTATION_URL");
            qunsetenv("SPEECHER_CODEX_TRANSCRIBE_URL");
            SpeechAttemptPolicy::setStableAttemptMs(stableAttemptMs);
        });

        QList<QWebSocket *> peers;
        QList<QStringList> audioByPeer;
        connect(&server, &QWebSocketServer::newConnection, this, [&] {
            QWebSocket *peer = server.nextPendingConnection();
            const qsizetype index = peers.size();
            peers.append(peer);
            audioByPeer.append(QStringList());
            connect(peer, &QWebSocket::textMessageReceived, this, [&audioByPeer, index](const QString &message) {
                const QJsonObject event = QJsonDocument::fromJson(message.toUtf8()).object();
                if (event.value(QStringLiteral("type")).toString() == QStringLiteral("audio.append")) {
                    audioByPeer[index].append(QString::fromLatin1(QByteArray::fromBase64(
                        event.value(QStringLiteral("audio")).toString().toLatin1())));
                }
            });
        });

        SettingsStore settings;
        settings.raw().clear();
        settings.edit([&](AppSettings &draft) {
            draft.refinement.enabled = false;
            draft.speech.services.order = {QStringLiteral("codex")};
            draft.accounts.codexSpeechAuthMode = CodexSpeechAuthMode::Cliproxy;
            draft.accounts.cliproxyOauthDirConfigured = credentials.path();
            draft.speech.codexFinalRetranscribe = retranscribe;
            return true;
        });
        FakeAudioInput audio;
        FakeMediaController media;
        FakeDelivery delivery;
        ProviderRegistry registry;
        CodexSpeechTranscriber *transcriber = nullptr;
        registry.registerSpeechProvider({QStringLiteral("codex"), QStringLiteral("ChatGPT Codex")},
                                        [&transcriber](QObject *parent) {
                                            transcriber = new CodexSpeechTranscriber(parent);
                                            return transcriber;
                                        });
        DictationSession session(&settings, &audio, &media, &delivery, &registry);
        QSignalSpy errors(&session, &DictationSession::popupErrorRequested);
        QSignalSpy previews(&session, &DictationSession::previewChanged);

        session.startListening();
        QTRY_COMPARE_WITH_TIMEOUT(session.state(), DictationState::Listening, 1000);
        QVERIFY(transcriber);
        QSignalSpy failures(transcriber, &SpeechTranscriber::failed);

        // More rollovers than the error budget allows reconnects.
        constexpr int rollovers = 3;
        for (int round = 0; round <= rollovers; ++round) {
            QTRY_COMPARE_WITH_TIMEOUT(peers.size(), round + 1, 1000);
            // Audio captured while the new stream is still starting is held
            // for it, not dropped.
            audio.pushAudio(QStringLiteral("handover %1").arg(round).toLatin1());
            peers[round]->sendTextMessage(QStringLiteral(
                R"({"type":"session.started","sequence_no":1,"session":{"session_id":"s","status":"active","config":{}}})"));
            audio.pushAudio(QStringLiteral("speech %1").arg(round).toLatin1());
            QTRY_COMPARE_WITH_TIMEOUT(audioByPeer[round],
                                      QStringList({QStringLiteral("handover %1").arg(round),
                                                   QStringLiteral("speech %1").arg(round)}),
                                      1000);
            peers[round]->sendTextMessage(QStringLiteral(
                R"({"type":"transcript.final","sequence_no":2,"utterance_id":"u1","text":"part %1"})").arg(round));
            if (round == rollovers) {
                break;
            }
            // The current utterance never finalised: the rollover keeps it.
            peers[round]->sendTextMessage(QStringLiteral(
                R"({"type":"transcript.segment","sequence_no":3,"utterance_id":"u2","text":"tail %1"})").arg(round));
            QTRY_VERIFY_WITH_TIMEOUT(previews.last().first().toString().endsWith(
                                         QStringLiteral("tail %1").arg(round)), 1000);
            peers[round]->sendTextMessage(QStringLiteral(
                R"({"type":"session.updated","sequence_no":4,"session":{"session_id":"s","status":"closed","config":{}}})"));
        }
        QTRY_VERIFY_WITH_TIMEOUT(previews.last().first().toString().endsWith(QStringLiteral("part 3")), 1000);
        QCOMPARE(session.state(), DictationState::Listening);
        QVERIFY(audio.isActive());
        // The accuracy pass belongs to the end of dictation, not to a rollover.
        QVERIFY(!appRequestArrived(http));

        session.stopListening();
        peers.last()->sendTextMessage(QStringLiteral(
            R"({"type":"session.updated","sequence_no":5,"session":{"session_id":"s","status":"closed","config":{}}})"));
        if (retranscribe) {
            QTRY_VERIFY_WITH_TIMEOUT(http.hasPendingConnections(), 2000);
            std::unique_ptr<QTcpSocket> request(http.nextPendingConnection());
            QVERIFY(readHttpRequest(request.get(), 2000).startsWith("POST /transcribe"));
            const QByteArray body = QByteArrayLiteral(R"({"text":"batch 3"})");
            request->write("HTTP/1.1 200 OK\r\nContent-Type: application/json\r\nContent-Length: "
                           + QByteArray::number(body.size()) + "\r\n\r\n" + body);
            request->flush();
        }

        QTRY_COMPARE_WITH_TIMEOUT(delivery.calls, 1, 2000);
        QCOMPARE(delivery.lastText,
                 QStringLiteral("part 0 tail 0 part 1 tail 1 part 2 tail 2 ")
                     + (retranscribe ? QStringLiteral("batch 3") : QStringLiteral("part 3")));
        QCOMPARE(failures.count(), 0);
        QCOMPARE(errors.count(), 0);
        QVERIFY2(!session.lastMessage().contains(QStringLiteral("may be missing")),
                 qPrintable(session.lastMessage()));
        qDeleteAll(peers);
    }

    void speechTranscribersLoadCliproxyAccounts()
    {
        QTemporaryDir dir;
        const QDateTime valid = QDateTime::currentDateTimeUtc().addSecs(3600);
        QVERIFY(writeCliProxyAccount(dir.path(), QStringLiteral("codex-a@example.com.json"),
                                     QStringLiteral("codex"), QStringLiteral("codex-token"), valid));
        QVERIFY(writeCliProxyAccount(dir.path(), QStringLiteral("claude-a@example.com.json"),
                                     QStringLiteral("claude"), QStringLiteral("claude-token"), valid));

        const SpeechSettings speech;
        AccountSettings accounts;
        accounts.anthropicAuthMode = AnthropicAuthMode::Cliproxy;
        accounts.openAiAuthMode = OpenAiAuthMode::Env;
        accounts.codexSpeechAuthMode = CodexSpeechAuthMode::Cliproxy;
        accounts.cliproxyOauthDir = dir.path();

        CodexSpeechTranscriber codex;
        QVERIFY(!codex.prepare(speech, accounts));
        QVERIFY(!codex.requiresRefresh(speech, accounts));

        ClaudeSpeechTranscriber claude;
        QVERIFY(!claude.prepare(speech, accounts));
        QVERIFY(!claude.requiresRefresh(speech, accounts));

        accounts.cliproxyOauthDir = QStringLiteral("/nonexistent/oauth");
        const std::optional<ProviderFailure> missing = codex.prepare(speech, accounts);
        QVERIFY(missing);
        QVERIFY(missing->message.contains(QStringLiteral("No CLI Proxy API codex accounts")));
    }

    void finalRetranscribeReplacesTranscriptFromBatchEndpoint()
    {
        QWebSocketServer server(QStringLiteral("speecher-test"), QWebSocketServer::NonSecureMode);
        server.setSupportedSubprotocols({QStringLiteral("chatgpt-dictation")});
        QVERIFY(server.listen(QHostAddress::LocalHost));
        QTcpServer http;
        QVERIFY(http.listen(QHostAddress::LocalHost));
        qputenv("SPEECHER_CODEX_DICTATION_URL",
                QStringLiteral("ws://127.0.0.1:%1/dictation/stream")
                    .arg(server.serverPort()).toUtf8());
        qputenv("SPEECHER_CODEX_TRANSCRIBE_URL",
                QStringLiteral("http://127.0.0.1:%1/transcribe")
                    .arg(http.serverPort()).toUtf8());
        const auto unsetEnv = qScopeGuard([] {
            qunsetenv("SPEECHER_CODEX_DICTATION_URL");
            qunsetenv("SPEECHER_CODEX_TRANSCRIBE_URL");
        });

        QWebSocket *peer = nullptr;
        QStringList messages;
        connect(&server, &QWebSocketServer::newConnection, this, [&] {
            peer = server.nextPendingConnection();
            connect(peer, &QWebSocket::textMessageReceived, this,
                    [&messages](const QString &message) { messages.append(message); });
        });

        CodexSpeechTranscriber transcriber;
        QSignalSpy finals(&transcriber, &SpeechTranscriber::finalTranscript);
        QSignalSpy attemptText(&transcriber, &SpeechTranscriber::attemptTranscript);
        QSignalSpy completed(&transcriber, &SpeechTranscriber::attemptCompleted);
        SpeechSettings settings;
        settings.codexFinalRetranscribe = true;
        transcriber.startAttempt(9, settings, {});

        QTRY_VERIFY_WITH_TIMEOUT(peer, 1000);
        peer->sendTextMessage(QStringLiteral(
            R"({"type":"session.started","sequence_no":1,"session":{"session_id":"s1","status":"active","config":{}}})"));

        const QByteArray pcm = QByteArray::fromHex("0102ff007fff8000");
        transcriber.sendAudio(9, pcm);
        QTRY_COMPARE_WITH_TIMEOUT(messages.size(), 2, 1000); // session.start + audio.append
        transcriber.finishInput(9);
        peer->sendTextMessage(QStringLiteral(
            R"({"type":"transcript.final","sequence_no":2,"utterance_id":"u1","revision":1,"text":"streamed text"})"));
        peer->sendTextMessage(QStringLiteral(
            R"({"type":"session.updated","sequence_no":3,"session":{"session_id":"s1","status":"closed","config":{}}})"));
        QTRY_COMPARE_WITH_TIMEOUT(finals.count(), 1, 1000);

        QTRY_VERIFY_WITH_TIMEOUT(http.hasPendingConnections(), 2000);
        std::unique_ptr<QTcpSocket> request(http.nextPendingConnection());
        const QByteArray received = readHttpRequest(request.get(), 2000);
        QVERIFY(received.startsWith("POST /transcribe"));
        // Qt 6.7+ QHttpHeaders lowercases outgoing header names; older Qt
        // sends them as written.
        QVERIFY(received.toLower().contains("authorization: bearer"));
        QVERIFY(received.contains("filename=\"dictation.wav\""));
        QVERIFY(received.contains("RIFF"));
        QVERIFY(received.contains(pcm));
        const QByteArray body = QByteArrayLiteral(R"({"text":" batch text "})");
        request->write("HTTP/1.1 200 OK\r\nContent-Type: application/json\r\nContent-Length: "
                       + QByteArray::number(body.size()) + "\r\n\r\n" + body);
        request->flush();

        QTRY_COMPARE_WITH_TIMEOUT(attemptText.count(), 1, 2000);
        QCOMPARE(attemptText.first().at(1).toString(), QStringLiteral("batch text"));
        QCOMPARE(completed.count(), 1);
        peer->deleteLater();
    }

    void finalRetranscribeIgnoresTruncatedBatchTranscript()
    {
        QWebSocketServer server(QStringLiteral("speecher-test"), QWebSocketServer::NonSecureMode);
        server.setSupportedSubprotocols({QStringLiteral("chatgpt-dictation")});
        QVERIFY(server.listen(QHostAddress::LocalHost));
        QTcpServer http;
        QVERIFY(http.listen(QHostAddress::LocalHost));
        qputenv("SPEECHER_CODEX_DICTATION_URL",
                QStringLiteral("ws://127.0.0.1:%1/dictation/stream")
                    .arg(server.serverPort()).toUtf8());
        qputenv("SPEECHER_CODEX_TRANSCRIBE_URL",
                QStringLiteral("http://127.0.0.1:%1/transcribe")
                    .arg(http.serverPort()).toUtf8());
        const auto unsetEnv = qScopeGuard([] {
            qunsetenv("SPEECHER_CODEX_DICTATION_URL");
            qunsetenv("SPEECHER_CODEX_TRANSCRIBE_URL");
        });

        CodexSpeechTranscriber transcriber;
        QSignalSpy attemptText(&transcriber, &SpeechTranscriber::attemptTranscript);
        QSignalSpy completed(&transcriber, &SpeechTranscriber::attemptCompleted);
        SpeechSettings settings;
        settings.codexFinalRetranscribe = true;
        transcriber.startAttempt(9, settings, {});

        QTRY_VERIFY_WITH_TIMEOUT(server.hasPendingConnections(), 1000);
        std::unique_ptr<QWebSocket> peer(server.nextPendingConnection());
        peer->sendTextMessage(QStringLiteral(
            R"({"type":"session.started","sequence_no":1,"session":{"session_id":"s1","status":"active","config":{}}})"));
        transcriber.sendAudio(9, QByteArray::fromHex("0102ff00"));
        transcriber.finishInput(9);
        const QString longFinal(200, QLatin1Char('x'));
        peer->sendTextMessage(QStringLiteral(
            R"({"type":"transcript.final","sequence_no":2,"utterance_id":"u1","revision":1,"text":"%1"})")
                .arg(longFinal));
        peer->sendTextMessage(QStringLiteral(
            R"({"type":"session.updated","sequence_no":3,"session":{"session_id":"s1","status":"closed","config":{}}})"));

        QTRY_VERIFY_WITH_TIMEOUT(http.hasPendingConnections(), 2000);
        std::unique_ptr<QTcpSocket> request(http.nextPendingConnection());
        readHttpRequest(request.get(), 2000);
        const QByteArray body = QByteArrayLiteral(R"({"text":"only the start"})");
        request->write("HTTP/1.1 200 OK\r\nContent-Type: application/json\r\nContent-Length: "
                       + QByteArray::number(body.size()) + "\r\n\r\n" + body);
        request->flush();

        QTRY_COMPARE_WITH_TIMEOUT(completed.count(), 1, 2000);
        QCOMPARE(attemptText.count(), 0);
        peer->deleteLater();
    }

    void cancelDuringFinalRetranscribeEmitsNothing()
    {
        QWebSocketServer server(QStringLiteral("speecher-test"), QWebSocketServer::NonSecureMode);
        server.setSupportedSubprotocols({QStringLiteral("chatgpt-dictation")});
        QVERIFY(server.listen(QHostAddress::LocalHost));
        QTcpServer http;
        QVERIFY(http.listen(QHostAddress::LocalHost));
        qputenv("SPEECHER_CODEX_DICTATION_URL",
                QStringLiteral("ws://127.0.0.1:%1/dictation/stream")
                    .arg(server.serverPort()).toUtf8());
        qputenv("SPEECHER_CODEX_TRANSCRIBE_URL",
                QStringLiteral("http://127.0.0.1:%1/transcribe")
                    .arg(http.serverPort()).toUtf8());
        const auto unsetEnv = qScopeGuard([] {
            qunsetenv("SPEECHER_CODEX_DICTATION_URL");
            qunsetenv("SPEECHER_CODEX_TRANSCRIBE_URL");
        });

        CodexSpeechTranscriber transcriber;
        QSignalSpy attemptText(&transcriber, &SpeechTranscriber::attemptTranscript);
        QSignalSpy completed(&transcriber, &SpeechTranscriber::attemptCompleted);
        SpeechSettings settings;
        settings.codexFinalRetranscribe = true;
        transcriber.startAttempt(9, settings, {});

        QTRY_VERIFY_WITH_TIMEOUT(server.hasPendingConnections(), 1000);
        std::unique_ptr<QWebSocket> peer(server.nextPendingConnection());
        peer->sendTextMessage(QStringLiteral(
            R"({"type":"session.started","sequence_no":1,"session":{"session_id":"s1","status":"active","config":{}}})"));
        transcriber.sendAudio(9, QByteArray::fromHex("0102ff00"));
        transcriber.finishInput(9);
        peer->sendTextMessage(QStringLiteral(
            R"({"type":"session.updated","sequence_no":2,"session":{"session_id":"s1","status":"closed","config":{}}})"));

        QTRY_VERIFY_WITH_TIMEOUT(http.hasPendingConnections(), 2000);
        std::unique_ptr<QTcpSocket> request(http.nextPendingConnection());
        transcriber.cancelAttempt(9);
        const QByteArray body = QByteArrayLiteral(R"({"text":"too late"})");
        request->write("HTTP/1.1 200 OK\r\nContent-Type: application/json\r\nContent-Length: "
                       + QByteArray::number(body.size()) + "\r\n\r\n" + body);
        request->flush();

        QTest::qWait(200);
        QCOMPARE(attemptText.count(), 0);
        QCOMPARE(completed.count(), 0);
        peer->deleteLater();
    }

    // Past 80 s the batch endpoint would cut the tail, so the streamed
    // transcript stays.
    void codexHearsLongAudioInUtterancesAndKeepsTheirOrder_data()
    {
        QTest::addColumn<int>("seconds");
        QTest::newRow("86 s") << 86;
        QTest::newRow("187 s") << 187;
    }

    // The service reads one utterance at 2 to 5 times real time, and fails it
    // when it has not caught up 15 s after its flush: a file sent at 8 times
    // real time as one utterance lost everything past about 80 s. This server
    // fails an utterance over 60 s the same way, reads utterances side by
    // side and so gives out their finals last first, each final naming the
    // bytes it heard.
    void codexHearsLongAudioInUtterancesAndKeepsTheirOrder()
    {
        QFETCH(int, seconds);
        QWebSocketServer server(QStringLiteral("speecher-test"), QWebSocketServer::NonSecureMode);
        server.setSupportedSubprotocols({QStringLiteral("chatgpt-dictation")});
        QVERIFY(server.listen(QHostAddress::LocalHost));
        qputenv("SPEECHER_CODEX_DICTATION_URL",
                QStringLiteral("ws://127.0.0.1:%1/dictation/stream").arg(server.serverPort()).toUtf8());
        const auto unsetEnv = qScopeGuard([] { qunsetenv("SPEECHER_CODEX_DICTATION_URL"); });

        std::unique_ptr<QWebSocket> peer;
        qsizetype heard = 0;
        std::optional<qsizetype> utteranceStart;
        QStringList finals;
        const auto send = [&](const QJsonObject &event) {
            peer->sendTextMessage(QString::fromUtf8(QJsonDocument(event).toJson(QJsonDocument::Compact)));
        };
        connect(&server, &QWebSocketServer::newConnection, this, [&] {
            peer.reset(server.nextPendingConnection());
            connect(peer.get(), &QWebSocket::textMessageReceived, this, [&](const QString &message) {
                const QJsonObject event = QJsonDocument::fromJson(message.toUtf8()).object();
                const QString type = event.value(QStringLiteral("type")).toString();
                const QString id = QStringLiteral("utt_%1").arg(finals.size());
                if (type == QStringLiteral("session.start")) {
                    send({{QStringLiteral("type"), QStringLiteral("session.started")}});
                } else if (type == QStringLiteral("audio.append")) {
                    if (!utteranceStart) {
                        utteranceStart = heard;
                        send({{QStringLiteral("type"), QStringLiteral("speech.started")},
                              {QStringLiteral("utterance_id"), id}});
                    }
                    heard += QByteArray::fromBase64(event.value(QStringLiteral("audio")).toString().toLatin1()).size();
                } else if (type == QStringLiteral("audio.flush") && utteranceStart) {
                    const qsizetype start = *std::exchange(utteranceStart, std::nullopt);
                    if (heard - start > 60 * kSpeechBytesPerSecond) {
                        send({{QStringLiteral("type"), QStringLiteral("transcript.failed")},
                              {QStringLiteral("utterance_id"), id},
                              {QStringLiteral("error"),
                               QJsonObject{{QStringLiteral("code"), QStringLiteral("BidiFlushTimeoutError")},
                                           {QStringLiteral("retryable"), true}}}});
                        return;
                    }
                    finals << QStringLiteral("%1-%2").arg(start).arg(heard);
                } else if (type == QStringLiteral("session.close")) {
                    for (qsizetype i = finals.size() - 1; i >= 0; --i) {
                        const QString utterance = QStringLiteral("utt_%1").arg(i);
                        send({{QStringLiteral("type"), QStringLiteral("transcript.segment")},
                              {QStringLiteral("utterance_id"), utterance},
                              {QStringLiteral("text"), QStringLiteral("heard so far")}});
                        send({{QStringLiteral("type"), QStringLiteral("transcript.final")},
                              {QStringLiteral("utterance_id"), utterance},
                              {QStringLiteral("text"), finals.at(i)}});
                    }
                    send({{QStringLiteral("type"), QStringLiteral("session.updated")},
                          {QStringLiteral("session"), QJsonObject{{QStringLiteral("status"), QStringLiteral("closed")}}}});
                }
            });
        });

        CodexSpeechTranscriber transcriber;
        QSignalSpy connected(&transcriber, &SpeechTranscriber::attemptConnected);
        QSignalSpy partials(&transcriber, &SpeechTranscriber::partialTranscript);
        QSignalSpy streamed(&transcriber, &SpeechTranscriber::finalTranscript);
        QSignalSpy completed(&transcriber, &SpeechTranscriber::attemptCompleted);
        QSignalSpy failed(&transcriber, &SpeechTranscriber::failed);
        transcriber.startAttempt(1, SpeechSettings{}, {});
        QTRY_COMPARE_WITH_TIMEOUT(connected.count(), 1, 2000);

        // Speech in sentences of 4.6 s, each followed by 400 ms of silence.
        constexpr qsizetype sentenceBytes = 5 * kSpeechBytesPerSecond;
        constexpr qsizetype voicedBytes = sentenceBytes - 4 * kSpeechChunkBytes;
        QByteArray audio(qsizetype(seconds) * kSpeechBytesPerSecond, '\0');
        auto *samples = reinterpret_cast<qint16 *>(audio.data());
        for (qsizetype i = 0; i < audio.size() / 2; ++i) {
            if (2 * i % sentenceBytes < voicedBytes) {
                samples[i] = qint16(8000 * std::sin(i * 0.17));
            }
        }
        for (qsizetype at = 0; at < audio.size(); at += kSpeechChunkBytes) {
            transcriber.sendAudio(1, audio.mid(at, kSpeechChunkBytes));
        }
        transcriber.finishInput(1);
        QTRY_COMPARE_WITH_TIMEOUT(completed.count(), 1, 10000);
        QCOMPARE(failed.count(), 0);

        // Each utterance takes up where the one before ended, in order, and
        // all but the last end in a silence 20 to 40 s on.
        QCOMPARE(partials.count(), 1);
        qsizetype end = 0;
        for (qsizetype i = 0; i < streamed.count(); ++i) {
            const QStringList range = streamed.at(i).at(1).toString().split(QLatin1Char('-'));
            QCOMPARE(range.value(0).toLongLong(), end);
            const qsizetype start = std::exchange(end, range.value(1).toLongLong());
            QVERIFY(end - start <= AudioPieces::kLongestPieceBytes);
            if (end < audio.size()) {
                QVERIFY(end - start >= AudioPieces::kShortestPieceBytes);
                QVERIFY2(end % sentenceBytes > voicedBytes || end % sentenceBytes == 0,
                         qPrintable(QStringLiteral("cut at %1 s").arg(end / double(kSpeechBytesPerSecond))));
            }
        }
        QCOMPARE(end, audio.size());
        QVERIFY(streamed.count() >= seconds / 40);
    }

    void aRecordingTooLongToRetranscribeKeepsTheStreamedTranscript()
    {
        QWebSocketServer server(QStringLiteral("speecher-test"), QWebSocketServer::NonSecureMode);
        server.setSupportedSubprotocols({QStringLiteral("chatgpt-dictation")});
        QVERIFY(server.listen(QHostAddress::LocalHost));
        QTcpServer http;
        QVERIFY(http.listen(QHostAddress::LocalHost));
        qputenv("SPEECHER_CODEX_DICTATION_URL",
                QStringLiteral("ws://127.0.0.1:%1/dictation/stream").arg(server.serverPort()).toUtf8());
        qputenv("SPEECHER_CODEX_TRANSCRIBE_URL",
                QStringLiteral("http://127.0.0.1:%1/transcribe").arg(http.serverPort()).toUtf8());
        const auto unsetEnv = qScopeGuard([] {
            qunsetenv("SPEECHER_CODEX_DICTATION_URL");
            qunsetenv("SPEECHER_CODEX_TRANSCRIBE_URL");
        });

        CodexSpeechTranscriber transcriber;
        QSignalSpy attemptText(&transcriber, &SpeechTranscriber::attemptTranscript);
        QSignalSpy completed(&transcriber, &SpeechTranscriber::attemptCompleted);
        SpeechSettings settings;
        settings.codexFinalRetranscribe = true;
        transcriber.startAttempt(9, settings, {});

        QTRY_VERIFY_WITH_TIMEOUT(server.hasPendingConnections(), 1000);
        std::unique_ptr<QWebSocket> peer(server.nextPendingConnection());
        peer->sendTextMessage(QStringLiteral(
            R"({"type":"session.started","sequence_no":1,"session":{"session_id":"s1","status":"active","config":{}}})"));
        const QByteArray tenSeconds(10 * 16000 * 2, '\0');
        for (int i = 0; i < 9; ++i) {
            transcriber.sendAudio(9, tenSeconds);
        }
        transcriber.finishInput(9);
        peer->sendTextMessage(QStringLiteral(
            R"({"type":"session.updated","sequence_no":2,"session":{"session_id":"s1","status":"closed","config":{}}})"));

        // The batch server never answers: an accuracy pass would hold the
        // completion for its 15 s deadline.
        QTRY_COMPARE_WITH_TIMEOUT(completed.count(), 1, 2000);
        QCOMPARE(attemptText.count(), 0);
    }

    void finalRetranscribeFailureKeepsStreamedTranscript()
    {
        QWebSocketServer server(QStringLiteral("speecher-test"), QWebSocketServer::NonSecureMode);
        server.setSupportedSubprotocols({QStringLiteral("chatgpt-dictation")});
        QVERIFY(server.listen(QHostAddress::LocalHost));
        qputenv("SPEECHER_CODEX_DICTATION_URL",
                QStringLiteral("ws://127.0.0.1:%1/dictation/stream")
                    .arg(server.serverPort()).toUtf8());
        // Port 1, where nothing listens: the accuracy pass must fail without
        // failing dictation. A port let go could be taken by a server in
        // another test process, which would then get this request.
        qputenv("SPEECHER_CODEX_TRANSCRIBE_URL", QByteArray("http://127.0.0.1:1/transcribe"));
        const auto unsetEnv = qScopeGuard([] {
            qunsetenv("SPEECHER_CODEX_DICTATION_URL");
            qunsetenv("SPEECHER_CODEX_TRANSCRIBE_URL");
        });

        CodexSpeechTranscriber transcriber;
        QSignalSpy attemptText(&transcriber, &SpeechTranscriber::attemptTranscript);
        QSignalSpy completed(&transcriber, &SpeechTranscriber::attemptCompleted);
        QSignalSpy failed(&transcriber, &SpeechTranscriber::failed);
        SpeechSettings settings;
        settings.codexFinalRetranscribe = true;
        transcriber.startAttempt(9, settings, {});

        QTRY_VERIFY_WITH_TIMEOUT(server.hasPendingConnections(), 1000);
        std::unique_ptr<QWebSocket> peer(server.nextPendingConnection());
        peer->sendTextMessage(QStringLiteral(
            R"({"type":"session.started","sequence_no":1,"session":{"session_id":"s1","status":"active","config":{}}})"));
        transcriber.sendAudio(9, QByteArray::fromHex("0102ff00"));
        transcriber.finishInput(9);
        peer->sendTextMessage(QStringLiteral(
            R"({"type":"session.updated","sequence_no":2,"session":{"session_id":"s1","status":"closed","config":{}}})"));

        // Windows retries a refused loopback connect for several seconds
        // before QNetworkReply reports the failure.
        QTRY_COMPARE_WITH_TIMEOUT(completed.count(), 1, 10000);
        QCOMPARE(attemptText.count(), 0);
        QCOMPARE(failed.count(), 0);
    }

    void liveCodexDictationProvider()
    {
        const QString pcmPath = qEnvironmentVariable("SPEECHER_TEST_LIVE_CODEX_PCM");
        if (pcmPath.isEmpty()) {
            QSKIP("Live Codex dictation check is opt-in");
        }

        QFile pcmFile(pcmPath);
        QVERIFY2(pcmFile.open(QIODevice::ReadOnly), "Could not read live Codex PCM input");
        const QByteArray pcm = pcmFile.readAll();
        QVERIFY2(pcm.size() >= 3200 && pcm.size() % 2 == 0,
                 "Live Codex PCM must be mono 16 kHz signed 16-bit raw audio");

        CodexSpeechTranscriber transcriber;
        const AppSettings saved = SettingsStore().snapshot();
        SpeechSettings settings = saved.speech;
        const std::optional<ProviderFailure> prepared = transcriber.prepare(settings, saved.accounts);
        QVERIFY2(!prepared, qPrintable(prepared ? prepared->message : QString()));

        QSignalSpy partial(&transcriber, &SpeechTranscriber::partialTranscript);
        QSignalSpy final(&transcriber, &SpeechTranscriber::finalTranscript);
        QSignalSpy attemptText(&transcriber, &SpeechTranscriber::attemptTranscript);
        QSignalSpy completed(&transcriber, &SpeechTranscriber::attemptCompleted);
        QSignalSpy failed(&transcriber, &SpeechTranscriber::failed);
        transcriber.startAttempt(7, settings, {});

        QTimer sender;
        sender.setInterval(100);
        qsizetype offset = 0;
        connect(&sender, &QTimer::timeout, &transcriber,
                [&transcriber, &sender, &pcm, &offset] {
                    constexpr qsizetype bytesPerTick = 3200;
                    const QByteArray chunk = pcm.mid(offset, bytesPerTick);
                    offset += chunk.size();
                    if (!chunk.isEmpty()) {
                        transcriber.sendAudio(7, chunk);
                    }
                    if (offset >= pcm.size()) {
                        sender.stop();
                        transcriber.finishInput(7);
                    }
                });
        sender.start();

        const int audioDurationMs = qRound(pcm.size() * 1000.0 / 32000.0);
        QTRY_VERIFY_WITH_TIMEOUT(!completed.isEmpty() || !failed.isEmpty(),
                                 audioDurationMs + 15000);
        const QString failure = failed.isEmpty()
            ? QString()
            : failed.first().first().value<SpeechFailure>().message;
        QVERIFY2(failed.isEmpty(), qPrintable(failure));
        QCOMPARE(completed.count(), 1);
        QVERIFY(!final.isEmpty());
        QVERIFY(!final.last().at(1).toString().trimmed().isEmpty());
        QVERIFY2(partial.count() > 0,
                 "No live partial transcripts arrived while streaming (preview broken)");
        if (settings.codexFinalRetranscribe) {
            QVERIFY2(attemptText.count() == 1,
                     "The accuracy pass did not deliver a whole-attempt transcript");
            const QString batch = attemptText.first().at(1).toString();
            qInfo("live streamed final: %s", qPrintable(final.last().at(1).toString()));
            qInfo("live accuracy pass: %s", qPrintable(batch));
            QVERIFY(!batch.trimmed().isEmpty());
        }
    }
#endif
};

int runCodexDictationTests(int argc, char **argv)
{
    CodexDictationTests tests;
    return runTestSuite(&tests, argc, argv);
}

#include "test_codex_dictation.moc"
