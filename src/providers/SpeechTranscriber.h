#pragma once

#include "core/AppSettings.h"
#include "core/ProviderFailure.h"
#include "providers/PreparationJob.h"

#include <QList>
#include <QObject>

#include <functional>
#include <optional>

namespace speecher {

// What every speech provider implements: it turns an attempt's audio into the
// Raw Transcript, and says why when it can't.

struct SpeechFailure {
    quint64 attemptId = 0;
    QString message;
    bool retryable = false;
    SpeechPhase phase = SpeechPhase::Connect;
    ProviderFailureKind kind = ProviderFailureKind::Other;
    int httpStatus = 0;
};

// A stretch of the Raw Transcript and when it was spoken, in milliseconds from
// the start of the attempt's audio.
struct TranscriptSegment {
    qint64 startMs = 0;
    qint64 endMs = 0;
    QString text;

    bool operator==(const TranscriptSegment &) const = default;
};

// What a transcript's segments are: none, as the provider divides it, or its
// words.
enum class TranscriptTiming { None, Segments, Words };

// What the run starting an attempt asks of it beyond the speech settings.
// Never stored.
struct SpeechCleanup {
    QString style{};
    RefinementContext context{};
    QStringList vocabulary{};
    QString effort{};
    QStringList services{}; // Only these attempts may clean up in the same request.
    // Dictation may get its screenshot after the speech attempt starts.
    std::function<void(RefinementContext &)> addScreenshotContext = {};
};

struct SpeechAttemptOptions {
    // Set where a provider that can time its transcript so should; dictation
    // leaves it off, because asking a model for timings slows it and can
    // change the text it returns.
    TranscriptTiming timing = TranscriptTiming::None;
    // A recording sets it: it marks where each utterance begins and ends
    // (see beginUtterance), and the audio outside them is quiet.
    bool cutIntoUtterances = false;
    // A pass over a call that has ended: This computer runs it only while no
    // dictation and no other recording does, so an answer may take as long as
    // they last.
    bool background = false;
    // Only for speech models that can apply the writing profile themselves.
    std::optional<SpeechCleanup> cleanup{};
};

class SpeechTranscriber : public QObject {
    Q_OBJECT

public:
    using QObject::QObject;
    // The sign-in methods take the accounts a provider that signs in reads
    // its credentials from.
    // Whether the sign-in is due to renew. Asked on the GUI thread, so it
    // reads no credentials: it answers from what a preparation last read.
    virtual bool requiresRefresh(const SpeechSettings &settings, const AccountSettings &accounts) const = 0;
    virtual std::optional<PreparationJob> createPrepareJob(const SpeechSettings &,
                                                           const AccountSettings &)
    {
        return std::nullopt;
    }
    // A failure sends a Dictation Session on to the next provider whatever its
    // kind, so one the provider cannot classify is Unavailable.
    virtual std::optional<ProviderFailure> prepare(const SpeechSettings &settings,
                                                   const AccountSettings &accounts) = 0;
    // Whether prepare() renews a sign-in that expires, so one the service
    // turned down may be taken once it has run again. A key from Settings
    // is not renewed.
    virtual bool renewsSignIn() const { return false; }
    // How long the provider may take to answer an utterance once it has all
    // of it; a recording's stop waits that long for each one left.
    virtual int utteranceAnswerTimeoutMs() const { return 15000; }
    // Whether finalTranscript arrives while the audio still streams, an
    // utterance at a time, by itself or at each endUtterance(), rather than
    // all at the end. A recording needs it.
    virtual bool streamsFinalText(const SpeechSettings &) const
    {
        return false;
    }
    // Whether sendAudio takes a whole recording in one go. A live stream gets
    // it no faster than kSpeechCatchUpIntervalMs allows.
    virtual bool takesRecordingAtOnce() const { return false; }
    // Asked as a final comes: how much of the attempt's audio the finals so far
    // are all the words of, never more, as a stream that ends on its own is
    // heard again from there. 0 where it can't tell.
    virtual qsizetype answeredBytes() const { return 0; }
    virtual void startAttempt(quint64 attemptId, const SpeechSettings &settings,
                              const SpeechAttemptOptions &options) = 0;
    virtual void sendAudio(quint64 attemptId, const QByteArray &pcm) = 0;
    virtual void finishInput(quint64 attemptId) = 0;
    virtual void cancelAttempt(quint64 attemptId) = 0;
    // Finalizes the utterance heard so far while the stream carries on, for a
    // provider that does not end one at a silence by itself. Providers that do
    // ignore it.
    virtual void endUtterance(quint64) {}
    // With SpeechAttemptOptions::cutIntoUtterances, whether every utterance
    // ended gets one answer, in order: a final, empty when it held no words,
    // or utteranceFailed().
    virtual bool answersEachUtterance() const { return false; }
    // With SpeechAttemptOptions::cutIntoUtterances, the audio from here on is the
    // next utterance, and what came since the last ended was quiet. Providers
    // that take the quiet too ignore it.
    virtual void beginUtterance(quint64) {}

signals:
    // Optional: the service accepted the attempt's stream, so audio sent from
    // here on reaches it. Text from the attempt implies it.
    void attemptConnected(quint64 attemptId);
    void partialTranscript(quint64 attemptId, const QString &text);
    void finalTranscript(quint64 attemptId, const QString &text);
    // Optional: a whole-attempt transcript that supersedes the accumulated
    // finals, emitted before attemptCompleted by providers that retranscribe
    // the buffered audio in one pass at the end.
    void attemptTranscript(quint64 attemptId, const QString &text);
    // Optional: when each part of that whole-attempt transcript was spoken,
    // emitted just before it by providers whose service returns timings.
    void attemptSegments(quint64 attemptId, const QList<speecher::TranscriptSegment> &segments);
    void attemptCompleted(quint64 attemptId);
    void failed(const speecher::SpeechFailure &failure);
    // Optional: an utterance endUtterance() ended was not transcribed, or
    // only in part, and the attempt goes on with the next.
    void utteranceFailed(const speecher::SpeechFailure &failure);
};

} // namespace speecher
