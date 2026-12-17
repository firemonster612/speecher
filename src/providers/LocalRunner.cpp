#include "providers/LocalRunner.h"

#include "providers/EndpointRequest.h"

#include "providers/BlockingHttp.h"
#include "providers/ChatCompletionsRefiner.h"
#include "providers/CustomEndpoints.h"

#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QUrl>

namespace speecher {
namespace {

HttpResult get(const QString &url, int timeoutMs)
{
    return blockingGet(endpointRequest(QUrl(url)), timeoutMs);
}

QJsonObject jsonObject(const HttpResult &result)
{
    return result.status == 200 ? QJsonDocument::fromJson(result.body).object() : QJsonObject{};
}

struct Runner {
    const char *id;
    const char *name;
    const char *origin;
    std::optional<DetectedRunner> (*probe)(const QString &origin, int timeoutMs);
};

// Ollama first: detectLocalRunners lists in this order.
const Runner runners[] = {
    {"ollama", "Ollama", "http://127.0.0.1:11434", &probeOllama},
    {"lmstudio", "LM Studio", "http://127.0.0.1:1234", &probeLmStudio},
    {"llama-server", "llama-server", "http://127.0.0.1:8080", &probeLlamaServer},
};

// Unknown ids read as Ollama, as LocalRunnerSettings stores them.
const Runner &runnerFor(const QString &runnerId)
{
    for (const Runner &runner : runners) {
        if (runnerId == QLatin1String(runner.id)) return runner;
    }
    return runners[0];
}

DetectedRunner detected(const QString &runnerId, const QString &version, const QString &origin,
                        const QStringList &models)
{
    const Runner &runner = runnerFor(runnerId);
    return {QString::fromLatin1(runner.id), QString::fromLatin1(runner.name), version,
            origin + QStringLiteral("/v1"), models};
}

QString runnerName(const QString &runnerId)
{
    return QString::fromLatin1(runnerFor(runnerId).name);
}

} // namespace

QString localRunnerOrigin(const QString &runnerId)
{
    return QString::fromLatin1(runnerFor(runnerId).origin);
}

QString ollamaListedName(const QString &model)
{
    return model.section(QLatin1Char('/'), -1).contains(QLatin1Char(':')) ? model : model + QStringLiteral(":latest");
}

std::optional<DetectedRunner> probeOllama(const QString &origin, int timeoutMs)
{
    // The root's fixed banner is Ollama's alone; the impostors serve a web UI
    // there.
    const HttpResult root = get(origin + QStringLiteral("/"), timeoutMs);
    if (root.status != 200 || root.body.trimmed() != "Ollama is running") return std::nullopt;
    const QString version = jsonObject(get(origin + QStringLiteral("/api/version"), timeoutMs))
                                .value(QStringLiteral("version")).toString();
    const HttpResult tags = get(origin + QStringLiteral("/api/tags"), timeoutMs);
    return detected(QStringLiteral("ollama"), version, origin,
                    tags.status == 200 ? modelIdsFromListing(tags.body) : QStringList{});
}

std::optional<DetectedRunner> probeLmStudio(const QString &origin, int timeoutMs)
{
    // LM Studio's native listings type each model, which OpenAI-style ones
    // do not: /api/v1/models (0.4.0 and later) keys them by "key", the older
    // /api/v0/models (0.3.6 and later) by "id" with "compatibility_type".
    struct Listing {
        const char *path;
        const char *array;
        const char *idField;
        const char *marker;
    };
    for (const Listing &listing : {Listing{"/api/v1/models", "models", "key", "key"},
                                   Listing{"/api/v0/models", "data", "id", "compatibility_type"}}) {
        const QJsonArray entries = jsonObject(get(origin + QLatin1String(listing.path), timeoutMs))
                                       .value(QLatin1String(listing.array)).toArray();
        if (entries.isEmpty() || !entries.first().toObject().contains(QLatin1String(listing.marker))) {
            continue;
        }
        QStringList models;
        for (const QJsonValue &entry : entries) {
            const QJsonObject model = entry.toObject();
            const QString type = model.value(QStringLiteral("type")).toString();
            if (type == QStringLiteral("llm") || type == QStringLiteral("vlm")) {
                models << model.value(QLatin1String(listing.idField)).toString();
            }
        }
        return detected(QStringLiteral("lmstudio"), {}, origin, models);
    }
    return std::nullopt;
}

std::optional<DetectedRunner> probeLlamaServer(const QString &origin, int timeoutMs)
{
    // whisper.cpp's server shares the port and /health but answers it with
    // {"status":...}; llama-server says "Loading model" in an error object
    // until its model is ready, and /props with build_info after that.
    // KoboldCpp serves a /props without build_info.
    const HttpResult health = get(origin + QStringLiteral("/health"), timeoutMs);
    const QJsonObject healthError = QJsonDocument::fromJson(health.body).object()
                                        .value(QStringLiteral("error")).toObject();
    if (health.status == 503
        && healthError.value(QStringLiteral("message")).toString() == QStringLiteral("Loading model")) {
        return detected(QStringLiteral("llama-server"), {}, origin, {});
    }
    if (health.status != 200) return std::nullopt;
    const QJsonObject props = jsonObject(get(origin + QStringLiteral("/props"), timeoutMs));
    const QString build = props.value(QStringLiteral("build_info")).toString();
    if (build.isEmpty()) return std::nullopt;
    const QString modelPath = props.value(QStringLiteral("model_path")).toString();
    return detected(QStringLiteral("llama-server"), build, origin,
                    modelPath.isEmpty() ? QStringList{} : QStringList{QFileInfo(modelPath).fileName()});
}

QList<DetectedRunner> detectLocalRunners(int timeoutMs)
{
    QList<DetectedRunner> found;
    for (const Runner &runner : runners) {
        if (std::optional<DetectedRunner> answer = runner.probe(QString::fromLatin1(runner.origin), timeoutMs)) {
            found << *answer;
        }
    }
    return found;
}

LocalRunnerRefiner::LocalRunnerRefiner(const QString &label, QObject *parent)
    : TranscriptRefiner(parent)
    , m_chat(new ChatCompletionsRefiner(label, ChatCompletionsRefiner::Audience::SmallLocalModel, this))
{
    connect(m_chat, &ChatCompletionsRefiner::delta, this, &TranscriptRefiner::delta);
    connect(m_chat, &ChatCompletionsRefiner::completed, this, &TranscriptRefiner::completed);
    connect(m_chat, &ChatCompletionsRefiner::failed, this, &TranscriptRefiner::failed);
}

std::optional<ProviderFailure> LocalRunnerRefiner::prepare(const RefinementSettings &settings, const AccountSettings &)
{
    if (settings.localRunner.lacksModel(settings.services.choice(providerKey(ProviderId::Local)).model)) {
        return ProviderFailure{
            ProviderFailureKind::Unavailable,
            QStringLiteral("Choose a cleanup model for %1.").arg(runnerName(settings.localRunner.runner))};
    }
    return std::nullopt;
}

void LocalRunnerRefiner::refine(const QString &rawTranscript,
                                const QStringList &vocabulary,
                                const RefinementContext &context,
                                const RefinementSettings &settings,
                                const AccountSettings &accounts)
{
    if (const std::optional<ProviderFailure> failure = prepare(settings, accounts)) {
        emit failed(*failure);
        return;
    }
    const LocalRunnerSettings &runner = settings.localRunner;
    const ServiceChoice choice = settings.services.choice(providerKey(ProviderId::Local));
    if (!context.learningFrames.isEmpty() && runner.runner != QLatin1String(runnerFor(runner.runner).id)) {
        emit failed({ProviderFailureKind::Unavailable, QStringLiteral("Choose a local runner for screen learning.")});
        return;
    }
    if (context.learningFrames.isEmpty() && runner.runner == QStringLiteral("ollama")) {
        keepOllamaModelLoaded(choice.model);
    }
    m_chat->refine(rawTranscript, vocabulary, {},
                   localRunnerOrigin(runner.runner) + QStringLiteral("/v1"), choice.model,
                   choice.effort, settings.style, context);
}

// Ollama unloads an idle model after five minutes, and reloading it costs
// seconds. Its Chat Completions API takes no keep_alive, but a keep_alive a
// request sets stays on the loaded model, so a model-load request (empty
// prompt) beside the cleanup keeps it resident whichever finishes first. Half
// an hour spans the pauses between dictations without holding the model's
// memory once dictation has stopped.
void LocalRunnerRefiner::keepOllamaModelLoaded(const QString &model)
{
    QNetworkRequest request = endpointRequest(QUrl(localRunnerOrigin(QStringLiteral("ollama")) + QStringLiteral("/api/generate")));
    request.setHeader(QNetworkRequest::ContentTypeHeader, QStringLiteral("application/json"));
    const QJsonObject body{{QStringLiteral("model"), model}, {QStringLiteral("keep_alive"), QStringLiteral("30m")}};
    QNetworkReply *reply = m_network.post(request, QJsonDocument(body).toJson(QJsonDocument::Compact));
    connect(reply, &QNetworkReply::finished, reply, &QObject::deleteLater);
}

void LocalRunnerRefiner::cancel()
{
    m_chat->cancel();
}

OllamaPull::OllamaPull(QObject *parent)
    : QObject(parent)
{
}

bool OllamaPull::isRunning() const
{
    return m_reply;
}

void OllamaPull::start(const QString &model, const QString &origin)
{
    cancel();
    m_buffer.clear();
    m_layers.clear();
    m_succeeded = false;
    m_error.clear();
    QNetworkRequest request = endpointRequest(QUrl(origin + QStringLiteral("/api/pull")));
    request.setHeader(QNetworkRequest::ContentTypeHeader, QStringLiteral("application/json"));
    const QJsonObject body{{QStringLiteral("model"), model}, {QStringLiteral("stream"), true}};
    QNetworkReply *reply = m_network.post(request, QJsonDocument(body).toJson(QJsonDocument::Compact));
    m_reply = reply;
    connect(reply, &QNetworkReply::readyRead, this, [this, reply] {
        if (reply == m_reply) readLines();
    });
    connect(reply, &QNetworkReply::finished, this, [this, reply] {
        reply->deleteLater();
        if (reply != m_reply) return;
        m_buffer += reply->readAll() + '\n';
        readLines();
        m_reply.clear();
        if (m_succeeded) {
            emit finished();
        } else if (!m_error.isEmpty()) {
            emit failed(m_error);
        } else {
            emit failed(reply->error() == QNetworkReply::NoError
                            ? QStringLiteral("Ollama stopped before the download finished.")
                            : QStringLiteral("Could not download through Ollama: %1").arg(reply->errorString()));
        }
    });
}

// One JSON object per line: {"status", "digest", "total", "completed"} while
// layers download, {"status":"success"} at the end, {"error"} on failure.
void OllamaPull::readLines()
{
    if (m_reply) m_buffer += m_reply->readAll();
    int newline;
    while ((newline = m_buffer.indexOf('\n')) >= 0) {
        const QByteArray line = m_buffer.left(newline).trimmed();
        m_buffer.remove(0, newline + 1);
        if (line.isEmpty()) continue;
        const QJsonObject event = QJsonDocument::fromJson(line).object();
        const QString error = event.value(QStringLiteral("error")).toString();
        if (!error.isEmpty()) {
            m_error = QStringLiteral("Ollama could not download the model: %1").arg(error);
            continue;
        }
        const QString status = event.value(QStringLiteral("status")).toString();
        m_succeeded = m_succeeded || status == QStringLiteral("success");
        const QString digest = event.value(QStringLiteral("digest")).toString();
        if (!digest.isEmpty()) {
            m_layers.insert(digest, {qint64(event.value(QStringLiteral("completed")).toDouble()),
                                     qint64(event.value(QStringLiteral("total")).toDouble())});
        }
        qint64 completed = 0;
        qint64 total = 0;
        for (const auto &layer : std::as_const(m_layers)) {
            completed += layer.first;
            total += layer.second;
        }
        emit progress(completed, total, status);
    }
}

void OllamaPull::cancel()
{
    if (QNetworkReply *reply = m_reply) {
        m_reply.clear();
        reply->abort();
    }
}

} // namespace speecher
