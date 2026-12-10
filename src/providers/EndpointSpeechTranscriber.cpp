#include "providers/EndpointSpeechTranscriber.h"
#include "providers/EndpointRequest.h"

#include "core/VocabularyLimit.h"
#include "core/settings/SpokenLanguages.h"
#include "providers/PcmWav.h"
#include "providers/SpeechAudio.h"
#include "providers/SpeechUploadParts.h"

#include <QHttpMultiPart>
#include <QJsonDocument>
#include <QJsonObject>

namespace speecher {

SpeechEndpointUpload speechEndpointUpload(const ServerSettings &server,
                                          const QString &model,
                                          const QByteArray &pcm16kMono,
                                          const QString &prompt,
                                          const QString &spokenLanguage)
{
    QNetworkRequest request = endpointRequest(QUrl(server.baseUrl + server.path));
    setKeyHeader(request, server.apiKey);
    auto *parts = new QHttpMultiPart(QHttpMultiPart::FormDataType);
    parts->append(wavPart(QStringLiteral("file"), wavFromPcm16Mono(pcm16kMono, kSpeechSampleRateHz)));
    if (!model.isEmpty()) {
        parts->append(formPart(QStringLiteral("model"), model.toUtf8()));
    }
    parts->append(formPart(QStringLiteral("response_format"), "json"));
    if (const QString language = requestedSpokenLanguage(spokenLanguage); !language.isEmpty()) {
        parts->append(formPart(QStringLiteral("language"), language.toUtf8()));
    }
    if (!prompt.isEmpty()) {
        parts->append(formPart(QStringLiteral("prompt"), prompt.toUtf8()));
    }
    // Servers that stream answer with text/event-stream; the rest ignore it.
    parts->append(formPart(QStringLiteral("stream"), "true"));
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
    const SpeechEndpointUpload upload =
        speechEndpointUpload(m_server, m_model, pcm, speechPrompt(m_vocabularyPrompt, context), m_spokenLanguage);
    return {upload.request, upload.parts, {}};
}

std::optional<QString> EndpointSpeechTranscriber::transcript(const QByteArray &body) const
{
    const QJsonValue value = QJsonDocument::fromJson(body).object().value(QStringLiteral("text"));
    return value.isString() ? std::optional(value.toString()) : std::nullopt;
}

} // namespace speecher
