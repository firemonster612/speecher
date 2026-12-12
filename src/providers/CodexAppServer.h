#pragma once

#include "core/ProviderFailure.h"

#include <QHash>
#include <QJsonObject>
#include <QObject>
#include <QTemporaryDir>
#include <QTimer>

class QProcess;

namespace speecher {

// Codex owns the browser flow, account storage and model requests. The only
// account information Speecher asks for is the public account/read result.
class CodexAppServer final : public QObject {
    Q_OBJECT
public:
    explicit CodexAppServer(QObject *parent = nullptr);
    ~CodexAppServer() override;

    static bool available();
    static bool hasUsedPlan();
    static bool deleteLocalData(QString *error);
    void start();
    void stop();
    void request(const QString &method, const QJsonObject &params);

    // One account controller per daemon. Dictations have their own processes
    // and share only the helper's private Speecher profile.
    static CodexAppServer *account();
    void check();
    void signIn();
    void signOut();
    void cancelSignIn();
    bool busy() const { return m_action != Action::Speech; }
    bool signingIn() const { return m_action == Action::Login; }
    bool signingOut() const { return m_action == Action::Logout; }
    bool signedIn() const { return m_signedIn; }
    QString label() const { return m_label; }
    QString error() const { return m_error; }

signals:
    void ready();
    void reply(const QString &method, const QJsonObject &result);
    void requestRejected(const QJsonObject &error);
    void notification(const QString &method, const QJsonObject &params);
    void failed(const speecher::ProviderFailure &failure);
    void accountChanged();
    void sessionEnding();

private:
    enum class Action { Speech, Check, Login, CancelLogin, Logout };
    void invalidate();
    void launch(Action action);
    void send(const QJsonObject &message);
    void receive(const QJsonObject &message);
    void readAccount(const QJsonObject &account);
    void fail(ProviderFailureKind kind, const QString &message);
    void finishAccount(const QString &error = {});

    QProcess *m_process = nullptr;
    QTemporaryDir m_directory;
    QTimer m_timeout;
    QHash<int, QString> m_requests;
    int m_nextId = 0;
    Action m_action = Action::Speech;
    bool m_ready = false;
    bool m_signedIn = false;
    QString m_loginId;
    QString m_label;
    QString m_error;
};

} // namespace speecher
