#include "providers/UploadSpeechTranscriber.h"

#include "core/WordSpacing.h"
#include "providers/AudioPieces.h"
#include "providers/ProviderFailureClassification.h"
#include "providers/ServerSentEvents.h"
#include "providers/SpeechAudio.h"

#include <QHttpMultiPart>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkReply>

#include <algorithm>
#include <numeric>

namespace speecher {
namespace {

// How much of the text before an utterance its context carries: about a
// sentence, well inside the 224 tokens Whisper reads of a prompt.
constexpr qsizetype promptTailChars = 200;
// How long an utterance's upload may take, before the server's silence while
// it transcribes.
constexpr int uploadAllowanceMs = 5000;
// The most speech waiting for its upload, two minutes: a server slower than
// the speech falls no further behind, and the waiting audio stays bounded.
constexpr qsizetype mostWaitingBytes = qsizetype(120) * kSpeechBytesPerSecond;

// OpenAI's 429 for an account out of credit, which waiting does not mend.
bool isQuotaSpent(const QByteArray &body)
{
    return QJsonDocument::fromJson(body).object().value(QStringLiteral("error")).toObject()
               .value(QStringLiteral("code")).toString() == QStringLiteral("insufficient_quota");
}

// Whether the first character with a script of its own, past punctuation and
// digits, is in a script written without spaces between words.
template <typename Iterator>
bool firstLetterWrittenWithoutSpaces(Iterator begin, Iterator end)
{
    const Iterator letter = std::find_if(begin, end, [](QChar c) { return c.script() > QChar::Script_Common; });
    return letter != end && writtenWithoutSpaces(letter->script());
}

// A trimmed segment as it follows text: after a space, the way Whisper spaces
// segments, except next to a script written without spaces between words.
QString spacedSegment(const QString &text, const QString &segment)
{
    if (text.isEmpty() || segment.isEmpty() || firstLetterWrittenWithoutSpaces(text.rbegin(), text.rend())
        || firstLetterWrittenWithoutSpaces(segment.begin(), segment.end())) {
        return segment;
    }
    return QLatin1Char(' ') + segment;
}

SpeechFailure finalizeFailure(quint64 attemptId, const ProviderFailure &failure)
{
    return {attemptId, failure.message, false, SpeechPhase::Finalize, failure.kind, failure.httpStatus};
}

// pcm in runs no longer than longest, each ending at a pause.
QList<QByteArray> cutAtPauses(const QByteArray &pcm, qsizetype longest)
{
    QList<QByteArray> runs;
    AudioPieces pieces;
    qsizetype start = 0;
    for (qsizetype at = 0; at < pcm.size();) {
        const qsizetype end = at + pieces.fit(QByteArrayView(pcm).sliced(at)).bytes;
        if (end - start > longest && at > start) {
            runs.append(pcm.sliced(start, at - start));
            start = at;
        }
        at = end;
    }
    runs.append(pcm.sliced(start));
    return runs;
}

// The last promptTailChars of text, from the start of a word where it has
// spaces.
QString promptTail(const QString &text)
{
    if (text.size() <= promptTailChars) return text;
    const QString tail = text.right(promptTailChars);
    const qsizetype space = tail.indexOf(QLatin1Char(' '));
    return space < 0 ? tail : tail.mid(space + 1);
}

// What a detail says: itself as a string, an object's message, or the first
// msg of a list of them (FastAPI's validation errors).
QString detailMessage(const QJsonValue &detail)
{
    if (detail.isString()) return detail.toString();
    if (detail.isObject()) return detail.toObject().value(QStringLiteral("message")).toString();
    return detail.toArray().at(0).toObject().value(QStringLiteral("msg")).toString();
}

} // namespace

QString serverErrorMessage(const QByteArray &body, const QString &fallback)
{
    const QJsonObject object = QJsonDocument::fromJson(body).object();
    const QJsonValue error = object.value(QStringLiteral("error"));
    if (error.isObject()) {
        if (const QString message = error.toObject().value(QStringLiteral("message")).toString(); !message.isEmpty()) {
            return message;
        }
    }
    const QString detail = detailMessage(object.value(QStringLiteral("detail")));
    if (error.isString() && !error.toString().isEmpty()) {
        return detail.isEmpty() ? error.toString() : QStringLiteral("%1: %2").arg(error.toString(), detail);
    }
    for (const QString &message : {object.value(QStringLiteral("message")).toString(),
                                   object.value(QStringLiteral("err_msg")).toString(), detail}) {
        if (!message.isEmpty()) return message;
    }
    return fallback;
}

UploadSpeechTranscriber::UploadSpeechTranscriber(const QString &name, QObject *parent, int inactivityTimeoutMs,
                                                 int deadlineMs)
    : SpeechTranscriber(parent)
    , m_name(name)
    , m_inactivityTimeoutMs(inactivityTimeoutMs)
    , m_deadlineMs(deadlineMs)
{
    m_inactivityTimer.setSingleShot(true);
    m_deadlineTimer.setSingleShot(true);
    // Aborting leaves m_reply set, so the finished handler reports a failure.
    const auto timeout = [this](const QString &reason) {
        if (m_reply) {
            m_timeoutReason = reason;
            m_reply->abort();
        }
    };
    connect(&m_inactivityTimer, &QTimer::timeout, this, [this, timeout] {
        timeout(QStringLiteral("the server sent nothing for %1 s").arg(m_inactivityTimeoutMs / 1000));
    });
    connect(&m_deadlineTimer, &QTimer::timeout, this, [this, timeout] {
        timeout(QStringLiteral("no complete answer within %1 s").arg(m_deadlineMs / 1000));
    });
}

bool UploadSpeechTranscriber::requiresRefresh(const SpeechSettings &, const AccountSettings &) const
{
    return false;
}

bool UploadSpeechTranscriber::streamsFinalText(const SpeechSettings &) const
{
    return true;
}

int UploadSpeechTranscriber::utteranceAnswerTimeoutMs() const
{
    return uploadAllowanceMs + m_inactivityTimeoutMs;
}

void UploadSpeechTranscriber::startAttempt(quint64 attemptId, const SpeechSettings &settings,
                                           const SpeechAttemptOptions &options)
{
    cancelAttempt(m_attemptId);
    m_attemptId = attemptId;
    readSettings(settings);
    m_inputFinished = false;
    m_pcm.clear();
    m_cutIntoUtterances = options.cutIntoUtterances;
    m_utteranceOpen = false;
    m_utterances.clear();
    m_heardTail.clear();
    m_pieces.clear();
    m_piecesText.clear();
    // There is no stream to open: the audio waits here for the upload, so
    // all of it reaches the server.
    emit attemptConnected(attemptId);
}

void UploadSpeechTranscriber::sendAudio(quint64 attemptId, const QByteArray &pcm)
{
    if (attemptId != m_attemptId || m_inputFinished) {
        return;
    }
    m_pcm += pcm;
    if (m_cutIntoUtterances && !m_utteranceOpen && m_pcm.size() > kUtteranceLeadInBytes) {
        m_pcm.remove(0, m_pcm.size() - kUtteranceLeadInBytes);
    }
}

void UploadSpeechTranscriber::finishInput(quint64 attemptId)
{
    if (attemptId != m_attemptId || m_inputFinished) {
        return;
    }
    m_inputFinished = true;
    if (m_cutIntoUtterances) {
        // An utterance still open goes up; the quiet outside one never does,
        // as a batch model writes words into silence.
        closeUtterance();
        m_pcm.clear();
        if (!uploading()) {
            uploadNextUtterance();
        }
        return;
    }
    if (m_pcm.isEmpty()) {
        emit attemptCompleted(attemptId);
        return;
    }
    m_pieces = cutAtPauses(std::exchange(m_pcm, {}), longestUploadBytes());
    postAudio(m_pieces.takeFirst(), {});
}

void UploadSpeechTranscriber::beginUtterance(quint64 attemptId)
{
    if (attemptId == m_attemptId && m_cutIntoUtterances && !m_inputFinished) {
        m_utteranceOpen = true;
    }
}

void UploadSpeechTranscriber::endUtterance(quint64 attemptId)
{
    if (attemptId != m_attemptId || !m_utteranceOpen) {
        return;
    }
    closeUtterance();
    if (!uploading()) {
        uploadNextUtterance();
    }
}

// The open utterance waits for its upload. Past mostWaitingBytes the oldest
// waiting goes, reported as an utterance that failed; the newest always stays.
void UploadSpeechTranscriber::closeUtterance()
{
    if (!std::exchange(m_utteranceOpen, false) || m_pcm.isEmpty()) {
        return;
    }
    m_utterances.append(std::exchange(m_pcm, {}));
    qsizetype waiting = std::accumulate(m_utterances.cbegin(), m_utterances.cend(), qsizetype(0),
                                        [](qsizetype sum, const QByteArray &pcm) { return sum + pcm.size(); });
    while (waiting > mostWaitingBytes && m_utterances.size() > 1) {
        const qsizetype dropped = m_utterances.takeFirst().size();
        waiting -= dropped;
        emit utteranceFailed(finalizeFailure(
            m_attemptId, {ProviderFailureKind::Timeout,
                          QStringLiteral("%1 fell behind the speech; %2 s of it went untranscribed")
                              .arg(m_name)
                              .arg(dropped / kSpeechBytesPerSecond)}));
    }
}

// One upload at a time, so each has the text before it and the finals come
// in order.
void UploadSpeechTranscriber::uploadNextUtterance()
{
    if (m_utterances.isEmpty()) {
        if (m_inputFinished) {
            emit attemptCompleted(m_attemptId);
        }
        return;
    }
    postAudio(m_utterances.takeFirst(), m_heardTail);
}

void UploadSpeechTranscriber::postAudio(const QByteArray &pcm, const QString &context)
{
    const quint64 attemptId = m_attemptId;
    const SpeechUpload request = upload(pcm, context);
    if (!request.refusal.isEmpty()) {
        delete request.parts;
        // Another service may take it.
        emit failed(finalizeFailure(attemptId, {ProviderFailureKind::Unavailable,
                                                m_name + QStringLiteral(" failed: ") + request.refusal}));
        return;
    }
    m_sseBuffer.clear();
    m_streamedText.clear();
    m_doneText.clear();
    m_streaming = false;
    m_timeoutReason.clear();
    m_streamError.clear();
    QNetworkReply *reply = request.parts ? m_network.post(request.request, request.parts)
                                         : m_network.post(request.request, request.body);
    if (request.parts) {
        request.parts->setParent(reply);
    }
    m_reply = reply;
    m_inactivityTimer.start(m_inactivityTimeoutMs);
    m_deadlineTimer.start(m_deadlineMs);
    connect(reply, &QNetworkReply::uploadProgress, this, [this, reply] {
        if (reply == m_reply) m_inactivityTimer.start(m_inactivityTimeoutMs);
    });
    connect(reply, &QNetworkReply::readyRead, this, [this, reply] {
        if (reply != m_reply) return;
        m_inactivityTimer.start(m_inactivityTimeoutMs);
        m_streaming = reply->header(QNetworkRequest::ContentTypeHeader).toString()
                          .startsWith(QStringLiteral("text/event-stream"));
        if (m_streaming) readStream();
    });
    connect(reply, &QNetworkReply::finished, this, [this, reply, attemptId] { finishReply(reply, attemptId); });
}

// transcript.text.delta events carry pieces, transcript.text.done the whole.
// Speaches before 0.9 sends untyped {"text": …} events, one per segment.
void UploadSpeechTranscriber::readStream()
{
    if (!m_streamError.isEmpty()) return;
    m_sseBuffer += m_reply->readAll();
    while (const std::optional<SseFrame> frame = takeSseFrame(m_sseBuffer)) {
        const QJsonObject event = QJsonDocument::fromJson(frame->data).object();
        const QString type = event.value(QStringLiteral("type")).toString(QString::fromUtf8(frame->name));
        if (type == QStringLiteral("error") || frame->name == "error") {
            m_streamError = serverErrorMessage(frame->data, QStringLiteral("stream error"));
            m_streamErrorKind = streamedErrorKind(event.value(QStringLiteral("error")).toObject());
            // Avoid re-entering the reply's readyRead handler through abort().
            QMetaObject::invokeMethod(m_reply, &QNetworkReply::abort, Qt::QueuedConnection);
            return;
        }
        QString piece;
        if (type == QStringLiteral("transcript.text.delta")) {
            piece = event.value(QStringLiteral("delta")).toString();
        } else if (type.isEmpty()) {
            piece = spacedSegment(m_streamedText, event.value(QStringLiteral("text")).toString().trimmed());
        } else if (type == QStringLiteral("transcript.text.done")) {
            m_doneText = event.value(QStringLiteral("text")).toString();
        }
        if (!piece.isEmpty()) {
            m_streamedText += piece;
            emit partialTranscript(m_attemptId, m_streamedText);
        }
    }
}

void UploadSpeechTranscriber::finishReply(QNetworkReply *reply, quint64 attemptId)
{
    reply->deleteLater();
    if (reply != m_reply || attemptId != m_attemptId) {
        return;
    }
    if (m_streaming) readStream();
    m_reply.clear();
    m_inactivityTimer.stop();
    m_deadlineTimer.stop();
    const QByteArray body = m_streaming ? QByteArray() : reply->readAll();
    const QString prefix = m_name + QStringLiteral(" failed: ");
    if (!m_streamError.isEmpty() || reply->error() != QNetworkReply::NoError) {
        const ProviderFailure failure = !m_streamError.isEmpty()
            ? ProviderFailure{m_streamErrorKind, prefix + m_streamError,
                              reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt()}
            : !m_timeoutReason.isEmpty()
            ? ProviderFailure{ProviderFailureKind::Timeout, prefix + m_timeoutReason}
            : classified(replyFailure(*reply, prefix + serverErrorMessage(body, reply->errorString())));
        // Text the stream already produced is the dictation, cut short: keep
        // what arrived, for where nobody hears the audio again.
        const QString kept = m_streaming ? m_streamedText.trimmed() : QString();
        if (!kept.isEmpty()) {
            qWarning().noquote() << failure.message << "- keeping the text streamed so far";
        }
        if (m_cutIntoUtterances) {
            if (!kept.isEmpty()) {
                finishUtterance(kept);
            }
            // A failure that may pass costs this utterance alone. Any other,
            // such as a refused key, a wrong path or a spent quota, would
            // fail every one, so it stops the stream.
            if (!isTransientFailure(failure.kind) || isQuotaSpent(body)) {
                emit failed(finalizeFailure(attemptId, failure));
                return;
            }
            emit utteranceFailed(finalizeFailure(attemptId, failure));
            uploadNextUtterance();
            return;
        }
        if (!kept.isEmpty()) {
            emit attemptTranscript(attemptId, kept);
        }
        emit failed(finalizeFailure(attemptId, failure));
        return;
    }
    QString text;
    if (m_streaming) {
        text = m_doneText.isEmpty() ? m_streamedText : m_doneText;
    } else {
        // Anything but the transcript asked for, such as a page a proxy or a
        // wrong path answered with, is a failure, not silence; an empty text
        // is silence. Like a refused key it would fail every utterance.
        const std::optional<QString> answered = transcript(body);
        if (!answered) {
            emit failed(finalizeFailure(attemptId, {ProviderFailureKind::InvalidResult,
                                                    prefix + QStringLiteral("the response held no transcript")}));
            return;
        }
        text = *answered;
    }
    acceptTranscript(text);
}

void UploadSpeechTranscriber::rejectUpload(const ProviderFailure &failure)
{
    if (m_cutIntoUtterances && isTransientFailure(failure.kind)) {
        emit utteranceFailed(finalizeFailure(m_attemptId, failure));
        uploadNextUtterance();
        return;
    }
    emit failed(finalizeFailure(m_attemptId, failure));
}

void UploadSpeechTranscriber::acceptTranscript(const QString &text)
{
    const quint64 attemptId = m_attemptId;
    const QString trimmed = text.trimmed();
    if (m_cutIntoUtterances) {
        finishUtterance(trimmed);
        uploadNextUtterance();
        return;
    }
    m_piecesText += spacedSegment(m_piecesText, trimmed);
    if (!m_pieces.isEmpty()) {
        postAudio(m_pieces.takeFirst(), promptTail(m_piecesText));
        return;
    }
    if (!m_piecesText.isEmpty()) {
        emit attemptTranscript(attemptId, m_piecesText);
    }
    emit attemptCompleted(attemptId);
}

// Every answered utterance is a final, one with no words too, so the caller
// knows it was answered.
void UploadSpeechTranscriber::finishUtterance(const QString &text)
{
    if (!text.isEmpty()) {
        m_heardTail = promptTail(m_heardTail + spacedSegment(m_heardTail, text));
    }
    emit finalTranscript(m_attemptId, text);
}

void UploadSpeechTranscriber::cancelAttempt(quint64 attemptId)
{
    if (attemptId != m_attemptId) {
        return;
    }
    m_pcm.clear();
    m_utterances.clear();
    m_pieces.clear();
    m_inactivityTimer.stop();
    m_deadlineTimer.stop();
    if (QNetworkReply *reply = m_reply) {
        m_reply.clear();
        reply->abort();
    }
}

} // namespace speecher
