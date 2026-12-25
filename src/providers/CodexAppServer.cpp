#include "providers/CodexAppServer.h"

#include "core/ChatGptProfile.h"
#include "core/CliToolDiscovery.h"
#include "providers/ChatGptAccount.h"
#include "providers/OpenAiAuthProvider.h"
#include "providers/ProviderProbe.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QPointer>
#include <QProcess>

#include <utility>

namespace speecher {
namespace {

QString helper()
{
    QString file = QCoreApplication::applicationDirPath() + QStringLiteral("/codex-app-server");
#ifdef Q_OS_WIN
    file += QStringLiteral(".exe");
#endif
    return QFileInfo(file).isExecutable() && !qEnvironmentVariableIsSet("SPEECHER_TEST_CODEX_EXECUTABLE")
        ? file : QString{};
}

const auto unavailable = QStringLiteral("Install a Speecher release with ChatGPT support, then check again.");
const auto tokensAuthMode = QStringLiteral("chatgptAuthTokens");

// Why the resolved sign-in can't be handed to the helper, or nothing.
std::optional<QString> tokenProblem(const OpenAiAuth &auth)
{
    if (!auth.ok || auth.bearerToken.isEmpty()) return auth.status;
    if (auth.accountId.isEmpty()) return QStringLiteral("This ChatGPT sign-in has no account id.");
    return std::nullopt;
}

// The tokens as account/login/start and the refresh answer take them.
QJsonObject tokenParams(const OpenAiAuth &auth)
{
    return {{"accessToken", auth.bearerToken}, {"chatgptAccountId", auth.accountId}};
}

// Owns the work that resolves tokens, which outlives any one helper. Quitting
// deletes it, and so waits for that work, while the application still exists.
QObject *tokenWork()
{
    static QPointer<QObject> owner;
    if (!owner) {
        owner = new QObject;
        qAddPostRoutine([] { delete owner.data(); });
    }
    return owner;
}

} // namespace

CodexAppServer::CodexAppServer(QObject *parent) : QObject(parent)
{
    m_timeout.setSingleShot(true);
    connect(&m_timeout, &QTimer::timeout, this, [this] {
        fail(ProviderFailureKind::Timeout, QStringLiteral("ChatGPT timed out. Please try again."));
    });
}

CodexAppServer::~CodexAppServer()
{
    stop();
}

bool CodexAppServer::available()
{
    return !helper().isEmpty() || !CliToolDiscovery::codexExecutable().isEmpty();
}

void CodexAppServer::start(const AccountSettings &accounts)
{
    // An open helper keeps the sign-in it opened with.
    if (!m_process && !m_opening) m_accounts = accounts;
    auto *account = ChatGptAccount::instance();
    if (!usesTokens() && account->signingOut()) {
        fail(ProviderFailureKind::Authentication, OpenAiAuthProvider::signInMessage(ChatGptSignIn::Speecher));
        return;
    }
    if (m_ready) {
        emit ready();
    } else if (!m_process && !m_opening) {
        connect(account, &ChatGptAccount::sessionEnding, this, &CodexAppServer::invalidate, Qt::UniqueConnection);
        connect(account, &ChatGptAccount::identityChanged, this, &CodexAppServer::dropTokens, Qt::UniqueConnection);
        m_forTurns = true;
        if (usesTokens() || QFileInfo::exists(ChatGptProfile::path())) open(accounts);
        else readAccount({});
    }
}

void CodexAppServer::invalidate()
{
    if (m_process && !usesTokens()) fail(ProviderFailureKind::Authentication, OpenAiAuthProvider::signInMessage(ChatGptSignIn::Speecher));
}

void CodexAppServer::dropTokens()
{
    // Its tokens may be the account the sign-in no longer names; the next
    // turn opens a helper with the current ones.
    if ((m_process || m_opening) && usesTokens())
        fail(ProviderFailureKind::Authentication, OpenAiAuthProvider::signInMessage(m_accounts.chatGptSignIn));
}

void CodexAppServer::open(const AccountSettings &accounts)
{
    m_accounts = accounts;
    if (!usesTokens()) {
        openProfile();
        return;
    }
    // Renewing an expired sign-in can take a network request, so it runs
    // off this thread. The Codex CLI's tokens last days, and an account
    // check that only read them would call a renewable sign-in signed out.
    m_opening = true;
    m_timeout.start(requestTimeoutMs);
    resolveTokens(true, [this](const OpenAiAuth &auth) {
        m_opening = false;
        openWithTokens(auth);
    });
}

void CodexAppServer::openProfile()
{
    const QString path = ChatGptProfile::path();
    if (path.isEmpty() || QFileInfo(path).isSymLink() || !QDir().mkpath(path) || !m_directory.isValid()) {
        fail(ProviderFailureKind::Unavailable, QStringLiteral("Could not open the ChatGPT profile."));
        return;
    }
#ifndef Q_OS_WIN
    if (!QFile::setPermissions(path, QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner)) {
        fail(ProviderFailureKind::Unavailable, QStringLiteral("Could not protect the ChatGPT profile."));
        return;
    }
#endif
    launch(path);
}

void CodexAppServer::openWithTokens(const OpenAiAuth &auth)
{
    if (const auto problem = tokenProblem(auth)) {
        fail(ProviderFailureKind::Authentication, *problem);
        return;
    }
    // External tokens never reach CODEX_HOME, and the browser profile stays
    // out of reach.
    if (!m_directory.isValid() || !m_tokenHome.emplace(m_directory.filePath(QStringLiteral("home-XXXXXX"))).isValid()) {
        fail(ProviderFailureKind::Unavailable, QStringLiteral("Could not open a ChatGPT home."));
        return;
    }
    m_tokens = tokenParams(auth);
    launch(m_tokenHome->path());
}

void CodexAppServer::resolveTokens(bool renewExpired, std::function<void(const OpenAiAuth &)> done)
{
    // The work reads only its copy of the settings, so this object only has
    // to be alive for done.
    runProviderProbe<OpenAiAuth>(
        tokenWork(), this,
        [accounts = m_accounts, renewExpired] {
            return OpenAiAuthProvider::forChatGptSignIn(accounts).resolve(renewExpired);
        },
        [this, done = std::move(done), session = m_session](const OpenAiAuth &auth) {
            if (session == m_session) done(auth);
        });
}

void CodexAppServer::answerRefresh(const QJsonValue &id, const OpenAiAuth &auth)
{
    if (const auto problem = tokenProblem(auth)) {
        send({{"id", id}, {"error", QJsonObject{{"code", -32000}, {"message", *problem}}}});
        if (m_process) fail(ProviderFailureKind::Authentication, *problem);
        return;
    }
    send({{"id", id}, {"result", tokenParams(auth)}});
}

void CodexAppServer::launch(const QString &codexHome)
{
    QString program = helper();
    QStringList args;
    if (program.isEmpty()) {
        program = CliToolDiscovery::codexExecutable();
        args << "app-server" << "--stdio";
    }
    if (program.isEmpty()) {
        fail(ProviderFailureKind::Unavailable, unavailable);
        return;
    }
    // A shell's default provider, API key or gateway must never switch where
    // a recording is sent or how it is billed.
    auto env = QProcessEnvironment::systemEnvironment();
    for (const QString &key : env.keys()) {
        if (key.startsWith("OPENAI_") || key.startsWith("CODEX_") || key.startsWith("CHATGPT_"))
            env.remove(key);
    }
    env.insert("CODEX_HOME", codexHome);
    for (const auto *value : {"model_provider=\"openai\"", "features.shell_tool=false", "features.hooks=false",
                              "features.multi_agent=false", "features.apps=false", "features.memories=false",
                              "web_search=\"disabled\"", "project_doc_max_bytes=0", "history.persistence=\"none\""}) {
        args << "-c" << value;
    }
    auto *process = new QProcess(this);
    m_process = process;
    process->setWorkingDirectory(m_directory.path());
    process->setProcessEnvironment(env);
    process->setStandardErrorFile(QProcess::nullDevice());
    connect(process, &QProcess::started, this, [this] {
        QJsonObject params{{"clientInfo", QJsonObject{{"name", "speecher"}, {"title", "Speecher"},
                                                      {"version", QCoreApplication::applicationVersion()}}}};
        // Codex accepts external ChatGPT tokens only from an experimental client.
        if (usesTokens()) params.insert("capabilities", QJsonObject{{"experimentalApi", true}});
        request("initialize", params);
    });
    connect(process, &QProcess::errorOccurred, this, [this] {
        fail(ProviderFailureKind::Unavailable, unavailable);
    });
    connect(process, &QProcess::finished, this, [this] {
        fail(ProviderFailureKind::Server, QStringLiteral("ChatGPT closed unexpectedly."));
    });
    connect(process, &QProcess::readyReadStandardOutput, this, [this, process] {
        QPointer<CodexAppServer> self(this);
        while (self && m_process == process && process->canReadLine()) {
            const auto line = process->readLine();
            if (line.trimmed().isEmpty()) continue;
            const auto message = QJsonDocument::fromJson(line).object();
            if (message.isEmpty()) {
                fail(ProviderFailureKind::InvalidResult, QStringLiteral("ChatGPT returned an invalid message."));
                return;
            }
            receive(message);
        }
    });
    m_timeout.start(requestTimeoutMs);
    process->start(program, args);
}

void CodexAppServer::stop()
{
    m_timeout.stop();
    ++m_session;
    m_opening = false;
    m_ready = false;
    m_requests.clear();
    m_tokens = {};
    if (auto *process = std::exchange(m_process, nullptr)) {
        process->disconnect(this);
        if (process->state() != QProcess::NotRunning) {
            process->kill();
            // The profile can be deleted or reopened as soon as stop returns.
            process->waitForFinished(250);
        }
        process->deleteLater();
    }
    m_tokenHome.reset();
}

void CodexAppServer::request(const QString &method, const QJsonObject &params)
{
    const int id = ++m_nextId;
    m_requests.insert(id, method);
    send({{"id", id}, {"method", method}, {"params", params}});
}

void CodexAppServer::ignoreReplies(const QString &method)
{
    m_requests.removeIf([&method](QHash<int, QString>::iterator entry) { return entry.value() == method; });
}

void CodexAppServer::send(const QJsonObject &message)
{
    const QByteArray line = QJsonDocument(message).toJson(QJsonDocument::Compact) + '\n';
    if (!m_process || m_process->write(line) != line.size()) {
        fail(ProviderFailureKind::Server, QStringLiteral("Could not send a request to ChatGPT."));
    }
}

void CodexAppServer::receive(const QJsonObject &message)
{
    if (message.contains("method")) {
        const QString method = message.value("method").toString();
        const auto params = message.value("params").toObject();
        const QString authMode = usesTokens() ? tokensAuthMode : QStringLiteral("chatgpt");
        if (method == "account/chatgptAuthTokens/refresh" && usesTokens() && message.contains("id")) {
            resolveTokens(true, [this, id = message.value("id")](const OpenAiAuth &auth) { answerRefresh(id, auth); });
        } else if (message.contains("id")) {
            fail(ProviderFailureKind::Unavailable, QStringLiteral("ChatGPT requested an unsupported action."));
        } else if (method == "account/updated" && m_ready && params.value("authMode").toString() != authMode) {
            fail(ProviderFailureKind::Authentication, OpenAiAuthProvider::signInMessage(m_accounts.chatGptSignIn));
        } else {
            emit notification(method, params);
        }
        return;
    }
    const QString method = m_requests.take(message.value("id").toInt(-1));
    if (method.isEmpty()) return;
    const bool tokenLogin = method == "account/login/start" && usesTokens();
    if (message.contains("error")) {
        if (method == "thread/start" || method == "turn/start") {
            emit requestRejected(message.value("error").toObject());
            return;
        }
        if (tokenLogin) {
            fail(ProviderFailureKind::Authentication, OpenAiAuthProvider::signInMessage(m_accounts.chatGptSignIn));
            return;
        }
        fail(ProviderFailureKind::Server, QStringLiteral("ChatGPT could not complete the request."));
        return;
    }
    const auto result = message.value("result").toObject();
    if (method == "initialize") {
        send({{"method", "initialized"}});
        if (!m_process) return;
        if (usesTokens()) {
            m_initializeResult = result;
            QJsonObject login = m_tokens;
            login.insert("type", tokensAuthMode);
            request("account/login/start", login);
        } else {
            initialized(result);
        }
    } else if (tokenLogin) {
        if (result.value("type").toString() != tokensAuthMode) {
            fail(ProviderFailureKind::Authentication, OpenAiAuthProvider::signInMessage(m_accounts.chatGptSignIn));
            return;
        }
        initialized(m_initializeResult);
    } else if (method == "account/read" && m_forTurns) {
        readAccount(result.value("account").toObject());
    } else {
        emit reply(method, result);
    }
}

void CodexAppServer::initialized(const QJsonObject &result)
{
    if (m_forTurns) request("account/read", {{"refreshToken", false}});
    else emit reply("initialize", result);
}

void CodexAppServer::readAccount(const QJsonObject &info)
{
    if (info.value("type").toString() != "chatgpt") {
        fail(ProviderFailureKind::Authentication, OpenAiAuthProvider::signInMessage(m_accounts.chatGptSignIn));
        return;
    }
    // A plan request bills the plan: Automatic billing stays on it, or the
    // request waits until it can.
    if (!ChatGptProfile::recordPlanUse()) {
        fail(ProviderFailureKind::Unavailable, QStringLiteral("Could not save your ChatGPT billing choice."));
        return;
    }
    m_timeout.stop();
    m_ready = true;
    emit ready();
}

void CodexAppServer::fail(ProviderFailureKind kind, const QString &message)
{
    stop();
    emit failed({kind, message});
}

} // namespace speecher
