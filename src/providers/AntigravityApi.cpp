#include "providers/AntigravityApi.h"

#include "core/ServiceOrder.h"
#include "core/Target.h"
#include "providers/AntigravityAuth.h"
#include "providers/BlockingHttp.h"

#include <QDateTime>
#include <QEventLoop>
#include <QHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QMutex>
#include <QRegularExpression>
#include <QTimer>
#include <QUuid>

#include <algorithm>

namespace speecher::AntigravityApi {
namespace {

// Google refuses a client it doesn't know, so requests name the release CLI
// Proxy API names when it can't look up a newer one.
constexpr auto userAgent = "antigravity/hub/2.43.1 (aidev_client; os_type=darwin; arch=arm64; cl=1051944599)";
constexpr int requestTimeoutMs = 15000;
constexpr int mostProjectPolls = 30;

QNetworkRequest request(const QString &url, const AntigravityLogin &login)
{
    QNetworkRequest request{QUrl(url)};
    // A sign-in goes to no other address.
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::ManualRedirectPolicy);
    request.setHeader(QNetworkRequest::ContentTypeHeader, QStringLiteral("application/json"));
    request.setHeader(QNetworkRequest::UserAgentHeader, QString::fromLatin1(userAgent));
    request.setRawHeader("Authorization", "Bearer " + login.accessToken.toUtf8());
    return request;
}

QNetworkRequest cloudCodeRequest(const QString &path, const AntigravityLogin &login)
{
    const QString base = qEnvironmentVariable("SPEECHER_CLOUD_CODE_URL", QStringLiteral("https://daily-cloudcode-pa.googleapis.com"));
    QNetworkRequest asked = request(base + QStringLiteral("/v1internal") + path, login);
    if (login.unified) asked.setRawHeader("X-Aicode-Account-Track", login.business ? "business" : "consumer");
    return asked;
}

struct Answer {
    QJsonObject body;
    std::optional<ProviderFailure> failure{};
};

// Posts body, or reads an operation without one.
Answer askCloudCode(const QString &path, const AntigravityLogin &login, const std::optional<QJsonObject> &body)
{
    const QNetworkRequest asked = cloudCodeRequest(path, login);
    const HttpResult reply = blockingRequest([&](QNetworkAccessManager &network) {
        return body ? network.post(asked, QJsonDocument(*body).toJson(QJsonDocument::Compact)) : network.get(asked);
    }, requestTimeoutMs);
    if (!reply.error.isEmpty()) {
        return {{}, classified({reply.kind, QStringLiteral("Google didn't open the Gemini account: %1").arg(reply.error), reply.status})};
    }
    return {QJsonDocument::fromJson(reply.body).object()};
}

// The project an answer names, as an id or an object holding one.
QString projectIn(const QJsonObject &answer)
{
    const QJsonValue project = answer.value(QStringLiteral("cloudaicompanionProject"));
    return projectId((project.isObject() ? project.toObject().value(QStringLiteral("id")) : project).toString());
}

// The plan to make a project under: the one paid for, the current one or the
// default.
QString tierOf(const QJsonObject &account)
{
    for (const char *key : {"paidTier", "currentTier"}) {
        const QString id = account.value(QLatin1String(key)).toObject().value(QStringLiteral("id")).toString();
        if (!id.isEmpty()) return id;
    }
    for (const QJsonValue &tier : account.value(QStringLiteral("allowedTiers")).toArray()) {
        if (tier.toObject().value(QStringLiteral("isDefault")).toBool()) {
            return tier.toObject().value(QStringLiteral("id")).toString();
        }
    }
    return {};
}

QStringList strings(const QJsonValue &list)
{
    return list.toVariant().toStringList();
}

QString newId()
{
    return QUuid::createUuid().toString(QUuid::WithoutBraces);
}

// The conversation's 64-bit FNV-1a hash as a signed number, as Antigravity
// numbers a session.
QString sessionId(const QString &conversation)
{
    quint64 hash = 0xcbf29ce484222325;
    for (const char byte : conversation.toUtf8()) {
        hash = (hash ^ quint8(byte)) * 0x100000001b3;
    }
    return QString::number(qint64(hash));
}

QJsonObject inlineData(const QString &mimeType, const QByteArray &bytes)
{
    return {{QStringLiteral("inlineData"), QJsonObject{{QStringLiteral("mimeType"), mimeType},
                                                       {QStringLiteral("data"), QString::fromLatin1(bytes.toBase64())}}}};
}

// The body that has a model answer message, and the recording in wav if any,
// as instructions say.
QByteArray modelTurn(const AntigravityLogin &login, const GeminiModelRequest &model, const QString &instructions,
                     const QString &message, const RefinementContext &context, const QByteArray &wav)
{
    const bool claude = model.id.contains(QStringLiteral("claude"));
    const QString conversation = newId();
    const QString trajectory = newId();
    const auto flag = [](bool on) { return on ? QStringLiteral("true") : QStringLiteral("false"); };
    QJsonArray parts{QJsonObject{{QStringLiteral("text"), message}}};
    if (!wav.isEmpty()) parts.append(inlineData(QStringLiteral("audio/wav"), wav));
    if (sendsScreenshot(context)) parts.append(inlineData(context.screenshotMediaType, context.screenshotData));
    QJsonObject turn{
        {QStringLiteral("contents"), QJsonArray{QJsonObject{{QStringLiteral("role"), QStringLiteral("user")},
                                                            {QStringLiteral("parts"), parts}}}},
        {QStringLiteral("systemInstruction"), QJsonObject{
            {QStringLiteral("role"), QStringLiteral("user")},
            {QStringLiteral("parts"), QJsonArray{QJsonObject{{QStringLiteral("text"), instructions}}}}}},
        {QStringLiteral("labels"), QJsonObject{
            {QStringLiteral("cascade_id"), conversation},
            {QStringLiteral("last_step_index"), QStringLiteral("0")},
            {QStringLiteral("request_id"), trajectory + QStringLiteral("-0")},
            {QStringLiteral("root_cascade_id"), conversation},
            {QStringLiteral("trajectory_id"), trajectory},
            {QStringLiteral("used_claude"), flag(claude)},
            {QStringLiteral("used_claude_conservative"), flag(claude)},
            {QStringLiteral("used_non_gemini_model"), flag(!model.id.contains(QStringLiteral("gemini")))}}},
        {QStringLiteral("sessionId"), sessionId(conversation)},
    };
    if (!model.thinkingLevel.isEmpty()) {
        turn.insert(QStringLiteral("generationConfig"),
                    QJsonObject{{QStringLiteral("thinkingConfig"),
                                 QJsonObject{{QStringLiteral("thinkingLevel"), model.thinkingLevel}}}});
    }
    if (claude) {
        turn.insert(QStringLiteral("toolConfig"), QJsonObject{{QStringLiteral("functionCallingConfig"),
                                                               QJsonObject{{QStringLiteral("mode"), QStringLiteral("VALIDATED")}}}});
    }
    const QJsonObject body{
        {QStringLiteral("project"), login.project},
        {QStringLiteral("requestId"), QStringLiteral("agent/%1/%2/%3/1")
                                          .arg(conversation, QString::number(QDateTime::currentMSecsSinceEpoch()), trajectory)},
        {QStringLiteral("request"), turn},
        {QStringLiteral("model"), model.id},
        {QStringLiteral("userAgent"), QStringLiteral("antigravity")},
        {QStringLiteral("requestType"), QStringLiteral("agent")},
    };
    return QJsonDocument(body).toJson(QJsonDocument::Compact);
}

} // namespace

QString projectId(const QString &raw)
{
    static const QRegularExpression form(QRegularExpression::anchoredPattern(QStringLiteral(R"( *(?:projects/)?([^/\p{Z}\p{Cc}]+) *)")),
                                         QRegularExpression::CaseInsensitiveOption);
    static const QStringList placeholders{QStringLiteral("outside-of-project"), QStringLiteral("default-cli-project"),
                                          QStringLiteral("agy-sobi-project")};
    const QString id = form.match(raw).captured(1);
    return placeholders.contains(id, Qt::CaseInsensitive) ? QString() : id;
}

ProviderFailure classified(ProviderFailure failure)
{
    if (failure.httpStatus == 403 || failure.httpStatus == 404) failure.kind = ProviderFailureKind::Unavailable;
    return failure;
}

AntigravityProject findProject(const AntigravityLogin &login)
{
    const QJsonObject metadata{{QStringLiteral("ideType"), QStringLiteral("ANTIGRAVITY")}};
    const AntigravityProject none{.failure = ProviderFailure{ProviderFailureKind::Unavailable,
                                                             QStringLiteral("Google has no Gemini project for this account.")}};
    const Answer account = askCloudCode(QStringLiteral(":loadCodeAssist"), login,
                                        QJsonObject{{QStringLiteral("metadata"), metadata},
                                                    {QStringLiteral("mode"), QStringLiteral("FULL_ELIGIBILITY_CHECK")}});
    if (account.failure) return {.failure = account.failure};
    if (const QString id = projectIn(account.body); !id.isEmpty()) return {id};
    const QString tier = tierOf(account.body);
    if (tier.isEmpty()) return none;

    Answer operation = askCloudCode(QStringLiteral(":onboardUser"), login,
                                    QJsonObject{{QStringLiteral("tierId"), tier}, {QStringLiteral("metadata"), metadata}});
    QString name = operation.body.value(QStringLiteral("name")).toString();
    if (name.startsWith(QStringLiteral("v1internal/"))) name.remove(0, 11);
    for (int poll = 0; !operation.failure && poll <= mostProjectPolls; ++poll) {
        if (operation.body.value(QStringLiteral("done")).toBool()) {
            const QString id = projectIn(operation.body.value(QStringLiteral("response")).toObject());
            return id.isEmpty() ? none : AntigravityProject{id};
        }
        if (name.isEmpty()) return none;
        QEventLoop pause;
        QTimer::singleShot(1000, &pause, &QEventLoop::quit);
        pause.exec();
        operation = askCloudCode(QLatin1Char('/') + name, login, std::nullopt);
    }
    return operation.failure ? AntigravityProject{.failure = operation.failure} : none;
}

QString accountEmail(const AntigravityLogin &login)
{
    const QString url = qEnvironmentVariable("SPEECHER_GOOGLE_USERINFO_URL",
                                             QStringLiteral("https://www.googleapis.com/oauth2/v2/userinfo?alt=json"));
    const HttpResult reply = blockingGet(request(url, login), requestTimeoutMs);
    return QJsonDocument::fromJson(reply.body).object().value(QStringLiteral("email")).toString();
}

GeminiCatalog readCatalog(const QJsonObject &answer)
{
    const QStringList transcription = strings(answer.value(QStringLiteral("audioTranscriptionModelIds")));
    const QStringList images = strings(answer.value(QStringLiteral("imageGenerationModelIds")));
    GeminiCatalog catalog{.flash = strings(answer.value(QStringLiteral("tieredModelIds")).toObject().value(QStringLiteral("flash")))};
    const QJsonObject models = answer.value(QStringLiteral("models")).toObject();
    QHash<QString, int> named;
    for (auto it = models.begin(); it != models.end(); ++it) {
        const QJsonObject model = it.value().toObject();
        // One without a name is Antigravity's own, such as its code completion.
        const QString name = model.value(QStringLiteral("displayName")).toString();
        if (name.isEmpty() || model.value(QStringLiteral("disabled")).toBool() || model.value(QStringLiteral("isInternal")).toBool()
            || transcription.contains(it.key()) || images.contains(it.key())) {
            continue;
        }
        const bool audio = model.value(QStringLiteral("supportedMimeTypes")).toObject().value(QStringLiteral("audio/wav")).toBool();
        catalog.models.append({it.key(), name, audio});
        ++named[name];
    }
    for (RefinementModel &model : catalog.models) {
        if (named.value(model.name) > 1) model.name += QStringLiteral(" (%1)").arg(model.id);
    }
    std::ranges::sort(catalog.models, [](const RefinementModel &a, const RefinementModel &b) {
        return a.name.compare(b.name, Qt::CaseInsensitive) < 0;
    });
    return catalog;
}

GeminiCatalog listModels(const AntigravityLogin &login)
{
    const Answer answer = askCloudCode(QStringLiteral(":fetchAvailableModels"), login,
                                       QJsonObject{{QStringLiteral("project"), login.project}});
    GeminiCatalog listed = readCatalog(answer.body);
    listed.failure = answer.failure;
    return listed;
}

GeminiCatalog catalog(const AntigravityLogin &login)
{
    static QMutex mutex;
    static QHash<QString, GeminiCatalog> catalogs;
    const QMutexLocker lock(&mutex);
    GeminiCatalog &known = catalogs[login.project];
    if (known.models.isEmpty()) known = listModels(login);
    return known;
}

GeminiModelRequest modelRequest(const QString &model, const GeminiCatalog &catalog)
{
    const QStringList levels{QStringLiteral("low"), QStringLiteral("medium"), QStringLiteral("high")};
    const auto asked = [&levels](const QString &id) {
        const QString level = id.section(QLatin1Char('-'), -1);
        return GeminiModelRequest{id, levels.contains(level) ? level : QString()};
    };
    const auto has = [&catalog](const QString &id) {
        return std::ranges::any_of(catalog.models, [&id](const RefinementModel &known) { return known.id == id; });
    };
    if (has(model)) return asked(model);
    // The default needs no thinking to clean up, which not every model can do
    // without.
    const QString leastThinking = model == kGeminiModel ? QStringLiteral("minimal") : QString();
    for (const QString &level : levels + QStringList{QStringLiteral("tiered"), QStringLiteral("xhigh")}) {
        const QString id = model + QLatin1Char('-') + level;
        if (has(id)) return leastThinking.isEmpty() ? asked(id) : GeminiModelRequest{id, leastThinking};
    }
    if (model != kGeminiModel) return asked(model);
    return catalog.flash.isEmpty() ? GeminiModelRequest{kGeminiModel + QStringLiteral("-low"), leastThinking}
                                   : asked(catalog.flash.first());
}

QString offeredModel(const QString &model, const QList<RefinementModel> &offered)
{
    if (offered.isEmpty()) return {};
    const QString id = modelRequest(model, {.models = offered}).id;
    const bool listed = std::ranges::any_of(offered, [&id](const RefinementModel &known) { return known.id == id; });
    return listed ? id : offered.first().id;
}

bool sendsScreenshot(const RefinementContext &context)
{
    return context.hasScreenshot() && !context.target.secure && !context.editSelection && !context.target.hasSelection();
}

StreamingRefinement::Request cleanupRequest(const AntigravityLogin &login, const GeminiModelRequest &model,
                                            const QString &instructions, const QString &message,
                                            const RefinementContext &context)
{
    return {cloudCodeRequest(QStringLiteral(":streamGenerateContent?alt=sse"), login),
            modelTurn(login, model, instructions, message, context, {})};
}

StreamingRefinement::Request recordingRequest(const AntigravityLogin &login, const GeminiModelRequest &model,
                                              const QString &instructions, const QString &message,
                                              const RefinementContext &context, const QByteArray &wav)
{
    return {cloudCodeRequest(QStringLiteral(":generateContent"), login),
            modelTurn(login, model, instructions, message, context, wav)};
}

StreamingRefinement::Event cleanupEvent(const QByteArray &data)
{
    using Event = StreamingRefinement::Event;
    const QJsonObject chunk = QJsonDocument::fromJson(data).object();
    if (const QJsonObject error = chunk.value(QStringLiteral("error")).toObject(); !error.isEmpty()) {
        return {Event::Failed, error.value(QStringLiteral("message")).toString(QStringLiteral("Gemini refinement error")),
                streamedErrorKind(error)};
    }
    const QJsonObject candidate = chunk.value(QStringLiteral("response")).toObject()
                                      .value(QStringLiteral("candidates")).toArray().at(0).toObject();
    QString text;
    for (const QJsonValue &part : candidate.value(QStringLiteral("content")).toObject().value(QStringLiteral("parts")).toArray()) {
        if (!part.toObject().value(QStringLiteral("thought")).toBool()) {
            text += part.toObject().value(QStringLiteral("text")).toString();
        }
    }
    const QString reason = candidate.value(QStringLiteral("finishReason")).toString();
    if (reason == QStringLiteral("STOP")) return {Event::Complete, text};
    if (!reason.isEmpty()) {
        return {Event::Failed, QStringLiteral("Gemini refinement stopped: %1").arg(reason), ProviderFailureKind::InvalidResult};
    }
    return {text.isEmpty() ? Event::Progress : Event::Delta, text};
}

StreamingRefinement::Request transcriptionRequest(const AntigravityLogin &login, const QByteArray &wav,
                                                  const QString &language, const QStringList &terms)
{
    const QString base = qEnvironmentVariable("SPEECHER_AI_CODE_URL", QStringLiteral("https://aicode.googleapis.com"));
    QJsonObject body{
        {QStringLiteral("audio"), QString::fromLatin1(wav.toBase64())},
        {QStringLiteral("mimeType"), QStringLiteral("audio/wav")},
        {QStringLiteral("mode"), QStringLiteral("TRANSCRIPTION_MODE_VERBATIM")},
    };
    if (!language.isEmpty()) body.insert(QStringLiteral("languageCodes"), QJsonArray{language});
    if (!terms.isEmpty()) {
        body.insert(QStringLiteral("contexts"), QJsonArray{QJsonObject{
            {QStringLiteral("target"), QStringLiteral("vocabulary")},
            {QStringLiteral("text"), terms.join(QStringLiteral(", "))}}});
    }
    return {request(base + QStringLiteral("/v1alpha/remote:transcribeAudio"), login),
            QJsonDocument(body).toJson(QJsonDocument::Compact)};
}

} // namespace speecher::AntigravityApi
