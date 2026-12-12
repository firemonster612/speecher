#include "providers/CodexAppServer.h"

#include "core/CliToolDiscovery.h"

#include <QCoreApplication>
#include <QDesktopServices>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QPointer>
#include <QProcess>
#include <QStandardPaths>
#include <QUrl>

#include <utility>

namespace speecher {
namespace {

QString profile()
{
    const auto path = QStandardPaths::writableLocation(QStandardPaths::AppConfigLocation);
    return path.isEmpty() ? QString{} : path + QStringLiteral("/astra-speech");
}

QString planMarker()
{
    const QString path = profile();
    return path.isEmpty() ? QString{} : path + QStringLiteral("/speecher-plan");
}

QString helper()
{
    QString file = QCoreApplication::applicationDirPath() + QStringLiteral("/codex-app-server");
#ifdef Q_OS_WIN
    file += QStringLiteral(".exe");
#endif
    return QFileInfo(file).isExecutable() && !qEnvironmentVariableIsSet("SPEECHER_TEST_CODEX_EXECUTABLE")
        ? file : QString{};
}

const auto signInMessage = QStringLiteral("Sign in to ChatGPT on Models to use your plan.");
const auto unavailable = QStringLiteral("Install a Speecher release with ChatGPT support, then check again.");
const auto cancellationUnconfirmed = QStringLiteral("Could not confirm ChatGPT sign-in was canceled. Check your account.");
constexpr int requestTimeoutMs = 20000;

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

CodexAppServer *CodexAppServer::account()
{
    static QPointer<CodexAppServer> controller;
    if (!controller) controller = new CodexAppServer(QCoreApplication::instance());
    return controller;
}

bool CodexAppServer::available()
{
    return !helper().isEmpty() || !CliToolDiscovery::codexExecutable().isEmpty();
}

bool CodexAppServer::hasUsedPlan()
{
    // Only a confirmed account selects the plan in Automatic mode. Keep
    // this selection after logout so billing cannot silently switch to a key.
    return QFileInfo(planMarker()).isFile();
}

bool CodexAppServer::deleteLocalData(QString *error)
{
    const QString path = profile();
    if (path.isEmpty() || !QFileInfo::exists(path)) return true;
    auto *controller = account();
    emit controller->sessionEnding();
    controller->stop();
    if (!QFileInfo(path).isSymLink() && QDir(path).removeRecursively()) return true;
    if (error) *error = QStringLiteral("Could not remove the ChatGPT profile.");
    return false;
}

void CodexAppServer::start()
{
    auto *controller = account();
    if (controller->m_action == Action::Logout) {
        fail(ProviderFailureKind::Authentication, signInMessage);
        return;
    }
    if (m_ready) {
        emit ready();
    } else if (!m_process) {
        connect(controller, &CodexAppServer::sessionEnding, this, &CodexAppServer::invalidate, Qt::UniqueConnection);
        launch(Action::Speech);
    }
}

void CodexAppServer::invalidate()
{
    if (m_process) fail(ProviderFailureKind::Authentication, signInMessage);
}

void CodexAppServer::check()
{
    if (!busy()) launch(Action::Check);
}

void CodexAppServer::signIn()
{
    if (m_action == Action::Check) stop();
    if (!busy()) launch(Action::Login);
}

void CodexAppServer::cancelSignIn()
{
    if (!signingIn()) return;
    if (m_loginId.isEmpty() && m_requests.key("account/login/start") == 0) {
        finishAccount();
        return;
    }

    m_action = Action::CancelLogin;
    m_timeout.start(requestTimeoutMs);
    if (!m_loginId.isEmpty()) {
        if (m_requests.key("account/read") != 0) request("account/logout", {});
        else request("account/login/cancel", {{"loginId", m_loginId}});
    }
    if (m_action == Action::CancelLogin) emit accountChanged();
}

void CodexAppServer::signOut()
{
    if (busy()) return;
    m_action = Action::Logout;
    emit sessionEnding();
    launch(Action::Logout);
}

void CodexAppServer::launch(Action action)
{
    m_action = action;
    if (busy()) {
        m_error.clear();
        emit accountChanged();
        if (m_action != action) return;
    }
    const QString path = profile();
    if ((action == Action::Check || action == Action::Speech) && !QFileInfo::exists(path)) {
        readAccount({});
        return;
    }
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
    env.insert("CODEX_HOME", path);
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
        request("initialize", {{"clientInfo", QJsonObject{{"name", "speecher"}, {"title", "Speecher"},
                                                         {"version", QCoreApplication::applicationVersion()}}}});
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
    m_ready = false;
    m_requests.clear();
    m_loginId.clear();
    m_action = Action::Speech;
    if (auto *process = std::exchange(m_process, nullptr)) {
        process->disconnect(this);
        if (process->state() != QProcess::NotRunning) {
            process->kill();
            // The profile can be deleted or reopened as soon as stop returns.
            process->waitForFinished(250);
        }
        process->deleteLater();
    }
}

void CodexAppServer::request(const QString &method, const QJsonObject &params)
{
    const int id = ++m_nextId;
    m_requests.insert(id, method);
    send({{"id", id}, {"method", method}, {"params", params}});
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
        if (message.contains("id")) {
            fail(ProviderFailureKind::Unavailable, QStringLiteral("ChatGPT requested an unsupported action."));
        } else if (method == "account/login/completed" && (signingIn() || m_action == Action::CancelLogin)
                   && !m_loginId.isEmpty() && params.value("loginId").toString() == m_loginId) {
            const bool success = params.value("success").toBool();
            if (m_action == Action::CancelLogin) {
                if (success) request("account/logout", {});
                else finishAccount();
            } else if (success) {
                request("account/read", {{"refreshToken", false}});
            } else {
                finishAccount(QStringLiteral("ChatGPT sign-in did not finish. Please try again."));
            }
        } else if (method == "account/updated" && m_ready && params.value("authMode").toString() != "chatgpt") {
            fail(ProviderFailureKind::Authentication, signInMessage);
        } else {
            emit notification(method, params);
        }
        return;
    }
    const QString method = m_requests.take(message.value("id").toInt(-1));
    // The v2 cancel reply can race with account/login/completed, which reports the login outcome.
    if (method.isEmpty() || (m_action == Action::CancelLogin
                            && (method == "account/login/cancel" || method == "account/read"))) return;
    if (message.contains("error")) {
        if (method == "thread/start" || method == "turn/start") {
            emit requestRejected(message.value("error").toObject());
            return;
        }
        fail(ProviderFailureKind::Server, QStringLiteral("ChatGPT could not complete the request."));
        return;
    }
    const auto result = message.value("result").toObject();
    if (method == "initialize") {
        send({{"method", "initialized"}});
        if (!m_process) return;
        if (m_action == Action::Logout) request("account/logout", {});
        else request("account/read", {{"refreshToken", false}});
    } else if (method == "account/read") {
        const auto info = result.value("account");
        if (signingIn() && m_loginId.isEmpty() && (info.isNull() || info.isUndefined())) {
            m_signedIn = false;
            m_label.clear();
            request("account/login/start", {{"type", "chatgpt"}});
        } else {
            readAccount(info.toObject());
        }
    } else if (method == "account/logout") {
        readAccount({});
    } else if (method == "account/login/start") {
        m_loginId = result.value("loginId").toString();
        if (m_action == Action::CancelLogin) {
            if (m_loginId.isEmpty()) finishAccount(cancellationUnconfirmed);
            else request("account/login/cancel", {{"loginId", m_loginId}});
            return;
        }
        const QUrl url(result.value("authUrl").toString(), QUrl::StrictMode);
        m_timeout.start(300000);
        if (m_loginId.isEmpty() || url.scheme() != "https" || url.host() != "auth.openai.com"
            || url.port(443) != 443 || !url.userInfo().isEmpty() || !QDesktopServices::openUrl(url)) {
            finishAccount(QStringLiteral("Could not open the ChatGPT sign-in page."));
        }
    } else {
        emit reply(method, result);
    }
}

void CodexAppServer::readAccount(const QJsonObject &info)
{
    m_signedIn = info.value("type").toString() == "chatgpt";
    if (busy() && m_signedIn && !hasUsedPlan()) {
        QFile marker(planMarker());
        if (!marker.open(QIODevice::WriteOnly | QIODevice::NewOnly) && !hasUsedPlan()) {
            m_signedIn = false;
            m_label.clear();
            finishAccount(QStringLiteral("Could not save your ChatGPT billing choice."));
            return;
        }
    }
    m_label = m_signedIn ? info.value("email").toString() : QString{};
    if (busy()) {
        finishAccount(m_action == Action::Login && !m_signedIn ? signInMessage : QString{});
    } else if (m_signedIn) {
        m_timeout.stop();
        m_ready = true;
        emit ready();
    } else {
        fail(ProviderFailureKind::Authentication, signInMessage);
    }
}

void CodexAppServer::finishAccount(const QString &error)
{
    stop();
    m_error = error;
    emit accountChanged();
}

void CodexAppServer::fail(ProviderFailureKind kind, const QString &message)
{
    if (m_action == Action::CancelLogin) {
        finishAccount(cancellationUnconfirmed);
    } else if (busy()) {
        finishAccount(message);
    } else {
        stop();
        emit failed({kind, message});
    }
}

} // namespace speecher
