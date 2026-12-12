#include "providers/OpenAiRefiner.h"
#include "providers/EndpointRequest.h"
#include "providers/ProviderFailureClassification.h"

#include "core/AppSettings.h"
#include "providers/OpenAiAuthProvider.h"
#include "providers/PcmWav.h"
#include "providers/SpeechAudio.h"
#include "providers/TranscriptRefinementPrompt.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkRequest>

namespace speecher {

namespace {

QString openAiErrorMessage(const QByteArray &payload, const QString &fallback)
{
    const QJsonObject object = QJsonDocument::fromJson(payload).object();
    const auto nested = object.value(QStringLiteral("error"));
    const QJsonObject error = nested.isObject() ? nested.toObject() : object;
    QString message = error.value(QStringLiteral("message")).toString();
    if (error.value(QStringLiteral("param")).toString() == QStringLiteral("service_tier")) {
        message.prepend(QStringLiteral("service_tier: "));
    }
    const QString code = error.value(QStringLiteral("code")).toString();
    if (message.isEmpty()) {
        return fallback;
    }
    return code.isEmpty() ? message : QStringLiteral("%1: %2").arg(code, message);
}

StreamingRefinement::Event openAiEvent(const QByteArray &name, const QByteArray &data)
{
    using Event = StreamingRefinement::Event;
    const QJsonObject object = QJsonDocument::fromJson(data).object();
    const bool terminalFailure = name == "response.failed" || name == "response.incomplete";
    if (name == "error" || terminalFailure) {
        const QJsonObject response = object.value(QStringLiteral("response")).toObject();
        const QString reason = response.value(QStringLiteral("incomplete_details")).toObject()
                                   .value(QStringLiteral("reason")).toString();
        const QString fallback = reason.isEmpty()
            ? QStringLiteral("ChatGPT refinement error: %1").arg(QString::fromLatin1(name)) : reason;
        const QJsonObject source = terminalFailure ? response : object;
        const QJsonValue error = source.value(QStringLiteral("error"));
        // An incomplete response hit a token limit or a filter: the text is cut short.
        const ProviderFailureKind kind = name == "response.incomplete"
            ? ProviderFailureKind::InvalidResult
            : streamedErrorKind(error.isObject() ? error.toObject() : source);
        return {terminalFailure ? Event::Failed : Event::Rejected,
                openAiErrorMessage(terminalFailure ? QJsonDocument(response).toJson() : data, fallback), kind};
    }
    if (name == "response.output_text.delta") {
        return {Event::Delta, object.value(QStringLiteral("delta")).toString()};
    }
    if (name == "response.completed") return {Event::Complete, {}};
    if (name.startsWith("response.")) return {Event::Progress, {}};
    return {};
}

QJsonObject textInput(const QString &text)
{
    return {{QStringLiteral("type"), QStringLiteral("input_text")}, {QStringLiteral("text"), text}};
}

QJsonObject screenshotInput(const RefinementContext &context)
{
    const QString url = QStringLiteral("data:%1;base64,%2")
        .arg(context.screenshotMediaType, QString::fromLatin1(context.screenshotData.toBase64()));
    return {{QStringLiteral("type"), QStringLiteral("input_image")},
            {QStringLiteral("image_url"), url},
            {QStringLiteral("detail"), QStringLiteral("low")}};
}

} // namespace

OpenAiRefiner::OpenAiRefiner(QObject *parent,
                             int requestTimeoutMs,
                             int absoluteDeadlineMs)
    : QObject(parent)
    , m_stream(QStringLiteral("ChatGPT"), openAiEvent, openAiErrorMessage,
               requestTimeoutMs, absoluteDeadlineMs, this)
{
    connect(&m_stream, &StreamingRefinement::delta, this, &OpenAiRefiner::delta);
    connect(&m_stream, &StreamingRefinement::completed, this, &OpenAiRefiner::completed);
    connect(&m_stream, &StreamingRefinement::failed, this, &OpenAiRefiner::failed);
}

QString openAiReasoningEffort(const QString &effort, const QString &model)
{
    const QString requested = effort.isEmpty() ? QStringLiteral("none") : effort;
    if (isAstraSpeechModel(model)
        && (requested == QStringLiteral("none") || requested == QStringLiteral("minimal"))) {
        return QStringLiteral("low");
    }
    if (requested == QStringLiteral("none")
        && model.trimmed().startsWith(QStringLiteral("gpt-6.1-sol"), Qt::CaseInsensitive)) {
        return QStringLiteral("low");
    }
    return requested;
}

bool isPublicOpenAiApi(const QUrl &endpoint)
{
    return endpoint.host().compare(QStringLiteral("api.openai.com"), Qt::CaseInsensitive) == 0;
}

void OpenAiRefiner::refine(const QString &rawTranscript,
                           const QStringList &vocabulary,
                           const QString &bearerToken,
                           const QString &organization,
                           const QString &project,
                           const QString &endpointBase,
                           const QString &accountId,
                           const QString &model,
                           const QString &effort,
                           const QString &speed,
                           const QString &refinementStyle,
                           const RefinementContext &context)
{
    const QString effectiveSpeed = effectiveOpenAiSpeed(speed, model);
    const QString serviceTier = effectiveSpeed == QStringLiteral("ultrafast") ? QStringLiteral("ultrafast")
        : effectiveSpeed == QStringLiteral("fast")                            ? QStringLiteral("priority")
                                                                              : QString();
    const OpenAiAuth auth{.ok = true, .bearerToken = bearerToken, .organization = organization, .project = project,
                          .endpointBase = endpointBase, .accountId = accountId};
    const QString userMessage = transcriptRefinementUserMessage(rawTranscript, vocabulary, context);
    QJsonValue content = userMessage;
    if (context.hasScreenshot() && !context.editSelection) {
        content = QJsonArray{textInput(userMessage), screenshotInput(context)};
    }
    startResponses(auth, model, effort, refinementSystemPrompt(refinementStyle, context), content, serviceTier);
}

void OpenAiRefiner::transcribe(const QByteArray &pcm,
                               const QString &language,
                               const QStringList &vocabulary,
                               const OpenAiAuth &auth,
                               const ServiceChoice &choice,
                               const QString &refinementStyle,
                               const RefinementContext &context,
                               bool cleanUp)
{
    constexpr qsizetype maxPcmBytes = 20 * 60 * kSpeechBytesPerSecond;
    if (pcm.size() > maxPcmBytes) {
        m_stream.cancel();
        emit failed({ProviderFailureKind::Other, QStringLiteral("Astra accepts at most 20 minutes of audio per request.")});
        return;
    }
    const QString audioPrefix = QStringLiteral("data:audio/wav;base64,");
    constexpr qsizetype wavHeaderBytes = 44;
    constexpr qsizetype maxInlineBytes = 50 * 1024 * 1024;
    // Padded Base64 uses four bytes for each group of up to three WAV bytes.
    const qsizetype base64Bytes = 4 * ((pcm.size() + wavHeaderBytes + 2) / 3);
    if (audioPrefix.size() + base64Bytes > maxInlineBytes) {
        m_stream.cancel();
        emit failed({ProviderFailureKind::Other, QStringLiteral("Astra accepts at most 50 MiB of inline audio per request.")});
        return;
    }

    const QString audioUrl = audioPrefix + QString::fromLatin1(wavFromPcm16Mono(pcm, kSpeechSampleRateHz).toBase64());
    QJsonArray content{
        textInput(audioTranscriptionUserMessage(language, vocabulary, context)),
        QJsonObject{{QStringLiteral("type"), QStringLiteral("input_audio")},
                    {QStringLiteral("audio_url"), audioUrl}},
    };
    if (cleanUp && context.hasScreenshot()) {
        content.append(screenshotInput(context));
    }
    // Audio requests opt into the public API's priority tier with explicit Fast.
    const QString tier = choice.speed == QStringLiteral("fast") ? QStringLiteral("priority") : QString();
    startResponses(auth, choice.model, choice.effort, audioTranscriptionSystemPrompt(refinementStyle, context, cleanUp),
                   content, tier, StreamingRefinement::Input::Audio);
}

void OpenAiRefiner::startResponses(const OpenAiAuth &auth,
                                   const QString &model,
                                   const QString &effort,
                                   const QString &instructions,
                                   const QJsonValue &content,
                                   const QString &serviceTier,
                                   StreamingRefinement::Input input)
{
    QUrl endpoint(auth.endpointBase.isEmpty() ? QStringLiteral("https://api.openai.com/v1") : auth.endpointBase);
    QString path = endpoint.path();
    if (path.endsWith(u'/')) path.chop(1);
    endpoint.setPath(path + QStringLiteral("/responses"));

    QNetworkRequest request = endpointRequest(endpoint);
    request.setHeader(QNetworkRequest::ContentTypeHeader, QStringLiteral("application/json"));
    request.setRawHeader("Authorization", "Bearer " + auth.bearerToken.toUtf8());
    if (!auth.organization.isEmpty()) {
        request.setRawHeader("OpenAI-Organization", auth.organization.toUtf8());
    }
    if (!auth.project.isEmpty()) {
        request.setRawHeader("OpenAI-Project", auth.project.toUtf8());
    }
    if (!auth.accountId.isEmpty()) {
        request.setRawHeader("ChatGPT-Account-ID", auth.accountId.toUtf8());
    }

    const QJsonObject user{{QStringLiteral("role"), QStringLiteral("user")}, {QStringLiteral("content"), content}};
    const QJsonObject body{
        {QStringLiteral("model"), model},
        {QStringLiteral("reasoning"), QJsonObject{{QStringLiteral("effort"), openAiReasoningEffort(effort, model)}}},
        {QStringLiteral("instructions"), instructions},
        {QStringLiteral("stream"), true},
        {QStringLiteral("store"), false},
        {QStringLiteral("input"), QJsonArray{user}},
    };
    // The public API bills faster tiers at a higher rate. Only explicit audio opt-in asks for one.
    const bool standardOnly = input == StreamingRefinement::Input::Text && isPublicOpenAiApi(endpoint);
    const QString tier = standardOnly ? QString() : serviceTier;
    m_stream.start([request, body, tier](bool fast)
                       -> std::optional<StreamingRefinement::Request> {
        if (fast) {
            QJsonObject fastBody = body;
            fastBody.insert(QStringLiteral("service_tier"), tier);
            return StreamingRefinement::Request{request, QJsonDocument(fastBody).toJson(QJsonDocument::Compact)};
        }
        return StreamingRefinement::Request{request, QJsonDocument(body).toJson(QJsonDocument::Compact)};
    }, tier, input);
}

void OpenAiRefiner::cancel()
{
    m_stream.cancel();
}

} // namespace speecher
