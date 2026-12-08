#include "providers/EndpointSpeechTranscriber.h"
#include "providers/EndpointRequest.h"

#include "core/VocabularyLimit.h"
#include "core/settings/SpokenLanguages.h"
#include "providers/PcmWav.h"

#include <QHttpMultiPart>
#include <QJsonDocument>
#include <QJsonObject>

namespace speecher {
namespace {

constexpr int sampleRateHz = 16000;

QHttpPart formField(const QString &name, const QByteArray &value)
{
    QHttpPart part;
    part.setHeader(QNetworkRequest::ContentDispositionHeader,
                   QStringLiteral("form-data; name=\"%1\"").arg(name));
    part.setBody(value);
    return part;
}

} // namespace

SpeechEndpointUpload speechEndpointUpload(const ServerSettings &server,
                                          const QString &model,
                                          const QByteArray &pcm16kMono,
                                          const QString &prompt,
                                          const QString &spokenLanguage)
{
    QNetworkRequest request = endpointRequest(QUrl(server.baseUrl + server.path));
    if (!server.apiKey.isEmpty()) {
        request.setRawHeader("Authorization", "Bearer " + server.apiKey.toUtf8());
    }
    auto *parts = new QHttpMultiPart(QHttpMultiPart::FormDataType);
    QHttpPart file;
    file.setHeader(QNetworkRequest::ContentTypeHeader, QStringLiteral("audio/wav"));
    file.setHeader(QNetworkRequest::ContentDispositionHeader,
                   QStringLiteral("form-data; name=\"file\"; filename=\"dictation.wav\""));
    file.setBody(wavFromPcm16Mono(pcm16kMono, sampleRateHz));
    parts->append(file);
    if (!model.isEmpty()) {
        parts->append(formField(QStringLiteral("model"), model.toUtf8()));
    }
    parts->append(formField(QStringLiteral("response_format"), "json"));
    if (const QString language = requestedSpokenLanguage(spokenLanguage); !language.isEmpty()) {
        parts->append(formField(QStringLiteral("language"), language.toUtf8()));
    }
    if (!prompt.isEmpty()) {
        parts->append(formField(QStringLiteral("prompt"), prompt.toUtf8()));
    }
    // Servers that stream answer with text/event-stream; the rest ignore it.
    parts->append(formField(QStringLiteral("stream"), "true"));
    return {request, parts};
}

EndpointSpeechTranscriber::EndpointSpeechTranscriber(QObject *parent, int inactivityTimeoutMs, int deadlineMs)
    : UploadSpeechTranscriber(QStringLiteral("Speech endpoint"), parent, inactivityTimeoutMs, deadlineMs)
{
}

std::optional<ProviderFailure> EndpointSpeechTranscriber::prepare(const SpeechSettings &settings,
                                                                  const AccountSettings &)
{
    if (settings.server.baseUrl.isEmpty()) {
        return ProviderFailure{ProviderFailureKind::Unavailable,
                               QStringLiteral("Set the speech endpoint's server URL in Settings.")};
    }
    return std::nullopt;
}

void EndpointSpeechTranscriber::readSettings(const SpeechSettings &settings)
{
    m_server = settings.server;
    m_model = settings.services.choice(providerKey(ProviderId::Endpoint)).model;
    m_spokenLanguage = settings.language;
    // The terms Claude Voice would get, in the same priority order.
    m_vocabularyPrompt = VocabularyLimit::limited(settings.vocabulary).join(QStringLiteral(", "));
}

SpeechUpload EndpointSpeechTranscriber::upload(const QByteArray &pcm, const QString &context) const
{
    // Whisper reads the end of a prompt, so the text before comes last.
    QStringList prompt{m_vocabularyPrompt, context};
    prompt.removeAll(QString());
    const SpeechEndpointUpload upload =
        speechEndpointUpload(m_server, m_model, pcm, prompt.join(QStringLiteral(". ")), m_spokenLanguage);
    return {upload.request, upload.parts, {}};
}

std::optional<QString> EndpointSpeechTranscriber::transcript(const QByteArray &body) const
{
    const QJsonValue value = QJsonDocument::fromJson(body).object().value(QStringLiteral("text"));
    return value.isString() ? std::optional(value.toString()) : std::nullopt;
}

} // namespace speecher
