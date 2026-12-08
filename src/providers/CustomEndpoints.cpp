#include "providers/CustomEndpoints.h"
#include "providers/EndpointRequest.h"

#include "core/EndpointUrl.h"
#include "providers/BlockingHttp.h"
#include "providers/CloudSpeechRequest.h"
#include "providers/SpeechAudio.h"

#include <QHttpMultiPart>

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>
#include <QUrl>

#include <algorithm>

namespace speecher {
namespace {

bool isSuccess(int status)
{
    return status >= 200 && status < 300;
}

EndpointCheck checkFromListing(const HttpResult &result, const QString &url)
{
    if (result.status == 0 || (result.status < 400 && !result.error.isEmpty())) {
        return {false, QStringLiteral("Could not reach %1: %2").arg(url, result.error), {}};
    }
    if (result.status == 401 || result.status == 403) {
        return {false, QStringLiteral("The server refused the API key (HTTP %1).").arg(result.status), {}};
    }
    const QStringList models = result.status == 200 ? modelIdsFromListing(result.body) : QStringList{};
    if (models.isEmpty()) {
        return {true, QStringLiteral("Connected. The server does not list its models; type one."), {}};
    }
    return {true, QStringLiteral("Connected. Models available: %1.").arg(models.size()), models};
}

// A listed model that only streams over a socket, such as
// "voxtral-mini-transcribe-realtime-3" or "gemini-3.5-transcribe-live", so
// it takes no file.
bool isRealtimeOnly(const QString &modelId)
{
    static const QRegularExpression separators(QStringLiteral("[-_/.:]"));
    const QStringList words = modelId.toLower().split(separators);
    return words.contains(QStringLiteral("realtime")) || words.contains(QStringLiteral("live"));
}

} // namespace

QStringList modelIdsFromListing(const QByteArray &body)
{
    const QJsonObject object = QJsonDocument::fromJson(body).object();
    QStringList ids;
    for (const QJsonValue &entry : object.value(QStringLiteral("data")).toArray()) {
        ids << entry.toObject().value(QStringLiteral("id")).toString();
    }
    for (const QJsonValue &entry : object.value(QStringLiteral("models")).toArray()) {
        ids << entry.toObject().value(QStringLiteral("name")).toString();
    }
    ids.removeAll(QString());
    return ids;
}

EndpointCheck checkSpeechEndpoint(const ServerSettings &endpoint, int timeoutMs)
{
    if (endpoint.baseUrl.isEmpty()) {
        return {false, QStringLiteral("Enter the server URL."), {}};
    }
    // OpenAI's listing sits beside its audio routes: /v1/audio/transcriptions
    // lists at /v1/models. A server on another path, such as whisper.cpp's
    // /inference, lists nothing, so its origin answering is the check.
    const QString transcriptions = QStringLiteral("/audio/transcriptions");
    const QString path = endpoint.path.endsWith(transcriptions)
        ? endpoint.path.chopped(transcriptions.size()) + QStringLiteral("/models")
        : QStringLiteral("/");
    QNetworkRequest request = endpointRequest(QUrl(endpoint.baseUrl + path));
    if (!endpoint.apiKey.isEmpty()) {
        request.setRawHeader("Authorization", "Bearer " + endpoint.apiKey.toUtf8());
    }
    const HttpResult result = blockingGet(request, timeoutMs);
    // A transport failure, a refused redirect included, and a refused key
    // are checkFromListing's to word.
    const bool answered = result.status >= 400 || (result.status != 0 && result.error.isEmpty());
    if (answered && !isSuccess(result.status) && result.status != 401 && result.status != 403) {
        return {false, QStringLiteral("The server answered HTTP %1 at %2.").arg(result.status).arg(path), {}};
    }
    return checkFromListing(result, endpoint.baseUrl);
}

EndpointCheck checkCloudSpeechService(const CloudSpeechService &service, const QString &address, const QString &key,
                                      int timeoutMs)
{
    SpeechSettings speech;
    speech.cloudAddresses.insert(service.id, address);
    speech.cloudKeys.insert(service.id, key);
    if (const QString problem = cloudServiceProblem(service, speech); !problem.isEmpty()) {
        return {false, problem, {}};
    }
    const auto authorized = [&](const QString &path) {
        QNetworkRequest request = endpointRequest(QUrl(address + path));
        request.setRawHeader(service.authHeader.toUtf8(), (service.authPrefix + key).toUtf8());
        return request;
    };
    HttpResult result;
    if (service.checkPath.isEmpty()) {
        const CloudSpeechInput input{.address = address, .key = key, .model = service.defaultModel()};
        const SpeechUpload upload = cloudSpeechUpload(service, input, QByteArray(kSpeechBytesPerSecond / 4, '\0'));
        result = blockingRequest(
            [&upload](QNetworkAccessManager &network) {
                QNetworkReply *reply = upload.parts ? network.post(upload.request, upload.parts)
                                                    : network.post(upload.request, upload.body);
                if (upload.parts) upload.parts->setParent(reply);
                return reply;
            },
            timeoutMs);
    } else {
        result = blockingGet(authorized(service.checkPath), timeoutMs);
    }
    if (result.status == 0) {
        return {false, QStringLiteral("Could not reach %1: %2").arg(service.label, result.error), {},
                CloudCheckFailure::Unreachable};
    }
    if (result.status == 401 || result.status == 403) {
        return {false, QStringLiteral("%1 refused the API key (HTTP %2).").arg(service.label).arg(result.status), {},
                CloudCheckFailure::KeyRefused, result.status};
    }
    if (!isSuccess(result.status)) {
        return {false,
                QStringLiteral("%1 answered HTTP %2: %3")
                    .arg(service.label)
                    .arg(result.status)
                    .arg(serverErrorMessage(result.body, result.error)),
                {},
                CloudCheckFailure::ServiceError,
                result.status};
    }
    QStringList models;
    if (!service.modelsPath.isEmpty()) {
        const HttpResult listing =
            service.modelsPath == service.checkPath ? result : blockingGet(authorized(service.modelsPath), timeoutMs);
        for (QString id : isSuccess(listing.status) ? modelIdsFromListing(listing.body) : QStringList()) {
            // Gemini names its models "models/<id>".
            if (!service.modelPrefix.isEmpty() && id.startsWith(service.modelPrefix)) {
                id = id.mid(service.modelPrefix.size());
            }
            const bool fits = service.modelsFilter.isEmpty()
                || std::ranges::any_of(service.modelsFilter,
                                       [&id](const QString &part) { return id.contains(part, Qt::CaseInsensitive); });
            if (fits && !isRealtimeOnly(id)) models.append(id);
        }
    }
    if (models.isEmpty()) {
        return {true, QStringLiteral("Connected."), {}};
    }
    return {true, QStringLiteral("Connected. Models available: %1.").arg(models.size()), models};
}

EndpointCheck checkRefinementEndpoint(const RefinementEndpoint &endpoint, int timeoutMs)
{
    if (endpoint.apiBase.isEmpty()) {
        return {false, QStringLiteral("Enter the server URL."), {}};
    }
    QNetworkRequest request = endpointRequest(QUrl(endpoint.apiBase + QStringLiteral("/models")));
    if (endpoint.format == QStringLiteral("anthropic")) {
        request.setRawHeader("anthropic-version", "2023-06-01");
        if (!endpoint.apiKey.isEmpty()) request.setRawHeader("x-api-key", endpoint.apiKey.toUtf8());
    } else if (!endpoint.apiKey.isEmpty()) {
        request.setRawHeader("Authorization", "Bearer " + endpoint.apiKey.toUtf8());
    }
    const HttpResult listing = blockingGet(request, timeoutMs);
    EndpointCheck check = checkFromListing(listing, endpoint.apiBase);
    if (!check.ok || !check.models.isEmpty() || endpoint.format == QStringLiteral("anthropic")) {
        return check;
    }
    // Ollama's own listing names every pulled model, including ones its
    // OpenAI-compatible listing leaves out.
    const HttpResult tags = blockingGet(
        endpointRequest(QUrl(endpointServerBase(endpoint.apiBase) + QStringLiteral("/api/tags"))),
        timeoutMs);
    const QStringList models = tags.status == 200 ? modelIdsFromListing(tags.body) : QStringList{};
    return models.isEmpty() ? check : checkFromListing(tags, endpoint.apiBase);
}

} // namespace speecher
