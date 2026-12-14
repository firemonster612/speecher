#include "providers/ChatGptAccount.h"

#include "core/ChatGptProfile.h"
#include "core/ProviderReadiness.h"

#include <QCoreApplication>
#include <QDesktopServices>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QPointer>
#include <QUrl>

#include <utility>

namespace speecher {
namespace {

const auto cancellationUnconfirmed = QStringLiteral("Could not confirm ChatGPT sign-in was canceled. Check your account.");

} // namespace

ChatGptAccount::ChatGptAccount(QObject *parent) : QObject(parent)
{
    connect(&m_server, &CodexAppServer::reply, this, &ChatGptAccount::handleReply);
    connect(&m_server, &CodexAppServer::notification, this, &ChatGptAccount::handleNotification);
    connect(&m_server, &CodexAppServer::failed, this, [this](const ProviderFailure &failure) {
        if (m_action == Action::CancelLogin) {
            finish(cancellationUnconfirmed);
        } else if (failure.kind == ProviderFailureKind::Authentication) {
            m_signedIn = false;
            m_label.clear();
            finish(signInMessage(method()));
        } else {
            finish(failure.message);
        }
    });
}

ChatGptAccount *ChatGptAccount::instance()
{
    static QPointer<ChatGptAccount> controller;
    if (!controller) controller = new ChatGptAccount(QCoreApplication::instance());
    return controller;
}

QString ChatGptAccount::signInMessage(ChatGptSignIn method)
{
    switch (method) {
    case ChatGptSignIn::CodexCli:
        return QStringLiteral("Sign in with `codex login`, then check again.");
    case ChatGptSignIn::Cliproxy:
        return QStringLiteral("Check your CLI Proxy API account.");
    case ChatGptSignIn::Speecher:
        break;
    }
    return QStringLiteral("Sign in to ChatGPT on Models to use your plan.");
}

bool ChatGptAccount::deleteLocalData(QString *error)
{
    const QString path = ChatGptProfile::path();
    if (path.isEmpty() || !QFileInfo::exists(path)) return true;
    auto *controller = instance();
    emit controller->sessionEnding();
    controller->stop();
    if (!QFileInfo(path).isSymLink() && QDir(path).removeRecursively()) return true;
    if (error) *error = QStringLiteral("Could not remove the ChatGPT profile.");
    return false;
}

void ChatGptAccount::check(const AccountSettings &accounts)
{
    const bool changed = !sameChatGptSignIn(accounts, m_accounts);
    m_accounts = accounts;
    if (changed) {
        // The last account belongs to the last sign-in.
        m_signedIn = false;
        m_label.clear();
    }
    if (busy() && !changed) return;
    if (signingOut()) {
        m_recheck = true;
        return;
    }
    stop();
    launch(Action::Check);
}

void ChatGptAccount::signIn()
{
    if (!managed()) return;
    if (m_action == Action::Check) stop();
    if (!busy()) launch(Action::Login);
}

void ChatGptAccount::cancelSignIn()
{
    if (!signingIn()) return;
    if (m_loginId.isEmpty() && !m_server.awaiting("account/login/start")) {
        finish();
        return;
    }

    // The v2 cancel reply can race with account/login/completed, which reports the login outcome.
    m_action = Action::CancelLogin;
    m_server.restartTimeout(CodexAppServer::requestTimeoutMs);
    if (!m_loginId.isEmpty()) {
        if (m_server.awaiting("account/read")) {
            m_server.ignoreReplies("account/read");
            m_server.request("account/logout", {});
        } else {
            m_server.request("account/login/cancel", {{"loginId", m_loginId}});
            m_server.ignoreReplies("account/login/cancel");
        }
    }
    if (m_action == Action::CancelLogin) emit accountChanged();
}

void ChatGptAccount::signOut()
{
    if (busy() || !managed()) return;
    m_action = Action::Logout;
    emit sessionEnding();
    launch(Action::Logout);
}

void ChatGptAccount::launch(Action action)
{
    m_action = action;
    m_error.clear();
    emit accountChanged();
    if (m_action != action) return;
    if (action == Action::Check && managed() && !QFileInfo::exists(ChatGptProfile::path())) {
        readAccount({});
        return;
    }
    m_server.open(m_accounts);
}

void ChatGptAccount::stop()
{
    m_server.stop();
    m_loginId.clear();
    m_action = Action::Idle;
}

void ChatGptAccount::handleNotification(const QString &method, const QJsonObject &params)
{
    if (method != "account/login/completed" || (!signingIn() && m_action != Action::CancelLogin)
        || m_loginId.isEmpty() || params.value("loginId").toString() != m_loginId) {
        emit notification(method, params);
        return;
    }
    const bool success = params.value("success").toBool();
    if (m_action == Action::CancelLogin) {
        if (success) m_server.request("account/logout", {});
        else finish();
    } else if (success) {
        m_server.request("account/read", {{"refreshToken", false}});
    } else {
        finish(QStringLiteral("ChatGPT sign-in did not finish. Please try again."));
    }
}

void ChatGptAccount::handleReply(const QString &method, const QJsonObject &result)
{
    if (method == "initialize") {
        if (m_action == Action::Logout) m_server.request("account/logout", {});
        else m_server.request("account/read", {{"refreshToken", false}});
    } else if (method == "account/read") {
        const auto info = result.value("account");
        if (signingIn() && m_loginId.isEmpty() && (info.isNull() || info.isUndefined())) {
            m_signedIn = false;
            m_label.clear();
            m_server.request("account/login/start", {{"type", "chatgpt"}});
        } else {
            readAccount(info.toObject());
        }
    } else if (method == "account/logout") {
        readAccount({});
    } else if (method == "account/login/start") {
        m_loginId = result.value("loginId").toString();
        if (m_action == Action::CancelLogin) {
            if (m_loginId.isEmpty()) {
                finish(cancellationUnconfirmed);
            } else {
                m_server.request("account/login/cancel", {{"loginId", m_loginId}});
                m_server.ignoreReplies("account/login/cancel");
            }
            return;
        }
        const QUrl url(result.value("authUrl").toString(), QUrl::StrictMode);
        m_server.restartTimeout(300000);
        if (m_loginId.isEmpty() || url.scheme() != "https" || url.host() != "auth.openai.com"
            || url.port(443) != 443 || !url.userInfo().isEmpty() || !QDesktopServices::openUrl(url)) {
            finish(QStringLiteral("Could not open the ChatGPT sign-in page."));
        }
    }
}

void ChatGptAccount::readAccount(const QJsonObject &info)
{
    // Only a confirmed account selects the plan in Automatic mode. Keep
    // this selection after logout so billing cannot silently switch to a key.
    m_signedIn = info.value("type").toString() == "chatgpt";
    if (m_signedIn && !ChatGptProfile::recordPlanUse()) {
        m_signedIn = false;
        m_label.clear();
        finish(QStringLiteral("Could not save your ChatGPT billing choice."));
        return;
    }
    m_label = m_signedIn ? info.value("email").toString() : QString{};
    if (m_signedIn) {
        const QString identity = m_label + QLatin1Char('\n') + m_server.tokenAccount();
        const QString before = std::exchange(m_identity, identity);
        if (!before.isEmpty() && before != identity) emit identityChanged();
    }
    finish((m_action == Action::Login || !managed()) && !m_signedIn ? signInMessage(method()) : QString{});
}

void ChatGptAccount::finish(const QString &error)
{
    stop();
    if (std::exchange(m_recheck, false)) {
        launch(Action::Check);
        return;
    }
    m_error = error;
    emit accountChanged();
}

} // namespace speecher
