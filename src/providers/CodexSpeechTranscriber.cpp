#include "providers/CodexSpeechTranscriber.h"

#include "providers/CodexDictationClient.h"
#include "providers/OpenAiAuthProvider.h"
#include "providers/PcmWav.h"

#include <QHttpMultiPart>
#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QTimer>

#include <memory>

namespace speecher {
namespace {

constexpr int sampleRateHz = 16000;
// The batch endpoint transcribes only the first ~86 s of a recording and
// returns the prefix as a normal success (docs/research/0004). Past that, a
// re-transcription would silently delete the tail, so the streamed transcript
// stays; 80 s keeps a margin under the observed cutoff.
constexpr qint64 maxRetranscribeBytes = qint64(80) * sampleRateHz * 2;

QString dictationEndpoint()
{
    const QString override = qEnvironmentVariable("SPEECHER_CODEX_DICTATION_URL");
    return override.isEmpty()
        ? QStringLiteral("wss://chatgpt.com/backend-api/dictation/stream")
        : override;
}

QString transcribeEndpoint()
{
    const QString override = qEnvironmentVariable("SPEECHER_CODEX_TRANSCRIBE_URL");
    return override.isEmpty() ? QStringLiteral("https://chatgpt.com/backend-api/transcribe")
                              : override;
}

std::optional<ProviderFailure> prepareCodex(const AccountSettings &accounts, QString *accessToken)
{
    const OpenAiAuth auth = OpenAiAuthProvider::forChatGptSignIn(accounts).resolve();
    *accessToken = auth.ok ? auth.bearerToken : QString();
    if (auth.ok) {
        return std::nullopt;
    }
    // A CLI Proxy API account's error says which account, and Speecher's own
    // says to sign in on Models; the Codex CLI's needs saying where to sign in.
    const QString message = accounts.chatGptSignIn == ChatGptSignIn::CodexCli
        ? auth.status + QStringLiteral(". ") + OpenAiAuthProvider::signInMessage(ChatGptSignIn::CodexCli)
        : auth.status;
    return ProviderFailure{auth.kind, message, auth.httpStatus};
}

} // namespace

CodexSpeechTranscriber::CodexSpeechTranscriber(QObject *parent)
    : SpeechTranscriber(parent)
{
}

bool CodexSpeechTranscriber::requiresRefresh(const SpeechSettings &, const AccountSettings &accounts) const
{
    return OpenAiAuthProvider::forChatGptSignIn(accounts).codexOauthExpiredAsLastRead();
}

std::optional<PreparationJob> CodexSpeechTranscriber::createPrepareJob(
    const SpeechSettings &settings, const AccountSettings &accounts)
{
    auto accessToken = std::make_shared<QString>();
    PreparationJob job;
    job.showRefreshIndicator = requiresRefresh(settings, accounts);
    job.run = [accounts, accessToken] { return prepareCodex(accounts, accessToken.get()); };
    job.apply = [this, accessToken](const std::optional<ProviderFailure> &failure) {
        m_accessToken = failure ? QString() : *accessToken;
    };
    return job;
}

std::optional<ProviderFailure> CodexSpeechTranscriber::prepare(const SpeechSettings &,
                                                               const AccountSettings &accounts)
{
    return prepareCodex(accounts, &m_accessToken);
}

void CodexSpeechTranscriber::startAttempt(quint64 attemptId,
                                          const SpeechSettings &settings,
                                          const SpeechAttemptOptions &)
{
    if (m_client) {
        m_client->cancel();
        m_client->deleteLater();
    }
    if (QNetworkReply *reply = m_retranscribeReply) {
        m_retranscribeReply.clear();
        reply->abort();
    }
    m_finalRetranscribe = settings.codexFinalRetranscribe;
    m_bufferedPcm.clear();
    m_streamedFinalChars = 0;
    m_inputFinished = false;
    m_pieces = {};
    m_attemptId = attemptId;
    m_client = new CodexDictationClient(this);
    CodexDictationClient *client = m_client;
    connect(client, &CodexDictationClient::connected, this, [this, client, attemptId] {
        if (m_client == client && m_attemptId == attemptId) {
            emit attemptConnected(attemptId);
        }
    });
    connect(client, &CodexDictationClient::partialTranscript,
            this, [this, client, attemptId](const QString &text) {
                if (m_client == client && m_attemptId == attemptId) {
                    emit partialTranscript(attemptId, text);
                }
            });
    connect(client, &CodexDictationClient::finalTranscript,
            this, [this, client, attemptId](const QString &text) {
                if (m_client == client && m_attemptId == attemptId) {
                    m_streamedFinalChars += text.size();
                    emit finalTranscript(attemptId, text);
                }
            });
    connect(client, &CodexDictationClient::completed,
            this, [this, client, attemptId] {
                if (m_client != client || m_attemptId != attemptId) {
                    return;
                }
                // A session the service ended mid-dictation completes at once:
                // the next attempt must start while the microphone still runs.
                if (m_finalRetranscribe && m_inputFinished && !m_bufferedPcm.isEmpty()) {
                    startFinalRetranscribe(attemptId);
                } else {
                    m_bufferedPcm.clear();
                    emit attemptCompleted(attemptId);
                }
            });
    connect(client, &CodexDictationClient::failed,
            this, [this, client, attemptId](const QString &message,
                                            bool retryable,
                                            SpeechPhase phase,
                                            ProviderFailureKind kind) {
                if (m_client == client && m_attemptId == attemptId) {
                    emit failed({attemptId, message, retryable, phase, kind});
                }
            });
    client->start(QUrl(dictationEndpoint()), m_accessToken, sampleRateHz, settings.language);
}

void CodexSpeechTranscriber::sendAudio(quint64 attemptId, const QByteArray &pcm)
{
    if (m_client && attemptId == m_attemptId) {
        if (m_finalRetranscribe) {
            m_bufferedPcm.append(pcm);
            // An attempt too long to re-transcribe keeps no audio for it.
            if (m_bufferedPcm.size() > maxRetranscribeBytes) {
                qInfo("Codex final retranscribe skipped: the recording is longer than "
                      "the batch endpoint transcribes; keeping the streamed transcript");
                m_finalRetranscribe = false;
                m_bufferedPcm.clear();
            }
        }
        // The service reads an utterance slower than a file streams in, and
        // drops all of its text once it lags too far behind: a long run goes
        // as utterances cut at pauses, which it reads side by side.
        for (QByteArrayView rest(pcm); !rest.isEmpty();) {
            const AudioPieces::Fit fit = m_pieces.fit(rest);
            m_client->sendAudio(rest.first(fit.bytes).toByteArray());
            if (fit.ends) {
                m_client->endUtterance();
            }
            rest = rest.sliced(fit.bytes);
        }
    }
}

qsizetype CodexSpeechTranscriber::answeredBytes() const
{
    return m_client ? m_client->answeredBytes() : 0;
}

void CodexSpeechTranscriber::startFinalRetranscribe(quint64 attemptId)
{
    QNetworkRequest request{QUrl(transcribeEndpoint())};
    request.setRawHeader("Authorization", "Bearer " + m_accessToken.toUtf8());
    request.setHeader(QNetworkRequest::UserAgentHeader,
                      QString::fromLatin1(codexBrowserUserAgent));
    request.setTransferTimeout(10000);

    auto *multiPart = new QHttpMultiPart(QHttpMultiPart::FormDataType);
    QHttpPart filePart;
    filePart.setHeader(QNetworkRequest::ContentTypeHeader, QStringLiteral("audio/wav"));
    filePart.setHeader(QNetworkRequest::ContentDispositionHeader,
                       QStringLiteral("form-data; name=\"file\"; filename=\"dictation.wav\""));
    filePart.setBody(wavFromPcm16Mono(m_bufferedPcm, sampleRateHz));
    m_bufferedPcm.clear();
    multiPart->append(filePart);

    QNetworkReply *reply = m_network.post(request, multiPart);
    multiPart->setParent(reply);
    m_retranscribeReply = reply;
    // The transfer timeout only fires on inactivity; a response that trickles
    // in without finishing would stall dictation. This deadline aborts the
    // reply with m_retranscribeReply still set, which the finished handler
    // treats as a failure and falls back to the streamed transcript.
    QTimer::singleShot(15000, reply, [reply] { reply->abort(); });
    connect(reply, &QNetworkReply::finished, this, [this, reply, attemptId] {
        reply->deleteLater();
        // A cleared pointer means the attempt was cancelled or superseded and
        // this reply was aborted deliberately; a timeout leaves it in place.
        if (m_attemptId != attemptId || m_retranscribeReply != reply) {
            return;
        }
        m_retranscribeReply.clear();
        // The streamed finals are already committed; a failed accuracy pass
        // falls back to them instead of failing the dictation.
        if (reply->error() != QNetworkReply::NoError) {
            qWarning("Codex final retranscribe failed, keeping the streamed transcript: %s",
                     qPrintable(reply->errorString()));
        } else {
            const QString text = QJsonDocument::fromJson(reply->readAll())
                                     .object().value(QStringLiteral("text")).toString().trimmed();
            // The batch endpoint transcribes only the first ~90 s of a long
            // recording and returns the truncated text as a success. A batch
            // transcript far shorter than the streamed finals means text was
            // dropped, not re-decoded; keep the streamed transcript then.
            const bool truncated = text.size() * 10 < m_streamedFinalChars * 6;
            if (truncated) {
                qWarning("Codex final retranscribe looks truncated (%lld of %lld streamed chars), "
                         "keeping the streamed transcript",
                         static_cast<long long>(text.size()),
                         static_cast<long long>(m_streamedFinalChars));
            } else if (!text.isEmpty()) {
                emit attemptTranscript(attemptId, text);
            }
        }
        emit attemptCompleted(attemptId);
    });
}

void CodexSpeechTranscriber::finishInput(quint64 attemptId)
{
    if (m_client && attemptId == m_attemptId) {
        m_inputFinished = true;
        m_client->stop();
    }
}

void CodexSpeechTranscriber::endUtterance(quint64 attemptId)
{
    if (m_client && attemptId == m_attemptId) {
        m_pieces = {};
        m_client->endUtterance();
    }
}

void CodexSpeechTranscriber::cancelAttempt(quint64 attemptId)
{
    if (attemptId != m_attemptId) {
        return;
    }
    // Retired audio must not wait in memory for the next attempt.
    m_bufferedPcm.clear();
    if (m_client) {
        m_client->cancel();
    }
    if (QNetworkReply *reply = m_retranscribeReply) {
        m_retranscribeReply.clear();
        reply->abort();
    }
}

} // namespace speecher
