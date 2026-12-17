#include "providers/ChatCompletionsRefiner.h"
#include "providers/EndpointRequest.h"
#include "providers/ProviderFailureClassification.h"

#include "core/EndpointUrl.h"
#include "core/VocabularyLimit.h"
#include "providers/ScreenCorrections.h"
#include "providers/TranscriptRefinementPrompt.h"

#include <QDebug>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkRequest>
#include <QUrl>

namespace speecher {
namespace {

constexpr int maxRawErrorChars = 300;

// Servers disagree on the error shape: OpenAI and llama-server nest an
// object under "error", Ollama's native API and some proxies use a string,
// older vLLM puts "message" at the top level, and FastAPI validation errors
// carry a "detail" array. The raw body is the last resort because it names
// the rejected field more often than a transport error does.
QString chatCompletionsErrorMessage(const QByteArray &payload, const QString &fallback)
{
    const QJsonObject object = QJsonDocument::fromJson(payload).object();
    const QJsonValue error = object.value(QStringLiteral("error"));
    const QString message = error.isObject()
        ? error.toObject().value(QStringLiteral("message")).toString()
        : error.isString() ? error.toString() : object.value(QStringLiteral("message")).toString();
    if (!message.isEmpty()) {
        return message;
    }
    const QString raw = QString::fromUtf8(payload).trimmed();
    return raw.isEmpty() ? fallback : raw.left(maxRawErrorChars);
}

StreamingRefinement::Event chatCompletionsEvent(const QByteArray &, const QByteArray &data)
{
    using Event = StreamingRefinement::Event;
    if (data == "[DONE]") return {Event::Complete, {}};
    const QJsonObject object = QJsonDocument::fromJson(data).object();
    if (object.contains(QStringLiteral("error"))) {
        return {Event::Failed, chatCompletionsErrorMessage(data, QStringLiteral("stream error")),
                streamedErrorKind(object.value(QStringLiteral("error")).toObject())};
    }
    const QJsonObject choice = object.value(QStringLiteral("choices")).toArray().at(0).toObject();
    // Anything but a natural stop cut the text short.
    const QString finishReason = choice.value(QStringLiteral("finish_reason")).toString();
    if (!finishReason.isEmpty() && finishReason != QStringLiteral("stop")) {
        return {Event::Failed, QStringLiteral("the model stopped early: %1").arg(finishReason),
                ProviderFailureKind::InvalidResult};
    }
    const QString content = choice.value(QStringLiteral("delta")).toObject()
                                .value(QStringLiteral("content")).toString();
    if (!content.isEmpty()) return {Event::Delta, content};
    // Role headers, reasoning deltas and the finish chunk: the server is
    // working, and [DONE] follows.
    return {Event::Progress, {}};
}

} // namespace

ChatCompletionsRefiner::ChatCompletionsRefiner(const QString &label,
                                               Audience audience,
                                               QObject *parent,
                                               int requestTimeoutMs,
                                               int absoluteDeadlineMs)
    : QObject(parent)
    , m_audience(audience)
    , m_stream(label, chatCompletionsEvent, chatCompletionsErrorMessage,
               requestTimeoutMs, absoluteDeadlineMs, this)
{
    connect(&m_stream, &StreamingRefinement::delta, this, [this](const QString &text) {
        m_streamedOutput = true;
        emit delta(text);
    });
    connect(&m_stream, &StreamingRefinement::completed, this, &ChatCompletionsRefiner::completed);
    connect(&m_stream, &StreamingRefinement::failed, this, [this](const ProviderFailure &failure) {
        if (!m_streamedOutput && (failure.httpStatus == 400 || failure.httpStatus == 422)) {
            const bool rejectsEffort = m_sentEffort && failure.message.contains(QStringLiteral("reasoning_effort"));
            const bool rejectsTemplate = m_sentTemplate && (failure.message.contains(QStringLiteral("chat_template_kwargs"))
                || failure.message.contains(QStringLiteral("enable_thinking")));
            if (rejectsEffort || rejectsTemplate) {
                if (rejectsEffort) m_rejectsEffort.insert(m_serverModelEffort);
                if (rejectsTemplate) m_rejectsTemplate.insert(m_serverModel);
                qInfo().noquote() << "chat completions server rejected a reasoning field:" << failure.message;
                post();
                return;
            }
        }
        emit failed(selfHostedFailure(failure));
    });
}

void ChatCompletionsRefiner::refine(const QString &rawTranscript,
                                    const QStringList &vocabulary,
                                    const QString &apiKey,
                                    const QString &endpointBase,
                                    const QString &model,
                                    const QString &effort,
                                    const QString &refinementStyle,
                                    const RefinementContext &context)
{
    const bool screenLearning = !context.learningFrames.isEmpty();
    const bool smallModel = !screenLearning && m_audience == Audience::SmallLocalModel;
    const QString systemPrompt = screenLearning ? screenCorrectionSystemPrompt()
        : smallModel ? compactRefinementSystemPrompt(refinementStyle, context)
                     : refinementSystemPrompt(refinementStyle, context);
    // A long list swamps a small model the way the full prompt does, so it
    // gets no more terms than the speech service.
    const QStringList sentVocabulary = smallModel ? VocabularyLimit::limited(vocabulary) : vocabulary;
    const QString reasoningEffort = effort.isEmpty() ? QStringLiteral("none") : effort;
    const QString base = withoutTrailingSlashes(endpointBase);
    const auto buildRequest = [=](bool withEffort, bool withTemplate) -> StreamingRefinement::Request {
        QNetworkRequest request = endpointRequest(QUrl(base + QStringLiteral("/chat/completions")));
        request.setHeader(QNetworkRequest::ContentTypeHeader, QStringLiteral("application/json"));
        if (!apiKey.isEmpty()) {
            request.setRawHeader("Authorization", "Bearer " + apiKey.toUtf8());
        }
        const QJsonValue content = screenLearning
            ? QJsonValue(screenCorrectionContent(rawTranscript, vocabulary, context.learningFrames,
                                                 ScreenImageFormat::ChatCompletions))
            : QJsonValue(transcriptRefinementUserMessage(rawTranscript, sentVocabulary, context));
        QJsonObject body{
            {QStringLiteral("model"), model},
            {QStringLiteral("stream"), true},
            {QStringLiteral("messages"), QJsonArray{
                QJsonObject{{QStringLiteral("role"), QStringLiteral("system")},
                            {QStringLiteral("content"), systemPrompt}},
                QJsonObject{{QStringLiteral("role"), QStringLiteral("user")},
                            {QStringLiteral("content"), content}},
            }},
        };
        if (smallModel) {
            body.insert(QStringLiteral("temperature"), 0);
        }
        // reasoning_effort covers Ollama, vLLM, LocalAI and KoboldCpp. The
        // template flag covers llama-server and templates that ignore it.
        if (withEffort) {
            body.insert(QStringLiteral("reasoning_effort"), reasoningEffort);
        }
        if (withTemplate) {
            body.insert(QStringLiteral("chat_template_kwargs"),
                        QJsonObject{{QStringLiteral("enable_thinking"), reasoningEffort != QStringLiteral("none")}});
        }
        return {request, QJsonDocument(body).toJson(QJsonDocument::Compact)};
    };
    if (screenLearning) {
        m_buildRequest = {};
        m_sentEffort = false;
        m_sentTemplate = false;
        m_stream.start([buildRequest](bool) { return buildRequest(false, false); },
                       {}, StreamingRefinement::Input::ScreenLearning);
        return;
    }
    m_serverModel = base + QLatin1Char('\n') + model;
    m_serverModelEffort = m_serverModel + QLatin1Char('\n') + reasoningEffort;
    m_buildRequest = buildRequest;
    post();
}

void ChatCompletionsRefiner::post()
{
    m_sentEffort = !m_rejectsEffort.contains(m_serverModelEffort);
    m_sentTemplate = !m_rejectsTemplate.contains(m_serverModel);
    m_streamedOutput = false;
    m_stream.start([build = m_buildRequest, withEffort = m_sentEffort, withTemplate = m_sentTemplate](bool) {
        return build(withEffort, withTemplate);
    }, QString());
}

void ChatCompletionsRefiner::cancel()
{
    m_stream.cancel();
}

} // namespace speecher
