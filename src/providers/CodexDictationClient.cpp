#include "providers/CodexDictationClient.h"

#include "core/settings/SpokenLanguages.h"
#include "providers/ProviderFailureClassification.h"

#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkRequest>
#include <QTimer>

#include <algorithm>
#include <utility>

#ifdef SPEECHER_WITH_QT_WEBSOCKETS
#include <QWebSocketHandshakeOptions>
#endif

namespace speecher {

CodexDictationClient::CodexDictationClient(QObject *parent, [[maybe_unused]] int closeTimeoutMs,
                                           [[maybe_unused]] int keepAliveMs, int unansweredMs)
    : QObject(parent)
{
    m_unansweredTimer.setSingleShot(true);
    m_unansweredTimer.setInterval(unansweredMs);
    connect(&m_unansweredTimer, &QTimer::timeout, this, [this] {
        while (!m_heldFinals.contains(m_openUtterances.first())) {
            m_openUtterances.removeFirst();
        }
        releaseFinals(false);
    });
#ifdef SPEECHER_WITH_QT_WEBSOCKETS
    // Audio sent faster than real time (a file) is still being transcribed
    // when the client asks to close, and the text keeps coming for seconds.
    // The wait restarts with each piece of it, so only a silent service times
    // out.
    m_closeTimer.setSingleShot(true);
    m_closeTimer.setInterval(closeTimeoutMs);
    connect(&m_closeTimer, &QTimer::timeout, this, [this] {
        if (m_state == State::Finalizing) {
            fail(QStringLiteral("Codex dictation stream timed out while closing the session"),
                 true,
                 SpeechPhase::Finalize,
                 ProviderFailureKind::Timeout);
            m_socket.abort();
        }
    });
    m_connectionTimer.setSingleShot(true);
    m_connectionTimer.setInterval(10000);
    connect(&m_connectionTimer, &QTimer::timeout, this, [this] {
        if (awaitingConnection(m_state)) {
            fail(QStringLiteral("Codex dictation stream timed out before session.start completed"),
                 true,
                 SpeechPhase::Connect,
                 ProviderFailureKind::Timeout);
            m_socket.abort();
        }
    });
    m_keepAliveTimer.setSingleShot(true);
    m_keepAliveTimer.setInterval(keepAliveMs);
    connect(&m_keepAliveTimer, &QTimer::timeout, this, [this] {
        if (m_state == State::Streaming) {
            const int bytesPer100Ms = m_sampleRateHz / 10 * 2;
            sendAudioMessage(QByteArray(bytesPer100Ms, '\0'));
        }
    });
    connect(&m_socket, &QWebSocket::connected, this, &CodexDictationClient::sendSessionStart);
    connect(&m_socket, &QWebSocket::textMessageReceived,
            this, &CodexDictationClient::handleTextMessage);
    connect(&m_socket, &QWebSocket::disconnected, this, [this] {
        m_connectionTimer.stop();
        m_closeTimer.stop();
        m_keepAliveTimer.stop();
        if (m_state == State::Streaming) {
            m_state = State::Ended;
            releaseFinals(true);
            emit completed();
        } else if (m_state != State::Ended) {
            fail(m_state == State::Finalizing
                     ? QStringLiteral("Codex dictation stream closed before the session finished")
                     : QStringLiteral("Codex dictation stream closed before session.start completed"),
                 true,
                 socketPhase(m_state),
                 ProviderFailureKind::Network);
        }
        emit closed();
    });
    connect(&m_socket, &QWebSocket::errorOccurred, this, [this](QAbstractSocket::SocketError error) {
        const QString detail = m_socket.errorString();
        if (const auto failure = speechSocketFailure(m_state, error, detail)) {
            fail(QStringLiteral("Codex dictation connection failed: %1").arg(detail),
                 failure->phase != SpeechPhase::Authentication, failure->phase, failure->kind);
        }
    });
#endif
}

void CodexDictationClient::start([[maybe_unused]] const QUrl &url,
                                 [[maybe_unused]] const QString &accessToken,
                                 [[maybe_unused]] int sampleRateHz,
                                 [[maybe_unused]] const QString &spokenLanguage)
{
#ifdef SPEECHER_WITH_QT_WEBSOCKETS
    m_pendingAudio.clear();
    m_finalUtteranceIds.clear();
    m_openUtterances.clear();
    m_sentBytes = 0;
    m_flushedBytes = 0;
    m_flushedUtterances.clear();
    m_heldFinals.clear();
    m_unansweredTimer.stop();
    m_state = State::Connecting;
    m_closeTimer.stop();
    m_keepAliveTimer.stop();

    m_sampleRateHz = sampleRateHz;
    m_language = requestedSpokenLanguage(spokenLanguage);
    QWebSocketHandshakeOptions options;
    options.setSubprotocols({QStringLiteral("chatgpt-dictation"),
                             QStringLiteral("openai-bearer.%1").arg(accessToken)});
    QNetworkRequest request(url);
    request.setHeader(QNetworkRequest::UserAgentHeader,
                      QString::fromLatin1(codexBrowserUserAgent));
    m_socket.open(request, options);
    m_connectionTimer.start();
#else
    emit failed(QStringLiteral("Qt WebSockets support was not built; install Qt6 WebSockets development files and rebuild"),
                false,
                SpeechPhase::Protocol,
                ProviderFailureKind::Unavailable);
#endif
}

void CodexDictationClient::sendSessionStart()
{
#ifdef SPEECHER_WITH_QT_WEBSOCKETS
    if (!awaitingConnection(m_state)) return;
    const QJsonObject vad{
        {QStringLiteral("type"), QStringLiteral("server_vad")},
        {QStringLiteral("threshold"), 0.5},
        {QStringLiteral("prefix_padding_ms"), 300},
        {QStringLiteral("silence_duration_ms"), 500},
    };
    QJsonObject config{
        {QStringLiteral("input_audio_format"), QStringLiteral("pcm16")},
        {QStringLiteral("sample_rate_hz"), m_sampleRateHz},
        {QStringLiteral("num_channels"), 1},
        {QStringLiteral("max_buffer_size_bytes"), 4 * 1024 * 1024},
        {QStringLiteral("max_utterance_duration_ms"), 30000},
        {QStringLiteral("session_ttl_ms"), sessionTtlMs},
        {QStringLiteral("provider_mode"), QStringLiteral("streaming_sse")},
        {QStringLiteral("transcript_delivery_mode"), QStringLiteral("segment")},
        {QStringLiteral("vad"), vad},
    };
    if (!m_language.isEmpty()) {
        config.insert(QStringLiteral("language"), m_language);
    }
    m_socket.sendTextMessage(QString::fromUtf8(QJsonDocument(QJsonObject{
        {QStringLiteral("type"), QStringLiteral("session.start")},
        {QStringLiteral("config"), config},
    }).toJson(QJsonDocument::Compact)));
#endif
}

void CodexDictationClient::sendAudio([[maybe_unused]] const QByteArray &pcm)
{
#ifdef SPEECHER_WITH_QT_WEBSOCKETS
    if (pcm.isEmpty()) return;
    if (canQueueAudio(m_state)) {
        m_pendingAudio.append(pcm);
    } else if (m_state == State::Streaming) {
        m_sentBytes += pcm.size();
        sendAudioMessage(pcm);
    }
#endif
}

void CodexDictationClient::sendAudioMessage([[maybe_unused]] const QByteArray &pcm)
{
#ifdef SPEECHER_WITH_QT_WEBSOCKETS
    m_socket.sendTextMessage(QString::fromUtf8(QJsonDocument(QJsonObject{
        {QStringLiteral("type"), QStringLiteral("audio.append")},
        {QStringLiteral("audio"), QString::fromLatin1(pcm.toBase64())},
    }).toJson(QJsonDocument::Compact)));
    m_keepAliveTimer.start();
#endif
}

void CodexDictationClient::flushPendingAudio()
{
    for (const QByteArray &pcm : std::as_const(m_pendingAudio)) {
        if (pcm.isEmpty()) {
            sendAudioFlush();
        } else {
            m_sentBytes += pcm.size();
            sendAudioMessage(pcm);
        }
    }
    m_pendingAudio.clear();
}

void CodexDictationClient::endUtterance()
{
#ifdef SPEECHER_WITH_QT_WEBSOCKETS
    if (canQueueAudio(m_state)) {
        m_pendingAudio.append(QByteArray());
    } else if (m_state == State::Streaming) {
        sendAudioFlush();
    }
#endif
}

void CodexDictationClient::sendAudioFlush()
{
#ifdef SPEECHER_WITH_QT_WEBSOCKETS
    m_socket.sendTextMessage(QStringLiteral("{\"type\":\"audio.flush\",\"reason\":\"client\"}"));
    // With none begun, its finals can't be told from the next one's.
    if (!m_openUtterances.isEmpty()) {
        m_flushedBytes = m_sentBytes;
        m_flushedUtterances = m_openUtterances;
    }
#endif
}

void CodexDictationClient::stop()
{
#ifdef SPEECHER_WITH_QT_WEBSOCKETS
    if (canQueueAudio(m_state)) {
        m_state = State::StopPending;
    } else if (m_state == State::Streaming) {
        requestFinalization();
    }
#endif
}

void CodexDictationClient::requestFinalization()
{
#ifdef SPEECHER_WITH_QT_WEBSOCKETS
    m_state = State::Finalizing;
    sendAudioFlush();
    m_socket.sendTextMessage(QStringLiteral("{\"type\":\"session.close\"}"));
    m_closeTimer.start();
#endif
}

qsizetype CodexDictationClient::answeredBytes() const
{
    const bool answered = m_state == State::Streaming
        && std::none_of(m_flushedUtterances.cbegin(), m_flushedUtterances.cend(),
                        [this](const QString &utterance) { return m_openUtterances.contains(utterance); });
    return answered ? m_flushedBytes : 0;
}

void CodexDictationClient::extendCloseWait()
{
#ifdef SPEECHER_WITH_QT_WEBSOCKETS
    if (m_closeTimer.isActive()) {
        m_closeTimer.start();
    }
#endif
}

// Gives out the finals held for the oldest utterances, up to the first
// still being read; all of them, in order, once the session is over.
void CodexDictationClient::releaseFinals(bool all)
{
    while (!m_openUtterances.isEmpty() && (all || m_heldFinals.contains(m_openUtterances.first()))) {
        const QString text = m_heldFinals.take(m_openUtterances.takeFirst());
        if (!text.isEmpty()) {
            emit finalTranscript(text);
        }
    }
    if (m_heldFinals.isEmpty()) {
        m_unansweredTimer.stop();
    } else if (!m_unansweredTimer.isActive()) {
        m_unansweredTimer.start();
    }
}

void CodexDictationClient::cancel()
{
    m_unansweredTimer.stop();
#ifdef SPEECHER_WITH_QT_WEBSOCKETS
    m_state = State::Ended;
    m_connectionTimer.stop();
    m_closeTimer.stop();
    m_keepAliveTimer.stop();
    m_pendingAudio.clear();
    m_socket.abort();
#endif
}

void CodexDictationClient::handleTextMessage([[maybe_unused]] const QString &message)
{
#ifdef SPEECHER_WITH_QT_WEBSOCKETS
    if (m_state == State::Ended) return;
    QJsonParseError parseError;
    const QJsonDocument document = QJsonDocument::fromJson(message.toUtf8(), &parseError);
    if (parseError.error != QJsonParseError::NoError || !document.isObject()) {
        fail(QStringLiteral("Codex dictation stream returned an invalid event payload"),
             false,
             SpeechPhase::Protocol,
             ProviderFailureKind::Other);
        m_socket.close();
        return;
    }

    const QJsonObject event = document.object();
    const QString type = event.value(QStringLiteral("type")).toString();
    if (type == QStringLiteral("session.started")) {
        if (!awaitingConnection(m_state)) return;
        m_connectionTimer.stop();
        if (m_state == State::Connecting) m_state = State::Streaming;
        m_keepAliveTimer.start();
        flushPendingAudio();
        emit connected();
        if (m_state == State::StopPending) requestFinalization();
        return;
    }
    if (type == QStringLiteral("session.updated")
        && event.value(QStringLiteral("session")).toObject()
               .value(QStringLiteral("status")).toString() == QStringLiteral("closed")) {
        // A service-initiated close rolls over inside completed(), which
        // aborts this socket. Close it before notifying the session.
        m_state = State::Ended;
        m_socket.close();
        releaseFinals(true);
        emit completed();
        return;
    }
    if (type == QStringLiteral("speech.started")) {
        const QString utteranceId = event.value(QStringLiteral("utterance_id")).toString();
        if (!utteranceId.isEmpty() && !m_finalUtteranceIds.contains(utteranceId)
            && !m_openUtterances.contains(utteranceId)) {
            m_openUtterances.append(utteranceId);
        }
        return;
    }
    if (type == QStringLiteral("transcript.segment")) {
        extendCloseWait();
        const QString utteranceId = event.value(QStringLiteral("utterance_id")).toString();
        if (!utteranceId.isEmpty() && m_finalUtteranceIds.contains(utteranceId)) {
            return;
        }
        // Only the oldest utterance still being read shows: a later one's
        // words come after its final.
        if (m_openUtterances.indexOf(utteranceId) > 0) {
            return;
        }
        if (m_unansweredTimer.isActive()) {
            m_unansweredTimer.start();
        }
        const QString text = event.value(QStringLiteral("text")).toString().trimmed();
        if (!text.isEmpty()) {
            emit partialTranscript(text);
        }
        return;
    }
    if (type == QStringLiteral("transcript.final")) {
        extendCloseWait();
        const QString utteranceId = event.value(QStringLiteral("utterance_id")).toString();
        if (!utteranceId.isEmpty() && m_finalUtteranceIds.contains(utteranceId)) {
            return;
        }
        const QString text = event.value(QStringLiteral("text")).toString().trimmed();
        if (!text.isEmpty() && !utteranceId.isEmpty()) {
            m_finalUtteranceIds.insert(utteranceId);
        }
        if (m_openUtterances.contains(utteranceId)) {
            m_heldFinals.insert(utteranceId, text);
            releaseFinals(false);
        } else if (!text.isEmpty()) {
            emit finalTranscript(text);
        }
        return;
    }
    const bool transcriptFailed = type == QStringLiteral("transcript.failed");
    const bool sessionFailed = type == QStringLiteral("session.error") && event.value(QStringLiteral("fatal")).toBool();
    if (transcriptFailed || sessionFailed) {
        const QJsonObject error = event.value(QStringLiteral("error")).toObject();
        QString detail = error.value(QStringLiteral("message")).toString(
            transcriptFailed ? QStringLiteral("Codex dictation failed to transcribe an utterance") : QString());
        if (sessionFailed && detail.isEmpty()) detail = QStringLiteral("Codex dictation session failed");
        const ProviderFailureKind kind = streamedErrorKind(error);
        const bool authentication = kind == ProviderFailureKind::Authentication || isAuthenticationError(detail);
        fail(detail,
             !authentication && error.value(QStringLiteral("retryable")).toBool(true),
             authentication ? SpeechPhase::Authentication
                            : (m_state == State::Finalizing ? SpeechPhase::Finalize : SpeechPhase::Streaming),
             authentication ? ProviderFailureKind::Authentication : kind);
        m_socket.close();
    }
#endif
}

void CodexDictationClient::fail(const QString &message,
                                bool retryable,
                                SpeechPhase phase,
                                ProviderFailureKind kind)
{
    if (m_state == State::Ended) {
        return;
    }
    m_state = State::Ended;
    emit failed(message, retryable, phase, kind);
}

} // namespace speecher
