#include "providers/CodexAppServer.h"

#include "core/CliToolDiscovery.h"
#include "providers/ChatGptAccount.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QPointer>
#include <QProcess>
#include <QStandardPaths>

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

QString CodexAppServer::profile()
{
    const auto path = QStandardPaths::writableLocation(QStandardPaths::AppConfigLocation);
    return path.isEmpty() ? QString{} : path + QStringLiteral("/astra-speech");
}

bool CodexAppServer::available()
{
    return !helper().isEmpty() || !CliToolDiscovery::codexExecutable().isEmpty();
}

void CodexAppServer::start()
{
    auto *account = ChatGptAccount::instance();
    if (account->signingOut()) {
        fail(ProviderFailureKind::Authentication, ChatGptAccount::signInMessage());
        return;
    }
    if (m_ready) {
        emit ready();
    } else if (!m_process) {
        connect(account, &ChatGptAccount::sessionEnding, this, &CodexAppServer::invalidate, Qt::UniqueConnection);
        m_forTurns = true;
        if (QFileInfo::exists(profile())) open();
        else readAccount({});
    }
}

void CodexAppServer::invalidate()
{
    if (m_process) fail(ProviderFailureKind::Authentication, ChatGptAccount::signInMessage());
}

void CodexAppServer::open()
{
    const QString path = profile();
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
        if (message.contains("id")) {
            fail(ProviderFailureKind::Unavailable, QStringLiteral("ChatGPT requested an unsupported action."));
        } else if (method == "account/updated" && m_ready && params.value("authMode").toString() != "chatgpt") {
            fail(ProviderFailureKind::Authentication, ChatGptAccount::signInMessage());
        } else {
            emit notification(method, params);
        }
        return;
    }
    const QString method = m_requests.take(message.value("id").toInt(-1));
    if (method.isEmpty()) return;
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
        if (m_forTurns) request("account/read", {{"refreshToken", false}});
        else emit reply(method, result);
    } else if (method == "account/read" && m_forTurns) {
        readAccount(result.value("account").toObject());
    } else {
        emit reply(method, result);
    }
}

void CodexAppServer::readAccount(const QJsonObject &info)
{
    if (info.value("type").toString() != "chatgpt") {
        fail(ProviderFailureKind::Authentication, ChatGptAccount::signInMessage());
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
