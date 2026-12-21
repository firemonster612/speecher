#pragma once

#include <QByteArray>
#include <QList>
#include <QObject>
#include <QStringList>
#include <QTimer>
#include <QUrl>
#include <QUrlQuery>

#include "core/ProviderFailure.h"
#include "providers/WebSocketClose.h"
#include "providers/ClaudeVoiceProtocol.h"

#ifdef SPEECHER_WITH_QT_WEBSOCKETS
#include <QWebSocket>
#endif

namespace speecher {

class ClaudeVoiceClient : public QObject {
    Q_OBJECT

public:
    explicit ClaudeVoiceClient(QObject *parent = nullptr, int connectionTimeoutMs = 10000);

    void start(const QUrl &url, const QString &accessToken, const QStringList &vocabulary,
               const QString &spokenLanguage);
    void sendAudio(const QByteArray &pcm);
    void stop();
    void cancel();

signals:
    void partialTranscript(const QString &text);
    void finalTranscript(const QString &text);
    void completed();
    void connected();
    void closed();
    void failed(const QString &message, bool retryable, speecher::SpeechPhase phase,
                speecher::ProviderFailureKind kind);
    void debugSchema(const QString &message);

private:
    using State = SpeechSocketState;

    void queueAudio(const QByteArray &pcm);
    void flushPendingAudio();
    void clearPendingAudio();
    void requestFinalization();
    void fail(const QString &message, bool retryable, SpeechPhase phase, ProviderFailureKind kind);
    void handleTextMessage(const QString &message);

#ifdef SPEECHER_WITH_QT_WEBSOCKETS
    QWebSocket m_socket;
#endif
    QTimer m_keepAliveTimer;
    QTimer m_connectionTimer;
    // From stop() until the stream has finalized.
    QTimer m_stopTimer;
    QList<QByteArray> m_pendingAudio;
    QString m_lastInterim;
    qsizetype m_pendingAudioBytes = 0;
    State m_state = State::Idle;
    bool m_debugSchema = false;
    int m_connectionTimeoutMs = 10000;
};

} // namespace speecher
