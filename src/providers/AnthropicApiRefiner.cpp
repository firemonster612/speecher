#include "providers/AnthropicApiRefiner.h"
#include "providers/ClaudeCredentials.h"
#include "providers/EndpointRequest.h"
#include "providers/ProviderFailureClassification.h"

#include "providers/ScreenCorrections.h"
#include "providers/TranscriptRefinementPrompt.h"

#include <QDebug>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkRequest>
#include <QRegularExpression>
#include <QUuid>

namespace speecher {
namespace {

// Thinking and the reply share this budget, and a selection edit replies
// with the whole revised document: 4096 left a long document no room to
// finish, and a reply cut off at max_tokens is unusable.
constexpr int kMaxOutputTokens = 16384;

QString anthropicErrorMessage(const QByteArray &payload, const QString &fallback)
{
    const QJsonObject object = QJsonDocument::fromJson(payload).object();
    const QJsonObject error = object.value(QStringLiteral("error")).toObject();
    const QString message = error.value(QStringLiteral("message")).toString();
    const QString type = error.value(QStringLiteral("type")).toString();
    if (message.isEmpty()) {
        return fallback;
    }
    return type.isEmpty() ? message : QStringLiteral("%1: %2").arg(type, message);
}

// Adaptive thinking starts with the 4.6 models.
bool modelSupportsAdaptiveEffort(const QString &model)
{
    const QString normalized = model.toCaseFolded();
    return normalized.contains(QStringLiteral("opus-5"))
        || normalized.contains(QStringLiteral("sonnet-5"))
        || normalized.contains(QStringLiteral("haiku-5"))
        || normalized.contains(QStringLiteral("sonnet-4-6"))
        || normalized.contains(QStringLiteral("opus-4-8"))
        || normalized.contains(QStringLiteral("opus-4-7"))
        || normalized.contains(QStringLiteral("opus-4-6"));
}

// Opus 4.5 takes an effort of low, medium or high, but rejects adaptive
// thinking.
bool modelTakesEffortWithoutThinking(const QString &model)
{
    return model.toCaseFolded().contains(QStringLiteral("opus-4-5"));
}

// Fast mode is a research preview limited to Opus 5.5, Opus 5 and Opus 4.8
// ("opus-5" also matches "opus-5-5"); sending speed=fast for other models
// would fail every request before the fallback.
bool modelSupportsFastMode(const QString &model)
{
    const QString normalized = model.toCaseFolded();
    return normalized.contains(QStringLiteral("opus-5"))
        || normalized.contains(QStringLiteral("opus-4-8"));
}

bool modelSupportsExtraHighEffort(const QString &model)
{
    const QString normalized = model.toCaseFolded();
    return normalized.contains(QStringLiteral("opus-5"))
        || normalized.contains(QStringLiteral("sonnet-5"))
        || normalized.contains(QStringLiteral("haiku-5"))
        || normalized.contains(QStringLiteral("opus-4-8"))
        || normalized.contains(QStringLiteral("opus-4-7"));
}

QString apiEffortForModel(const QString &model, const QString &effort)
{
    if (modelTakesEffortWithoutThinking(model)
        && (effort == QStringLiteral("xhigh") || effort == QStringLiteral("max"))) {
        return QStringLiteral("high");
    }
    if (effort == QStringLiteral("xhigh") && !modelSupportsExtraHighEffort(model)) {
        return QStringLiteral("max");
    }
    if (effort == QStringLiteral("low") || effort == QStringLiteral("medium")
        || effort == QStringLiteral("high") || effort == QStringLiteral("xhigh")
        || effort == QStringLiteral("max")) {
        return effort;
    }
    return QStringLiteral("high");
}

QByteArray claudeCodeUserAgent()
{
    const QString version = ClaudeCredentials::installedVersion();
    return "claude-cli/" + (version.isEmpty() ? QByteArray("unknown") : version.toUtf8()) + " (external, cli)";
}

// Anthropic takes a plan's token only when the first system block is exactly
// this line. With anything added to it every request fails with a 429, so the
// instructions go in a second block.
QJsonArray claudeCodeSystem(const QString &instructions)
{
    return {
        QJsonObject{{QStringLiteral("type"), QStringLiteral("text")},
                    {QStringLiteral("text"), QStringLiteral("You are Claude Code, Anthropic's official CLI for Claude.")}},
        QJsonObject{{QStringLiteral("type"), QStringLiteral("text")}, {QStringLiteral("text"), instructions}},
    };
}

QUrl messagesEndpoint(const QString &endpointBase)
{
    QUrl endpoint(endpointBase.isEmpty() ? QStringLiteral("https://api.anthropic.com/v1") : endpointBase);
    endpoint.setPath(endpoint.path().replace(QRegularExpression(QStringLiteral("/$")), QString()) + QStringLiteral("/messages"));
    return endpoint;
}

QJsonArray userMessages(const QString &rawTranscript,
                        const QStringList &vocabulary,
                        const RefinementContext &context)
{
    QJsonValue content;
    if (!context.learningFrames.isEmpty()) {
        content = screenCorrectionContent(rawTranscript, vocabulary, context.learningFrames,
                                          ScreenImageFormat::AnthropicMessages);
    } else if (context.hasScreenshot() && !context.editSelection) {
        content = QJsonArray{
            QJsonObject{
                {QStringLiteral("type"), QStringLiteral("text")},
                {QStringLiteral("text"), transcriptRefinementUserMessage(rawTranscript, vocabulary, context)},
            },
            QJsonObject{
                {QStringLiteral("type"), QStringLiteral("image")},
                {QStringLiteral("source"),
                 QJsonObject{
                     {QStringLiteral("type"), QStringLiteral("base64")},
                     {QStringLiteral("media_type"), context.screenshotMediaType},
                     {QStringLiteral("data"), QString::fromLatin1(context.screenshotData.toBase64())},
                 }},
            },
        };
    } else {
        content = transcriptRefinementUserMessage(rawTranscript, vocabulary, context);
    }
    return QJsonArray{QJsonObject{
        {QStringLiteral("role"), QStringLiteral("user")},
        {QStringLiteral("content"), content},
    }};
}

StreamingRefinement::Event anthropicEvent(const QString &label, const QByteArray &name, const QByteArray &data)
{
    using Event = StreamingRefinement::Event;
    const QJsonObject object = QJsonDocument::fromJson(data).object();
    const QJsonObject delta = object.value(QStringLiteral("delta")).toObject();
    const QString stopReason = delta.value(QStringLiteral("stop_reason")).toString();
    if (name == "message_delta" && !stopReason.isEmpty()
        && stopReason != QStringLiteral("end_turn") && stopReason != QStringLiteral("stop_sequence")) {
        return {Event::Failed, QStringLiteral("%1 refinement stopped: %2").arg(label, stopReason),
                ProviderFailureKind::InvalidResult};
    }
    if (name == "error" || object.value(QStringLiteral("type")).toString() == QStringLiteral("error")) {
        return {Event::Rejected, anthropicErrorMessage(data, QStringLiteral("%1 refinement error").arg(label)),
                streamedErrorKind(object.value(QStringLiteral("error")).toObject())};
    }
    if (name == "content_block_delta" && delta.value(QStringLiteral("type")).toString() == QStringLiteral("text_delta")) {
        return {Event::Delta, delta.value(QStringLiteral("text")).toString()};
    }
    if (name == "message_stop") return {Event::Complete, {}};
    if (name == "message_start" || name == "content_block_start" || name == "content_block_delta"
        || name == "content_block_stop" || name == "message_delta") {
        return {Event::Progress, {}};
    }
    return {};
}

} // namespace

AnthropicApiRefiner::AnthropicApiRefiner(QObject *parent,
                                         int requestTimeoutMs,
                                         int absoluteDeadlineMs,
                                         const QString &label)
    : QObject(parent)
    , m_stream(label,
               [label](const QByteArray &name, const QByteArray &data) { return anthropicEvent(label, name, data); },
               anthropicErrorMessage, requestTimeoutMs, absoluteDeadlineMs, this)
{
    connect(&m_stream, &StreamingRefinement::delta, this, &AnthropicApiRefiner::delta);
    connect(&m_stream, &StreamingRefinement::completed, this, &AnthropicApiRefiner::completed);
    connect(&m_stream, &StreamingRefinement::failed, this, &AnthropicApiRefiner::failed);
}

void AnthropicApiRefiner::refine(const QString &rawTranscript,
                                 const QStringList &vocabulary,
                                 const QString &bearerToken,
                                 const QString &endpointBase,
                                 const QString &model,
                                 const QString &effort,
                                 bool fastMode,
                                 const QString &refinementStyle,
                                 const RefinementContext &context)
{
    const bool screenLearning = !context.learningFrames.isEmpty();
    const auto buildRequest = [=](bool fast) -> StreamingRefinement::Request {
        const QUrl endpoint = messagesEndpoint(endpointBase);
        QNetworkRequest request = endpointRequest(endpoint);
        request.setHeader(QNetworkRequest::ContentTypeHeader, QStringLiteral("application/json"));
        request.setRawHeader("Authorization", "Bearer " + bearerToken.toUtf8());
        request.setRawHeader("anthropic-version", "2023-06-01");
        request.setRawHeader("anthropic-beta",
                             fast ? "claude-code-20250219,oauth-2025-04-20,fast-mode-2026-02-01"
                                  : "claude-code-20250219,oauth-2025-04-20");
        request.setRawHeader("User-Agent", claudeCodeUserAgent());
        request.setRawHeader("x-app", "cli");
        const QByteArray id = QUuid::createUuid().toByteArray(QUuid::WithoutBraces);
        request.setRawHeader("x-claude-code-session-id", id);
        request.setRawHeader("x-client-request-id", id);

        QJsonObject body;
        body.insert(QStringLiteral("model"), model);
        body.insert(QStringLiteral("max_tokens"), kMaxOutputTokens);
        body.insert(QStringLiteral("stream"), true);
        if (fast) {
            body.insert(QStringLiteral("speed"), QStringLiteral("fast"));
        }
        if (modelSupportsAdaptiveEffort(model)) {
            body.insert(QStringLiteral("thinking"), QJsonObject{
                {QStringLiteral("type"), QStringLiteral("adaptive")},
                {QStringLiteral("display"), QStringLiteral("omitted")},
            });
        }
        if (modelSupportsAdaptiveEffort(model) || modelTakesEffortWithoutThinking(model)) {
            body.insert(QStringLiteral("output_config"), QJsonObject{
                {QStringLiteral("effort"), apiEffortForModel(model, effort)},
            });
        }
        if (!screenLearning) {
            qInfo().noquote() << "anthropic refinement request model=" + model
                              << "effort=" + (body.value(QStringLiteral("output_config")).toObject().value(QStringLiteral("effort")).toString(QStringLiteral("default")))
                              << "endpoint=" + endpoint.toString(QUrl::RemoveUserInfo);
        }
        body.insert(QStringLiteral("system"), claudeCodeSystem(screenLearning ? screenCorrectionSystemPrompt()
                                                                               : refinementSystemPrompt(refinementStyle, context)));
        body.insert(QStringLiteral("messages"),
                    userMessages(rawTranscript, vocabulary, context));
        return {request, QJsonDocument(body).toJson(QJsonDocument::Compact)};
    };
    m_stream.start(buildRequest, fastMode && modelSupportsFastMode(model) ? QStringLiteral("fast") : QString(),
                   screenLearning ? StreamingRefinement::Input::ScreenLearning : StreamingRefinement::Input::Text);
}

void AnthropicApiRefiner::refineWithApiKey(const QString &rawTranscript,
                                           const QStringList &vocabulary,
                                           const QString &apiKey,
                                           const QString &endpointBase,
                                           const QString &model,
                                           const QString &refinementStyle,
                                           const RefinementContext &context)
{
    const bool screenLearning = !context.learningFrames.isEmpty();
    const auto buildRequest = [=](bool) -> StreamingRefinement::Request {
        QNetworkRequest request = endpointRequest(messagesEndpoint(endpointBase));
        request.setHeader(QNetworkRequest::ContentTypeHeader, QStringLiteral("application/json"));
        request.setRawHeader("anthropic-version", "2023-06-01");
        if (!apiKey.isEmpty()) {
            request.setRawHeader("x-api-key", apiKey.toUtf8());
        }
        const QJsonObject body{
            {QStringLiteral("model"), model},
            {QStringLiteral("max_tokens"), kMaxOutputTokens},
            {QStringLiteral("stream"), true},
            {QStringLiteral("system"), screenLearning ? screenCorrectionSystemPrompt()
                                                       : refinementSystemPrompt(refinementStyle, context)},
            {QStringLiteral("messages"), userMessages(rawTranscript, vocabulary, context)},
        };
        return {request, QJsonDocument(body).toJson(QJsonDocument::Compact)};
    };
    m_stream.start(buildRequest, {},
                   screenLearning ? StreamingRefinement::Input::ScreenLearning : StreamingRefinement::Input::Text);
}

void AnthropicApiRefiner::cancel()
{
    m_stream.cancel();
}

} // namespace speecher
