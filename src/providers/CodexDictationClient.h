#pragma once

#include "core/ProviderFailure.h"
#include "providers/WebSocketClose.h"

#include <QByteArray>
#include <QHash>
#include <QList>
#include <QObject>
#include <QTimer>
#include <QSet>
#include <QUrl>

#ifdef SPEECHER_WITH_QT_WEBSOCKETS
#include <QWebSocket>
#endif

namespace speecher {

// The chatgpt.com backend is guarded as a browser client. Match the Linux
// Codex client's Chromium user agent so requests reach the dictation and
// transcription services instead of Cloudflare's HTML browser challenge.
inline constexpr auto codexBrowserUserAgent =
    "Mozilla/5.0 (X11; Linux x86_64) AppleWebKit/537.36 "
    "(KHTML, like Gecko) Chrome/144.0.0.0 Safari/537.36";

class CodexDictationClient final : public QObject {
    Q_OBJECT

public:
    // The service ends a session once session_ttl_ms passes with no audio
    // (expires_at_ms = last_activity_ms + session_ttl_ms, and every
    // audio.append moves last_activity_ms), and it says nothing when that
    // happens: the next audio.append gets session_not_found. A live stream
    // that has sent no audio for idleKeepAliveMs (the microphone's voice
    // gate holds silence back) sends 100 ms of silence, so a pause longer
    // than the TTL can't swallow the first words after it. Half the TTL
    // leaves minutes of slack for a late timer.
    static constexpr int sessionTtlMs = 300000;
    static constexpr int idleKeepAliveMs = sessionTtlMs / 2;

    // closeTimeoutMs: how long the service may go quiet after the client
    // asks to close before the stream counts as failed. unansweredMs: how long
    // it may say nothing of an utterance while a later one's final waits.
    explicit CodexDictationClient(QObject *parent = nullptr,
                                  int closeTimeoutMs = 8000,
                                  int keepAliveMs = idleKeepAliveMs,
                                  int unansweredMs = 5000);

    // spokenLanguage is a SpeechSettings::language; Automatic sends none,
    // which the service takes as detect.
    void start(const QUrl &url, const QString &accessToken, int sampleRateHz, const QString &spokenLanguage);
    void sendAudio(const QByteArray &pcm);
    // Asks for the final of the utterance sent so far with an audio.flush and
    // keeps the session open. The server's VAD does not end an utterance at a
    // silence, and sends transcript.final only after a flush
    // (docs/research/0004). Before session.started, the flush follows the
    // audio that waits for it.
    void endUtterance();
    // The audio up to the last flush, once every utterance it ended has its
    // final; else 0.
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

private:
    using State = SpeechSocketState;

    void sendSessionStart();
    void sendAudioMessage(const QByteArray &pcm);
    void flushPendingAudio();
    void sendAudioFlush();
    void requestFinalization();
    void extendCloseWait();
    void releaseFinals(bool all);
    void handleTextMessage(const QString &message);
    void fail(const QString &message, bool retryable, SpeechPhase phase, ProviderFailureKind kind);

#ifdef SPEECHER_WITH_QT_WEBSOCKETS
    QWebSocket m_socket;
    QTimer m_connectionTimer;
    QTimer m_closeTimer;
    QTimer m_keepAliveTimer;
#endif
    // What waits for session.started, in order: audio, and an empty entry for
    // each endUtterance().
    QList<QByteArray> m_pendingAudio;
    QSet<QString> m_finalUtteranceIds;
    // Utterances the service has heard and not yet given out the text of, in
    // the order they were spoken, and the finals that came early. The service
    // reads utterances side by side, so a short one's final can overtake the
    // one before it.
    QStringList m_openUtterances;
    // What was sent in all and up to the last flush, and what that ended.
    qsizetype m_sentBytes = 0;
    qsizetype m_flushedBytes = 0;
    QStringList m_flushedUtterances;
    QHash<QString, QString> m_heldFinals;
    // Runs while finals are held. The service may start an utterance at a
    // short sound and never answer it.
    QTimer m_unansweredTimer;
    State m_state = State::Idle;
    int m_sampleRateHz = 0;
    QString m_language;
};

} // namespace speecher
