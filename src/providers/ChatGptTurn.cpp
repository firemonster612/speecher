#include "providers/ChatGptTurn.h"

#include "core/ProviderReadiness.h"
#include "providers/OpenAiAuthProvider.h"
#include "providers/CodexAppServer.h"

#include <QPointer>
#include <QStringList>

#include <algorithm>
#include <utility>

namespace speecher {
namespace {

constexpr int answerTimeoutMs = 60000;
const auto timeoutMessage = QStringLiteral("ChatGPT timed out.");
const auto finalAnswer = QStringLiteral("final_answer");

ProviderFailure turnFailure(const QJsonObject &error, const QString &fallbackMessage, SignInMethod signIn)
{
    const auto info = error.value(QStringLiteral("codexErrorInfo"));
    const QString code = info.toString();
    const auto details = info.toObject();
    const int httpStatus = details.size() == 1
        ? details.constBegin().value().toObject().value(QStringLiteral("httpStatusCode")).toInt()
        : 0;
    if (code == QStringLiteral("unauthorized") || httpStatus == 401 || httpStatus == 403) {
        return {ProviderFailureKind::Authentication, OpenAiAuthProvider::signInMessage(signIn), httpStatus};
    }
    static const QStringList limitCodes{
        QStringLiteral("rateLimitExceeded"), QStringLiteral("usageLimitExceeded"),
        QStringLiteral("sessionBudgetExceeded"), QStringLiteral("apiKeySpendLimitExceeded"),
        QStringLiteral("projectSpendLimitExceeded"), QStringLiteral("organizationSpendLimitExceeded"),
    };
    if (httpStatus == 429 || limitCodes.contains(code)) {
        return {ProviderFailureKind::RateLimited,
                QStringLiteral("ChatGPT reached a rate or usage limit."), httpStatus};
    }
    return {ProviderFailureKind::Server, fallbackMessage, httpStatus};
}

} // namespace

ChatGptTurn::ChatGptTurn(CodexHost host, QObject *parent)
    : QObject(parent)
    , m_server(new CodexAppServer(this, host))
{
    m_timeout.setSingleShot(true);
    connect(&m_timeout, &QTimer::timeout, this, [this] {
        failServer({ProviderFailureKind::Timeout, timeoutMessage});
    });
    connect(m_server, &CodexAppServer::ready, this, [this] {
        if (m_audioModel.isEmpty() && m_server->host() == CodexHost::Bundled) return serverReady();
        if (!m_timeout.isActive()) m_timeout.start(10000);
        m_models.clear();
        listModels();
    });
    connect(m_server, &CodexAppServer::requestRejected, this, [this](const QJsonObject &error) {
        if (retryStandard(error)) return;
        fail(turnFailure(error, QStringLiteral("ChatGPT rejected the request."), m_server->accounts().chatGptSignIn));
    });
    connect(m_server, &CodexAppServer::reply, this, &ChatGptTurn::handleReply);
    connect(m_server, &CodexAppServer::notification, this, &ChatGptTurn::handleNotification);
    connect(m_server, &CodexAppServer::failed, this, [this](const ProviderFailure &failure) {
        const QString message = failure.kind == ProviderFailureKind::Authentication ? failure.message
            : failure.kind == ProviderFailureKind::Timeout ? timeoutMessage
            : QStringLiteral("ChatGPT could not communicate with Codex.");
        failServer({failure.kind, message, failure.httpStatus});
    });
}

void ChatGptTurn::serverReady()
{
    if (m_state == State::WaitingForServer) {
        const QPointer<ChatGptTurn> self(this);
        startThread();
        if (!self || m_state != State::StartingThread) return;
    } else {
        m_timeout.stop();
        m_state = State::Ready;
    }
    emit ready();
}

void ChatGptTurn::listModels(const QString &cursor)
{
    QJsonObject params{{"includeHidden", true}};
    if (!cursor.isEmpty()) params.insert("cursor", cursor);
    m_server->request("model/list", params);
}

void ChatGptTurn::warm(const AccountSettings &accounts, const QString &audioModel)
{
    if ((m_state == State::Warming || m_state == State::Ready) && !sameChatGptSignIn(accounts, m_server->accounts())) close();
    switch (m_state) {
    case State::Idle:
        m_audioModel = audioModel;
        m_state = State::Warming;
        m_server->start(accounts);
        return;
    case State::Warming:
    case State::WaitingForServer:
        return;
    case State::Ready:
    case State::StartingThread:
    case State::RunningTurn:
        emit ready();
        return;
    }
}

void ChatGptTurn::start(const AccountSettings &accounts, const QString &model, const QString &effort,
                        const QString &tier, const QString &instructions, const QJsonArray &input)
{
    if (m_state == State::StartingThread || m_state == State::RunningTurn
        || (m_state != State::Idle && !sameChatGptSignIn(accounts, m_server->accounts()))) {
        close();
    }

    m_hasAudio = std::any_of(input.cbegin(), input.cend(), [](const QJsonValue &item) {
        return item.toObject().value(QStringLiteral("type")).toString() == QStringLiteral("audio");
    });
    m_threadParams = {
        {QStringLiteral("model"), model},
        {QStringLiteral("modelProvider"), QStringLiteral("openai")},
        {QStringLiteral("approvalPolicy"), QStringLiteral("never")},
        {QStringLiteral("sandbox"), QStringLiteral("read-only")},
        {QStringLiteral("ephemeral"), true},
        {QStringLiteral("baseInstructions"), instructions + QStringLiteral("\n\nNever use tools.")},
        {QStringLiteral("config"), QJsonObject{
             {QStringLiteral("web_search"), QStringLiteral("disabled")},
             {QStringLiteral("project_doc_max_bytes"), 0},
         }},
    };
    if (!tier.isEmpty()) m_threadParams.insert(QStringLiteral("serviceTier"), tier);
    if (m_server->host() == CodexHost::Installed) {
        // Without the person's AGENTS.md, MCP servers, notify command and tools.
        m_threadParams.insert(QStringLiteral("isolatedDynamicTools"), true);
        m_threadParams.insert(QStringLiteral("dynamicTools"), QJsonArray());
        m_threadParams.insert(QStringLiteral("environments"), QJsonArray());
        m_threadParams.insert(QStringLiteral("developerInstructions"), QString());
    }
    m_turnParams = {{QStringLiteral("input"), input}};
    if (!effort.isEmpty()) m_turnParams.insert(QStringLiteral("effort"), effort);

    m_timeout.start(answerTimeoutMs);
    if (m_state == State::Ready) {
        startThread();
    } else {
        const bool startServer = m_state == State::Idle;
        m_state = State::WaitingForServer;
        if (startServer) m_server->start(accounts);
    }
}

void ChatGptTurn::cancel()
{
    if (m_state == State::Idle || m_state == State::Ready) return;
    if (m_server->host() == CodexHost::Installed && (m_state == State::Warming || m_state == State::WaitingForServer)) {
        // Codex may be renewing its login as it starts; stopping it then
        // could lose the new one.
        clearRequest(State::Warming);
        return;
    }
    close();
}

void ChatGptTurn::close()
{
    clearRequest(State::Idle);
    m_server->stop();
}

bool ChatGptTurn::active() const
{
    return m_state == State::WaitingForServer || m_state == State::StartingThread || m_state == State::RunningTurn;
}

void ChatGptTurn::startThread()
{
    if (m_server->host() == CodexHost::Installed) {
        const auto model = m_models.constFind(m_threadParams.value(QStringLiteral("model")).toString());
        if (model == m_models.cend() || (m_hasAudio && !model->contains(QStringLiteral("audio")))) {
            decline(QStringLiteral("The installed Codex doesn't offer this model."));
            return;
        }
    }
    m_state = State::StartingThread;
    m_server->request(QStringLiteral("thread/start"), m_threadParams);
}

bool ChatGptTurn::retryStandard(const QJsonObject &error)
{
    const QString tier = m_threadParams.value("serviceTier").toString();
    if (m_sentOutput || !m_finalText.isEmpty() || (tier != "priority" && tier != "ultrafast")) return false;
    const QString message = error.value("message").toString().toLower();
    if (!message.contains("tier") || !(message.contains("unsupported") || message.contains("not supported")
        || message.contains("invalid") || message.contains("not available") || message.contains("not allowed"))) {
        return false;
    }

    // One retry, on the original deadline. Ignore late events from the first thread.
    if (!m_threadId.isEmpty() && !releaseThread()) return true;
    m_threadParams.insert("serviceTier", "default");
    m_turnId.clear();
    m_itemPhases.clear();
    startThread();
    return true;
}

bool ChatGptTurn::releaseThread()
{
    const QPointer<ChatGptTurn> self(this);
    m_server->request(QStringLiteral("thread/unsubscribe"), {{QStringLiteral("threadId"), std::exchange(m_threadId, {})}});
    return self && m_state == State::RunningTurn;
}

void ChatGptTurn::handleReply(const QString &method, const QJsonObject &result)
{
    if (method == QStringLiteral("model/list")) {
        for (const auto &entry : result.value("data").toArray()) {
            const QJsonObject model = entry.toObject();
            m_models.insert(model.value("model").toString(), model.value("inputModalities").toArray());
        }
        const QString cursor = result.value("nextCursor").toString();
        if (!cursor.isEmpty()) return listModels(cursor);
        if (m_audioModel.isEmpty() || m_models.value(m_audioModel).contains("audio")) return serverReady();
        decline(QStringLiteral("This ChatGPT account doesn't offer Astra speech."));
        return;
    }
    if (method == QStringLiteral("thread/start") && m_state == State::StartingThread) {
        m_threadId = result.value(QStringLiteral("thread")).toObject().value(QStringLiteral("id")).toString();
        if (m_threadId.isEmpty()) {
            fail({ProviderFailureKind::Server, QStringLiteral("ChatGPT could not start a thread.")});
            return;
        }
        if (m_server->host() == CodexHost::Installed && !result.value(QStringLiteral("isolatedDynamicTools")).toBool()) {
            decline(QStringLiteral("The installed Codex is too old to keep a turn to itself."));
            return;
        }
        m_state = State::RunningTurn;
        m_turnParams.insert(QStringLiteral("threadId"), m_threadId);
        m_server->request(QStringLiteral("turn/start"), m_turnParams);
    } else if (method == QStringLiteral("turn/start") && m_state == State::RunningTurn) {
        m_turnId = result.value(QStringLiteral("turn")).toObject().value(QStringLiteral("id")).toString();
        if (m_turnId.isEmpty()) {
            fail({ProviderFailureKind::Server, QStringLiteral("ChatGPT could not start a turn.")});
        }
    }
}

void ChatGptTurn::handleNotification(const QString &method, const QJsonObject &params)
{
    if (m_state != State::RunningTurn || params.value(QStringLiteral("threadId")).toString() != m_threadId) return;

    if (method == QStringLiteral("turn/completed")) {
        const QJsonObject turn = params.value(QStringLiteral("turn")).toObject();
        if (m_turnId.isEmpty() || turn.value(QStringLiteral("id")).toString() != m_turnId) return;

        // Release the ephemeral thread before a completion slot starts the next turn.
        if (!releaseThread()) return;

        const bool success = turn.value(QStringLiteral("status")).toString() == QStringLiteral("completed");
        const auto error = turn.value(QStringLiteral("error")).toObject();
        if (!success && retryStandard(error)) return;
        const QString text = std::exchange(m_finalText, {});
        clearRequest(State::Ready);
        if (!success) {
            emit failed(turnFailure(error, QStringLiteral("ChatGPT did not finish the request."),
                                    m_server->accounts().chatGptSignIn));
        } else if (text.trimmed().isEmpty()) {
            emit failed({ProviderFailureKind::InvalidResult, QStringLiteral("ChatGPT returned no final answer.")});
        } else {
            emit completed(text);
        }
        return;
    }

    if (method == QStringLiteral("item/started") || method == QStringLiteral("item/completed")) {
        handleItem(method, params);
        return;
    }

    if (!m_turnId.isEmpty() && params.value(QStringLiteral("turnId")).toString() != m_turnId) return;
    if (method == QStringLiteral("error")) {
        const auto error = params.value(QStringLiteral("error")).toObject();
        if (!params.value(QStringLiteral("willRetry")).toBool() && !retryStandard(error)) {
            fail(turnFailure(error, QStringLiteral("ChatGPT could not complete the request."),
                             m_server->accounts().chatGptSignIn));
        }
    } else if (method == QStringLiteral("item/agentMessage/delta") && !m_turnId.isEmpty()
               && m_itemPhases.value(params.value(QStringLiteral("itemId")).toString()) == finalAnswer) {
        const QString text = params.value(QStringLiteral("delta")).toString();
        if (!text.isEmpty()) {
            m_sentOutput = true;
            emit delta(text);
        }
    }
}

void ChatGptTurn::handleItem(const QString &method, const QJsonObject &params)
{
    const QJsonObject item = params.value(QStringLiteral("item")).toObject();
    const QString type = item.value(QStringLiteral("type")).toString();
    if (type == QStringLiteral("userMessage") || type == QStringLiteral("reasoning")) return;
    if (type != QStringLiteral("agentMessage")) {
        fail({ProviderFailureKind::Unavailable, QStringLiteral("ChatGPT attempted to use a tool.")});
        return;
    }
    if (m_turnId.isEmpty() || params.value(QStringLiteral("turnId")).toString() != m_turnId) return;

    const QString itemId = item.value(QStringLiteral("id")).toString();
    const QJsonValue phase = item.value(QStringLiteral("phase"));
    if (method == QStringLiteral("item/started")) {
        if (!itemId.isEmpty()) m_itemPhases.insert(itemId, phase.toString());
        return;
    }

    const QString startedPhase = m_itemPhases.take(itemId);
    const bool unphasedText = !m_hasAudio && (phase.isUndefined() || phase.isNull())
        && (startedPhase.isEmpty() || startedPhase == finalAnswer);
    const auto text = item.value(QStringLiteral("text"));
    if ((phase.toString() == finalAnswer || unphasedText) && text.isString()) {
        m_finalText = m_hasAudio ? text.toString().trimmed() : text.toString();
    }
}

void ChatGptTurn::clearRequest(State next)
{
    m_state = next;
    m_timeout.stop();
    m_audioModel.clear();
    m_threadParams = {};
    m_turnParams = {};
    m_threadId.clear();
    m_turnId.clear();
    m_itemPhases.clear();
    m_finalText.clear();
    m_hasAudio = false;
    m_sentOutput = false;
}

void ChatGptTurn::fail(const ProviderFailure &failure)
{
    clearRequest(State::Idle);
    m_server->stop();
    emit failed(failure);
}

void ChatGptTurn::failServer(ProviderFailure failure)
{
    if (m_server->host() == CodexHost::Installed && m_turnId.isEmpty()
        && failure.kind != ProviderFailureKind::Authentication) {
        failure.kind = ProviderFailureKind::Unavailable;
    }
    fail(failure);
}

void ChatGptTurn::decline(const QString &message)
{
    close();
    emit declined({ProviderFailureKind::Unavailable, message});
}

} // namespace speecher
