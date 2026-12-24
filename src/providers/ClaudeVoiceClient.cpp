#include "providers/ClaudeVoiceClient.h"

#include "providers/ClaudeCredentials.h"
#include "providers/SpeechAudio.h"

#include <QJsonDocument>
#include <QJsonObject>
#include <QDebug>
#include <QNetworkRequest>

#include <algorithm>
#include <utility>

namespace speecher {

#ifdef SPEECHER_WITH_QT_WEBSOCKETS
namespace {

constexpr qsizetype kMaximumPendingAudioBytes = 4 * 1024 * 1024;

} // namespace
#endif

ClaudeVoiceClient::ClaudeVoiceClient(QObject *parent, int connectionTimeoutMs)
    : QObject(parent)
    , m_debugSchema(qEnvironmentVariable("SPEECHER_DEBUG_CLAUDE_SCHEMA") == QStringLiteral("1"))
    , m_connectionTimeoutMs(connectionTimeoutMs)
{
#ifdef SPEECHER_WITH_QT_WEBSOCKETS
    m_connectionTimer.setSingleShot(true);
    connect(&m_connectionTimer, &QTimer::timeout, this, [this] {
        if (awaitingConnection(m_state)) {
            fail(QStringLiteral("Claude voice stream timed out while connecting"),
                 true,
                 SpeechPhase::Connect,
                 ProviderFailureKind::Timeout);
            m_socket.abort();
        }
    });
    m_stopTimer.setSingleShot(true);
    m_stopTimer.setInterval(5000);
    connect(&m_stopTimer, &QTimer::timeout, this, [this] {
        if (m_state == State::StopPending) {
            fail(QStringLiteral("Claude voice stream did not become ready for finalization"),
                 true,
                 SpeechPhase::Connect,
                 ProviderFailureKind::Timeout);
        } else if (m_state == State::Finalizing) {
            fail(QStringLiteral("Claude voice stream timed out while waiting for the final transcript"),
                 true,
                 SpeechPhase::Finalize,
                 ProviderFailureKind::Timeout);
        } else {
            return;
        }
        m_socket.abort();
    });
    // Claude Code's own no-data timeout (docs/research/0002).
    m_quietTimer.setSingleShot(true);
    m_quietTimer.setInterval(1500);
    connect(&m_quietTimer, &QTimer::timeout, this, &ClaudeVoiceClient::complete);
    m_keepAliveTimer.setInterval(8000);
    connect(&m_keepAliveTimer, &QTimer::timeout, this, [this] {
        if (m_socket.state() == QAbstractSocket::ConnectedState) {
            qInfo() << "claude keepalive sent";
            m_socket.sendTextMessage(QStringLiteral("{\"type\":\"KeepAlive\"}"));
        }
    });
    connect(&m_socket, &QWebSocket::connected, this, [this] {
        if (!awaitingConnection(m_state)) return;
        m_connectionTimer.stop();
        const bool stopPending = m_state == State::StopPending;
        m_state = State::Streaming;
        qInfo() << "claude websocket connected";
        qInfo() << "claude initial keepalive sent";
        m_socket.sendTextMessage(QStringLiteral("{\"type\":\"KeepAlive\"}"));
        m_keepAliveTimer.start();
        flushPendingAudio();
        if (stopPending) {
            requestFinalization();
        }
        emit connected();
    });
    connect(&m_socket, &QWebSocket::disconnected, this, [this] {
        m_connectionTimer.stop();
        m_stopTimer.stop();
        m_keepAliveTimer.stop();
        clearPendingAudio();
        qInfo() << "claude websocket disconnected closeCode=" << m_socket.closeCode();
        if (m_quietTimer.isActive()) {
            complete();
        } else if (m_state == State::Streaming) {
            m_state = State::Ended;
            emit completed();
        } else if (m_state != State::Ended) {
            const SpeechPhase phase = m_state == State::StopPending ? SpeechPhase::Finalize : socketPhase(m_state);
            fail(phase == SpeechPhase::Finalize
                     ? QStringLiteral("Claude voice stream closed before final transcript completion")
                     : QStringLiteral("Claude voice stream disconnected unexpectedly"),
                 true,
                 phase,
                 ProviderFailureKind::Network);
        }
        emit closed();
    });
    connect(&m_socket, &QWebSocket::textMessageReceived, this, &ClaudeVoiceClient::handleTextMessage);
    connect(&m_socket, &QWebSocket::binaryMessageReceived, this, [this](const QByteArray &message) {
        if (m_debugSchema) {
            emit debugSchema(QStringLiteral("binary:%1").arg(message.size()));
        }
        qInfo() << "claude websocket binary message bytes=" << message.size();
    });
    connect(&m_socket, &QWebSocket::errorOccurred, this, [this](QAbstractSocket::SocketError error) {
        const QString detail = m_socket.errorString();
        qWarning().noquote() << "claude websocket error=" + detail;
        if (const auto failure = speechSocketFailure(m_state, error, detail)) {
            fail(QStringLiteral("Claude voice API changed or connection failed: %1").arg(detail),
                 failure->phase != SpeechPhase::Authentication, failure->phase, failure->kind);
        }
    });
#endif
}

void ClaudeVoiceClient::start([[maybe_unused]] const QUrl &url,
                              [[maybe_unused]] const QString &accessToken,
                              [[maybe_unused]] const QStringList &vocabulary,
                              [[maybe_unused]] const QString &spokenLanguage)
{
#ifdef SPEECHER_WITH_QT_WEBSOCKETS
    QUrl streamUrl(url);
    streamUrl.setQuery(claudeVoiceStreamQuery(spokenLanguage));

    m_lastInterim.clear();
    m_state = State::Connecting;
    m_heardBy = {};
    m_sentBytes = 0;
    m_quietTimer.stop();
    clearPendingAudio();
    m_stopTimer.stop();
    QNetworkRequest request(streamUrl);
    request.setRawHeader("Authorization", "Bearer " + accessToken.toUtf8());
    const QString claudeVersion = ClaudeCredentials::installedVersion();
    request.setRawHeader("User-Agent", claudeVersion.isEmpty()
                                           ? QByteArrayLiteral("Claude-Code")
                                           : QStringLiteral("Claude-Code/%1").arg(claudeVersion).toUtf8());
    request.setRawHeader("x-app", "cli");
    request.setRawHeader("anthropic-client-platform", "linux");
    const QByteArray keyterms = claudeVoiceKeytermsHeader(vocabulary);
    if (!keyterms.isEmpty()) {
        request.setRawHeader("x-config-keyterms", keyterms);
    }
    qInfo().noquote() << "claude websocket opening url=" + streamUrl.toString(QUrl::RemoveUserInfo)
                      << "vocabularyCount=" + QString::number(vocabulary.size());
    m_socket.open(request);
    m_connectionTimer.start(m_connectionTimeoutMs);
#else
    emit failed(QStringLiteral("Qt WebSockets support was not built; install Qt6 WebSockets development files and rebuild"),
                false,
                SpeechPhase::Protocol,
                ProviderFailureKind::Unavailable);
#endif
}

void ClaudeVoiceClient::sendAudio([[maybe_unused]] const QByteArray &pcm)
{
#ifdef SPEECHER_WITH_QT_WEBSOCKETS
    if (m_state == State::Streaming) {
        sendPcm(pcm);
    } else if (canQueueAudio(m_state)) {
        queueAudio(pcm);
    }
#endif
}

void ClaudeVoiceClient::stop()
{
#ifdef SPEECHER_WITH_QT_WEBSOCKETS
    if (m_state == State::Streaming) {
        requestFinalization();
    } else if (canQueueAudio(m_state)) {
        m_state = State::StopPending;
        m_stopTimer.start();
        if (m_socket.state() == QAbstractSocket::UnconnectedState) {
            fail(QStringLiteral("Claude voice stream closed before input could be finalized"),
                 true,
                 SpeechPhase::Connect,
                 ProviderFailureKind::Network);
        }
    }
    qInfo() << "claude close requested connected=" << (m_socket.state() == QAbstractSocket::ConnectedState);
#endif
}

void ClaudeVoiceClient::cancel()
{
#ifdef SPEECHER_WITH_QT_WEBSOCKETS
    m_state = State::Ended;
    clearPendingAudio();
    m_connectionTimer.stop();
    m_stopTimer.stop();
    m_quietTimer.stop();
    m_keepAliveTimer.stop();
    m_socket.abort();
#endif
}

void ClaudeVoiceClient::queueAudio([[maybe_unused]] const QByteArray &pcm)
{
#ifdef SPEECHER_WITH_QT_WEBSOCKETS
    if (pcm.isEmpty()) {
        return;
    }

    if (m_pendingAudioBytes + pcm.size() > kMaximumPendingAudioBytes) {
        fail(QStringLiteral("Claude voice audio buffer filled before the stream connected"),
             true,
             SpeechPhase::Connect,
             ProviderFailureKind::Network);
        m_socket.abort();
        return;
    }

    m_pendingAudio.append(pcm);
    m_pendingAudioBytes += pcm.size();
#endif
}

void ClaudeVoiceClient::flushPendingAudio()
{
#ifdef SPEECHER_WITH_QT_WEBSOCKETS
    if (m_pendingAudio.isEmpty()) {
        return;
    }

    qInfo() << "claude websocket flushing pending audio bytes=" << m_pendingAudioBytes
            << "chunks=" << m_pendingAudio.size();
    for (const QByteArray &pcm : std::as_const(m_pendingAudio)) {
        sendPcm(pcm);
    }
    clearPendingAudio();
#endif
}

void ClaudeVoiceClient::clearPendingAudio()
{
    m_pendingAudio.clear();
    m_pendingAudioBytes = 0;
}

void ClaudeVoiceClient::sendPcm([[maybe_unused]] const QByteArray &pcm)
{
#ifdef SPEECHER_WITH_QT_WEBSOCKETS
    m_socket.sendBinaryMessage(pcm);
    // Taken to hear at least twice as fast as speech; nobody has measured it.
    m_sentBytes += pcm.size();
    m_heardBy.setRemainingTime(std::max<qint64>(m_heardBy.remainingTime(), 0) + speechMs(pcm.size()) / 2);
#endif
}

void ClaudeVoiceClient::requestFinalization()
{
#ifdef SPEECHER_WITH_QT_WEBSOCKETS
    if (m_state != State::Streaming) return;
    m_state = State::Finalizing;
    // The microphone's last chunk may come with the silence held back before it,
    // half a second at once, which is no reason to keep the person waiting.
    constexpr int mostBehindMs = 400;
    m_behindAtStop = m_heardBy.remainingTime() > mostBehindMs;
    qInfo() << "claude finalize requested";
    m_socket.sendTextMessage(QStringLiteral("{\"type\":\"CloseStream\"}"));
    m_stopTimer.start();
#endif
}

void ClaudeVoiceClient::fail(const QString &message, bool retryable, SpeechPhase phase,
                             ProviderFailureKind kind)
{
    if (m_state == State::Ended) {
        return;
    }
    m_state = State::Ended;
    m_connectionTimer.stop();
    m_stopTimer.stop();
    m_quietTimer.stop();
    m_keepAliveTimer.stop();
    clearPendingAudio();
    emit failed(message, retryable, phase, kind);
}

qsizetype ClaudeVoiceClient::answeredBytes() const
{
    constexpr int mostBehindMs = 100;
    return m_heardBy.remainingTime() > mostBehindMs ? 0 : m_sentBytes - speechBytes(kClaudeEndpointingMs);
}

void ClaudeVoiceClient::complete()
{
    m_quietTimer.stop();
    m_stopTimer.stop();
    m_state = State::Ended;
    emit completed();
#ifdef SPEECHER_WITH_QT_WEBSOCKETS
    m_socket.close();
#endif
}

void ClaudeVoiceClient::handleTextMessage([[maybe_unused]] const QString &message)
{
#ifdef SPEECHER_WITH_QT_WEBSOCKETS
    if (m_state == State::Ended) return;
    const QJsonObject object = QJsonDocument::fromJson(message.toUtf8()).object();
    if (m_debugSchema) {
        emit debugSchema(QStringLiteral("text type=%1 keys=%2")
                             .arg(object.value(QStringLiteral("type")).toString(),
                                  object.keys().join(',')));
    }
    qInfo().noquote() << "claude websocket text message type="
                      + object.value(QStringLiteral("type")).toString()
                      + " event=" + object.value(QStringLiteral("event")).toString()
                      + " keys=" + object.keys().join(',');
    const ClaudeVoiceEvent event = parseClaudeVoiceEvent(message);
    if (event.kind == ClaudeVoiceEventKind::Error) {
        qWarning().noquote() << "claude server error " + event.errorSummary;
        const bool authentication = isAuthenticationError(event.errorSummary);
        fail(QStringLiteral("Claude voice server error: %1").arg(event.errorSummary),
             !authentication,
             authentication ? SpeechPhase::Authentication : socketPhase(m_state),
             authentication ? ProviderFailureKind::Authentication : ProviderFailureKind::Server);
        return;
    }
    if (event.kind == ClaudeVoiceEventKind::Endpoint) {
        qInfo() << "claude transcript endpoint lastInterimLength=" << m_lastInterim.size();
        if (!event.data.simplified().isEmpty()) {
            m_lastInterim = event.data.simplified();
        }
        if (!m_lastInterim.isEmpty()) {
            emit finalTranscript(m_lastInterim);
            m_lastInterim.clear();
        }
        if (m_state == State::Finalizing) {
            if (!m_behindAtStop) {
                complete();
                return;
            }
            m_stopTimer.start();
            m_quietTimer.start();
        }
        return;
    }
    if (event.kind == ClaudeVoiceEventKind::TranscriptError) {
        qWarning().noquote() << "claude transcript error " + event.errorSummary;
        fail(event.errorSummary.isEmpty() ? QStringLiteral("Claude transcript error")
                                          : event.errorSummary,
             true,
             socketPhase(m_state),
             ProviderFailureKind::Server);
        return;
    }
    if (event.kind != ClaudeVoiceEventKind::Working) {
        return;
    }

    const QString text = event.data.simplified();
    if (text.isEmpty()) {
        qInfo() << "claude text message contained no transcript text";
        return;
    }
    qInfo() << "claude partial transcript length=" << text.size();
    if (m_state == State::Finalizing) {
        m_quietTimer.stop();
        m_stopTimer.start();
    }
    m_lastInterim = text;
    emit partialTranscript(text);
#endif
}

} // namespace speecher
