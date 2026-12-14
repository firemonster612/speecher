#pragma once

#include "providers/CodexAppServer.h"

#include <QJsonObject>
#include <QObject>
#include <QString>

namespace speecher {

// The account of the ChatGPT sign-in the settings choose. Speecher's own
// sign-in can also be signed in, canceled and signed out here; Codex owns its
// browser flow and account storage. The Codex CLI's and CLI Proxy API's are
// only checked. The only account information Speecher asks for is the public
// account/read result.
class ChatGptAccount final : public QObject {
    Q_OBJECT
public:
    explicit ChatGptAccount(QObject *parent = nullptr);

    // One controller per daemon. Dictations have their own processes and
    // share only the helper's private Speecher profile.
    static ChatGptAccount *instance();
    static bool deleteLocalData(QString *error);
    // What to do when the sign-in is missing or refused.
    static QString signInMessage(ChatGptSignIn method = ChatGptSignIn::Speecher);

    // Checks the accounts' sign-in. A check of another sign-in replaces one
    // under way; a sign-out finishes first.
    void check(const AccountSettings &accounts);
    // Sign-in, cancel and sign-out apply to Speecher's own sign-in only.
    void signIn();
    void signOut();
    void cancelSignIn();
    bool busy() const { return m_action != Action::Idle; }
    bool signingIn() const { return m_action == Action::Login; }
    bool signingOut() const { return m_action == Action::Logout; }
    bool signedIn() const { return m_signedIn; }
    // The sign-in last checked.
    ChatGptSignIn method() const { return m_accounts.chatGptSignIn; }
    QString label() const { return m_label; }
    QString error() const { return m_error; }

signals:
    void accountChanged();
    void sessionEnding();
    // A check found another user or workspace than the last one that
    // signed in, as after `codex login` or choosing another proxy account.
    void identityChanged();
    // Helper notifications the sign-in flow does not consume.
    void notification(const QString &method, const QJsonObject &params);

private:
    enum class Action { Idle, Check, Login, CancelLogin, Logout };
    void launch(Action action);
    void stop();
    void handleReply(const QString &method, const QJsonObject &result);
    void handleNotification(const QString &method, const QJsonObject &params);
    void readAccount(const QJsonObject &info);
    void finish(const QString &error = {});
    bool managed() const { return m_accounts.chatGptSignIn == ChatGptSignIn::Speecher; }

    CodexAppServer m_server;
    AccountSettings m_accounts;
    Action m_action = Action::Idle;
    // Another sign-in waits for the sign-out under way to finish.
    bool m_recheck = false;
    bool m_signedIn = false;
    QString m_loginId;
    QString m_label;
    // The user and workspace the last confirmed sign-in was for.
    QString m_identity;
    QString m_error;
};

} // namespace speecher
