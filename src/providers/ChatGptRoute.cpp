#include "providers/ChatGptRoute.h"

#include "core/CliToolDiscovery.h"
#include "providers/ChatGptTurn.h"
#include "providers/CodexAppServer.h"

#include <QDebug>
#include <QJsonArray>

#include <utility>

namespace speecher {

ChatGptRoute::ChatGptRoute(QObject *parent)
    : QObject(parent)
    , m_codex(new ChatGptTurn(CodexHost::Installed, this))
    , m_helper(new ChatGptTurn(CodexHost::Bundled, this))
{
    for (ChatGptTurn *turn : {m_codex, m_helper}) {
        connect(turn, &ChatGptTurn::ready, this, &ChatGptRoute::ready);
        connect(turn, &ChatGptTurn::delta, this, [this](const QString &text) {
            m_fallback = {};
            emit delta(text);
        });
        connect(turn, &ChatGptTurn::completed, this, [this](const QString &text) {
            m_fallback = {};
            emit completed(text);
        });
    }
    connect(m_codex, &ChatGptTurn::declined, this, [this](const ProviderFailure &failure) {
        m_missingModels.insert(m_model);
        leaveCodex(failure);
    });
    connect(m_codex, &ChatGptTurn::failed, this, [this](const ProviderFailure &failure) {
        if (failure.kind == ProviderFailureKind::Unavailable) {
            m_retry.setRemainingTime(60 * 1000);
            leaveCodex(failure);
        } else {
            m_fallback = {};
            emit failed(failure);
        }
    });
    connect(m_helper, &ChatGptTurn::declined, this, &ChatGptRoute::failed);
    connect(m_helper, &ChatGptTurn::failed, this, &ChatGptRoute::failed);
}

void ChatGptRoute::leaveCodex(const ProviderFailure &failure)
{
    if (const auto retry = std::exchange(m_fallback, {})) retry(m_helper);
    else emit failed(failure);
}

void ChatGptRoute::run(const AccountSettings &accounts, const QString &model,
                       const std::function<void(ChatGptTurn *)> &request)
{
    const bool installed = accounts.chatGptSignIn == SignInMethod::Cli && CliToolDiscovery::isCodexInstalled()
        && !m_missingModels.contains(model) && m_retry.hasExpired();
    ChatGptTurn *other = installed ? m_helper : m_codex;
    if (!other->active()) other->close();
    m_model = model;
    m_fallback = installed ? request : nullptr;
    request(installed ? m_codex : m_helper);
}

void ChatGptRoute::warm(const AccountSettings &accounts, const QString &model, bool audio)
{
    const auto prepare = [=](ChatGptTurn *turn) { turn->warm(accounts, audio ? model : QString()); };
    if (active()) prepare(m_codex->active() ? m_codex : m_helper);
    else run(accounts, model, prepare);
}

void ChatGptRoute::start(const AccountSettings &accounts, const QString &model, const QString &effort,
                         const QString &tier, const QString &instructions, const QJsonArray &input)
{
    run(accounts, model, [=, this](ChatGptTurn *turn) {
        qInfo().noquote() << "chatgpt request model=" + model << (turn == m_codex ? "in the installed codex" : "in the helper");
        turn->start(accounts, model, effort, tier, instructions, input);
    });
}

void ChatGptRoute::cancel()
{
    m_fallback = {};
    m_codex->cancel();
    m_helper->cancel();
}

bool ChatGptRoute::active() const
{
    return m_codex->active() || m_helper->active();
}

} // namespace speecher
