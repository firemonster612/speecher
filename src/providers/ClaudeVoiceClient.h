#pragma once

#include <QByteArray>
#include <QList>
#include <QDeadlineTimer>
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
    // What a finished sentence answers: all that was sent, but for the silence
    // that ended it. 0 while the service may still be behind.
    qsizetype answeredBytes() const;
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
    void sendPcm(const QByteArray &pcm);
    void requestFinalization();
    void complete();
    void fail(const QString &message, bool retryable, SpeechPhase phase, ProviderFailureKind kind);
    void handleTextMessage(const QString &message);

#ifdef SPEECHER_WITH_QT_WEBSOCKETS
    QWebSocket m_socket;
#endif
    QTimer m_keepAliveTimer;
    QTimer m_connectionTimer;
    // Since stop(), or since the service last sent words after it.
    QTimer m_stopTimer;
    // When the service has heard what it was sent. Where the input ends before
    // that, more sentences may follow the one that answers first: the stream is
    // over once it closes or m_quietTimer runs out after one.
    QDeadlineTimer m_heardBy;
    qsizetype m_sentBytes = 0;
    bool m_behindAtStop = false;
    QTimer m_quietTimer;
    QList<QByteArray> m_pendingAudio;
    QString m_lastInterim;
    qsizetype m_pendingAudioBytes = 0;
    State m_state = State::Idle;
    bool m_debugSchema = false;
    int m_connectionTimeoutMs = 10000;
};

} // namespace speecher
