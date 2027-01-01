#include "providers/OpenAiRefiner.h"
#include "providers/EndpointRequest.h"
#include "providers/ProviderFailureClassification.h"

#include "core/AppSettings.h"
#include "providers/AstraInlineAudio.h"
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
    connect(&m_stream, &StreamingRefinement::completed, this, &OpenAiRefiner::completed);
    connect(&m_stream, &StreamingRefinement::failed, this, &OpenAiRefiner::failed);
}

QString openAiReasoningEffort(const QString &effort, const QString &model)
{
    const QString requested = effort.isEmpty() ? QStringLiteral("none") : effort;
    if (isAstraModel(model)
        && (requested == QStringLiteral("none") || requested == QStringLiteral("minimal"))) {
        return QStringLiteral("low");
    }
    if (requested == QStringLiteral("none")
        && model.trimmed().startsWith(QStringLiteral("gpt-6.1-sol"), Qt::CaseInsensitive)) {
        return QStringLiteral("low");
    }
    return requested;
}

void OpenAiRefiner::transcribe(const QByteArray &pcm,
                               const QString &language,
                               const QStringList &vocabulary,
                               const QString &apiKey,
                               const QString &endpointBase,
                               const ServiceChoice &choice,
                               const QString &refinementStyle,
                               const RefinementContext &context,
                               bool cleanUp)
{
    const AstraAudioLimit limit = astraAudioLimit(pcm.size());
    if (limit == AstraAudioLimit::Duration) {
        m_stream.cancel();
        emit failed({ProviderFailureKind::Other, QStringLiteral("Astra accepts at most 20 minutes of audio per request.")});
        return;
    }
    if (limit == AstraAudioLimit::InlineSize) {
        m_stream.cancel();
        emit failed({ProviderFailureKind::Other, QStringLiteral("Astra accepts at most 50 MiB of inline audio per request.")});
        return;
    }

    QJsonArray content{
        textInput(audioTranscriptionUserMessage(language, vocabulary, context)),
        QJsonObject{{QStringLiteral("type"), QStringLiteral("input_audio")},
                    {QStringLiteral("audio_url"), astraAudioUrl(pcm)}},
    };
    if (cleanUp && context.hasScreenshot()) {
        content.append(screenshotInput(context));
    }
    QNetworkRequest request = endpointRequest(QUrl(endpointBase + QStringLiteral("/responses")));
    request.setHeader(QNetworkRequest::ContentTypeHeader, QStringLiteral("application/json"));
    request.setRawHeader("Authorization", "Bearer " + apiKey.toUtf8());

    const QJsonObject user{{QStringLiteral("role"), QStringLiteral("user")}, {QStringLiteral("content"), content}};
    const QJsonObject body{
        {QStringLiteral("model"), choice.model},
        {QStringLiteral("reasoning"),
         QJsonObject{{QStringLiteral("effort"), openAiReasoningEffort(choice.effort, choice.model)}}},
        {QStringLiteral("instructions"), audioTranscriptionSystemPrompt(refinementStyle, context, cleanUp)},
        {QStringLiteral("stream"), true},
        {QStringLiteral("store"), false},
        {QStringLiteral("input"), QJsonArray{user}},
    };
    // The public API bills its priority tier at a higher rate: only an
    // explicit Fast asks for it.
    const QString tier = choice.speed == QStringLiteral("fast") ? QStringLiteral("priority") : QString();
    m_stream.start([request, body, tier](bool fast)
                       -> std::optional<StreamingRefinement::Request> {
        if (fast) {
            QJsonObject fastBody = body;
            fastBody.insert(QStringLiteral("service_tier"), tier);
            return StreamingRefinement::Request{request, QJsonDocument(fastBody).toJson(QJsonDocument::Compact)};
        }
        return StreamingRefinement::Request{request, QJsonDocument(body).toJson(QJsonDocument::Compact)};
    }, tier, StreamingRefinement::Input::Audio);
}

void OpenAiRefiner::cancel()
{
    m_stream.cancel();
}

} // namespace speecher
