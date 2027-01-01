#pragma once

#include "providers/SpeechTranscriber.h"

#include <QNetworkAccessManager>
#include <QNetworkRequest>
#include <QPointer>
#include <QTimer>

#include <limits>
#include <optional>

class QHttpMultiPart;
class QNetworkReply;

namespace speecher {

// The request for one upload's audio: a multipart body when parts is set,
// which the caller then owns, else body. refusal, when set, says why the
// audio can't go in one request, and nothing is sent.
struct SpeechUpload {
    QNetworkRequest request;
    QHttpMultiPart *parts = nullptr;
    QByteArray body;
    QString refusal{};
};

// The message in a server's error answer: OpenAI's error.message or error,
// a top-level message, Deepgram's err_msg, or a detail (a string, an object's
// message or the first of a list's msg), with an error string before a
// detail that adds to it. fallback when the body has none.
QString serverErrorMessage(const QByteArray &body, const QString &fallback);

// Transcription by upload: the attempt's audio is posted once input
// finishes, and the answer is its text. What the request looks like and
// where the answer keeps the text is the subclass's; the rest is here.
// Sends the audio once; a failure fails the attempt, and another attempt may
// get the audio again.
//
// A recording cuts the audio into utterances instead: each is posted on its
// own, after the one before has answered, with the end of the text before it
// as context, and its text, empty when it had no words, is a final. The
// quiet between them is not sent, but for a short lead-in. One that fails in
// a way that may pass is reported and the next still goes; any other failure
// fails the attempt. No audio is sent twice and none overlaps. Past two
// minutes of speech waiting, the oldest utterance is dropped and reported.
//
// An answer streamed as server-sent events (text/event-stream) is read as
// OpenAI's transcript.text.delta and transcript.text.done events, or
// Speaches' untyped {"text": …} segments.
class UploadSpeechTranscriber : public SpeechTranscriber {
    Q_OBJECT

public:
    bool requiresRefresh(const SpeechSettings &settings, const AccountSettings &accounts) const override;
    bool streamsFinalText(const SpeechSettings &settings) const override;
    int utteranceAnswerTimeoutMs() const override;
    bool takesRecordingAtOnce() const override { return true; }
    void startAttempt(quint64 attemptId, const SpeechSettings &settings, const SpeechAttemptOptions &options) override;
    void sendAudio(quint64 attemptId, const QByteArray &pcm) override;
    void finishInput(quint64 attemptId) override;
    void cancelAttempt(quint64 attemptId) override;
    void endUtterance(quint64 attemptId) override;
    void beginUtterance(quint64 attemptId) override;
    bool answersEachUtterance() const override { return true; }

protected:
    // name starts every failure's message: "Speech endpoint", "Groq". A
    // batch server sends nothing while it transcribes, so the inactivity
    // limit allows a long recording on a slow machine; the deadline caps a
    // server that keeps trickling.
    UploadSpeechTranscriber(const QString &name, QObject *parent, int inactivityTimeoutMs, int deadlineMs);

    // Keeps what the attempt's uploads need from settings, at its start.
    virtual void readSettings(const SpeechSettings &settings) = 0;
    // The request for pcm, 16 kHz mono. context is the end of the text the
    // attempt's utterances have had so far, empty outside a recording.
    virtual SpeechUpload upload(const QByteArray &pcm, const QString &context) const = 0;
    // The text of an answer that isn't streamed, empty for silence, or
    // nothing when it holds no transcript.
    virtual std::optional<QString> transcript(const QByteArray &body) const = 0;
    // The most audio one request takes. A longer dictation goes in several,
    // one after another, cut at its pauses.
    virtual qsizetype longestUploadBytes() const { return std::numeric_limits<qsizetype>::max(); }
    // What a failed request means where the service's statuses differ.
    virtual ProviderFailure classified(ProviderFailure failure) const { return failure; }

    // A provider with its own streaming transport still uses this queue.
    virtual void postAudio(const QByteArray &pcm, const QString &context);
    virtual bool uploading() const { return !m_reply.isNull(); }
    void acceptTranscript(const QString &text);
    void rejectUpload(const ProviderFailure &failure);
    quint64 attemptId() const { return m_attemptId; }

private:
    void closeUtterance();
    void uploadNextUtterance();
    void readStream();
    void finishReply(QNetworkReply *reply, quint64 attemptId);
    void finishUtterance(const QString &text);

    QString m_name;
    int m_inactivityTimeoutMs;
    int m_deadlineMs;
    QTimer m_inactivityTimer;
    QTimer m_deadlineTimer;
    QString m_timeoutReason;
    QString m_streamError;
    ProviderFailureKind m_streamErrorKind = ProviderFailureKind::Server;
    QNetworkAccessManager m_network;
    QPointer<QNetworkReply> m_reply;
    quint64 m_attemptId = 0;
    bool m_inputFinished = false;
    // The open utterance's audio, or outside one the lead-in for the next.
    QByteArray m_pcm;
    // The caller marks the attempt's utterances, so its text comes an
    // utterance at a time; see SpeechAttemptOptions::cutIntoUtterances.
    bool m_cutIntoUtterances = false;
    // Between beginUtterance() and endUtterance().
    bool m_utteranceOpen = false;
    // Utterances waiting for the one uploading, oldest first.
    QList<QByteArray> m_utterances;
    // The end of the text the attempt's utterances have had so far.
    QString m_heardTail;
    // What is left of a dictation too long for one request, and the text so
    // far.
    QList<QByteArray> m_pieces;
    QString m_piecesText;
    QByteArray m_sseBuffer;
    QString m_streamedText;
    QString m_doneText;
    bool m_streaming = false;
};

} // namespace speecher
