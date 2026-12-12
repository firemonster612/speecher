#pragma once

#include "providers/CodexAppServer.h"

#include <QJsonObject>
#include <QObject>
#include <QString>

namespace speecher {

// The ChatGPT sign-in Speecher manages: check, sign in, cancel and sign out.
// Codex owns the browser flow and account storage. The only account
// information Speecher asks for is the public account/read result.
class ChatGptAccount final : public QObject {
    Q_OBJECT
public:
    explicit ChatGptAccount(QObject *parent = nullptr);

    // One controller per daemon. Dictations have their own processes and
    // share only the helper's private Speecher profile.
    static ChatGptAccount *instance();
    static bool hasUsedPlan();
    static bool deleteLocalData(QString *error);
    static QString signInMessage();

    void check();
    void signIn();
    void signOut();
    void cancelSignIn();
    bool busy() const { return m_action != Action::Idle; }
    bool signingIn() const { return m_action == Action::Login; }
    bool signingOut() const { return m_action == Action::Logout; }
    bool signedIn() const { return m_signedIn; }
    QString label() const { return m_label; }
    QString error() const { return m_error; }

signals:
    void accountChanged();
    void sessionEnding();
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

    CodexAppServer m_server;
    Action m_action = Action::Idle;
    bool m_signedIn = false;
    QString m_loginId;
    QString m_label;
    QString m_error;
};

} // namespace speecher
