#pragma once

#include "core/AppSettings.h"
#include "core/ProviderFailure.h"

#include <QHash>
#include <QJsonObject>
#include <QObject>
#include <QTemporaryDir>
#include <QTimer>

#include <functional>
#include <optional>

class QProcess;

namespace speecher {

struct OpenAiAuth;

// Which Codex a helper is.
enum class CodexHost {
    // Speecher's own, or an installed one standing in for it.
    Bundled,
    // The person's installed Codex on its real home, for the Codex CLI's
    // sign-in: Codex reads and renews its login itself.
    Installed,
};

// Runs one isolated Codex app-server over stdio and exchanges JSON-RPC
// messages with it. start() also confirms the ChatGPT sign-in before turns.
// Speecher's own sign-in runs the bundled helper on its private profile, where
// Codex keeps the browser login. The Codex CLI's and CLI Proxy API's run it on
// an empty home of its own and hand it the tokens Speecher resolves, renewing
// them when it asks.
class CodexAppServer final : public QObject {
    Q_OBJECT
public:
    static constexpr int requestTimeoutMs = 20000;

    explicit CodexAppServer(QObject *parent = nullptr, CodexHost host = CodexHost::Bundled);
    ~CodexAppServer() override;

    static bool available();
    // Has the installed Codex renew the login it keeps. Blocks: worker
    // threads only.
    static bool renewInstalledLogin(int timeoutMs);
    CodexHost host() const { return m_host; }
    // Opens the helper for turns and emits ready once ChatGPT is signed in
    // with the accounts' sign-in. A helper already open keeps its own:
    // compare accounts() and stop it first to change it.
    void start(const AccountSettings &accounts);
    // The sign-in the helper opens or opened with.
    const AccountSettings &accounts() const { return m_accounts; }
    // Opens the helper with the accounts' sign-in and forwards every reply,
    // starting with initialize.
    void open(const AccountSettings &accounts);
    void stop();
    void request(const QString &method, const QJsonObject &params);
    bool awaiting(const QString &method) const { return m_requests.key(method) != 0; }
    void ignoreReplies(const QString &method);
    // The workspace of the tokens the helper opened with; empty for
    // Speecher's own sign-in.
    QString tokenAccount() const { return m_tokens.value("chatgptAccountId").toString(); }
    void restartTimeout(int ms) { m_timeout.start(ms); }

signals:
    void ready();
    void reply(const QString &method, const QJsonObject &result);
    void requestRejected(const QJsonObject &error);
    void notification(const QString &method, const QJsonObject &params);
    void failed(const speecher::ProviderFailure &failure);

private:
    bool ownSignIn() const { return m_accounts.chatGptSignIn == SignInMethod::Speecher; }
    bool usesTokens() const { return m_host == CodexHost::Bundled && !ownSignIn(); }
    void openProfile();
    void openWithTokens(const OpenAiAuth &auth);
    // No home starts the installed Codex on its own, which knows its base URL.
    void launch(const QString &codexHome, const QString &baseUrl = {});
    void resolveTokens(bool renewExpired, std::function<void(const OpenAiAuth &)> done);
    void answerRefresh(const QJsonValue &id, const OpenAiAuth &auth);
    void initialized(const QJsonObject &result);
    void invalidate();
    void dropTokens();
    void send(const QJsonObject &message);
    void receive(const QJsonObject &message);
    void readAccount(const QJsonObject &account);
    void fail(ProviderFailureKind kind, const QString &message);

    const CodexHost m_host;
    QProcess *m_process = nullptr;
    QTemporaryDir m_directory;
    // The token helper's CODEX_HOME, fresh for each launch.
    std::optional<QTemporaryDir> m_tokenHome;
    QTimer m_timeout;
    QHash<int, QString> m_requests;
    AccountSettings m_accounts;
    // accessToken and chatgptAccountId, as the helper takes them.
    QJsonObject m_tokens;
    QJsonObject m_initializeResult;
    // Counts stops, so a resolution that ends after one is dropped.
    quint64 m_session = 0;
    int m_nextId = 0;
    // Resolving the tokens a helper opens with.
    bool m_opening = false;
    bool m_forTurns = false;
    bool m_ready = false;
};

} // namespace speecher
