#include "providers/AntigravityAuth.h"

#include "core/ProviderReadiness.h"
#include "providers/AgyTokenStorage.h"
#include "providers/AntigravityApi.h"
#include "providers/AntigravityGrant.h"
#include "providers/CliProxyCredentials.h"

#include <QDebug>
#include <QDir>
#include <QFile>
#include <QHash>
#include <QJsonDocument>
#include <QMutex>
#include <QSaveFile>
#include <QStandardPaths>

namespace speecher::AntigravityAuth {
namespace {

constexpr int tokenTimeoutMs = 10000;
const QString accountType = QStringLiteral("antigravity");
const QString ownFileName = QStringLiteral("gemini-account.json");

QString ownDirectory()
{
    return QStandardPaths::writableLocation(QStandardPaths::AppConfigLocation);
}

AntigravityAuthResult failed(ProviderFailureKind kind, const QString &message, int httpStatus = 0)
{
    return {.failure = ProviderFailure{kind, message, httpStatus}};
}

AntigravityAuthResult signedOut(SignInMethod method)
{
    return failed(ProviderFailureKind::Authentication, geminiSignInHelp(method));
}

AntigravityLogin loginFrom(const QJsonObject &account)
{
    const auto text = [&account](const char *key) { return account.value(QLatin1String(key)).toString().trimmed(); };
    return {text("access_token"), text("refresh_token"), QDateTime::fromString(text("expired"), Qt::ISODate),
            antigravityClient(account).unified, text("account_track").toLower() == QStringLiteral("business"),
            AntigravityApi::projectId(account.value(QStringLiteral("project_id")).toString()), text("email")};
}

// A CLI Proxy API account, or Speecher's own login, which is kept as one.
AntigravityAuthResult accountFile(const AccountSettings &accounts, bool renew)
{
    const bool own = accounts.geminiSignIn == SignInMethod::Speecher;
    const QString directory = own ? ownDirectory() : accounts.cliproxyOauthDir;
    const QString fileName = own ? ownFileName : accounts.geminiCliproxyAccount;
    if (own && !QFile::exists(QDir(directory).filePath(fileName))) return signedOut(SignInMethod::Speecher);
    const CliProxyCredentialResult loaded = renew ? CliProxyCredentials::loadWithRefresh(directory, accountType, fileName)
                                                  : CliProxyCredentials::load(directory, accountType, fileName);
    if (loaded.ok) return {loginFrom(loaded.account)};
    if (own && loaded.kind == ProviderFailureKind::Authentication) return signedOut(SignInMethod::Speecher);
    return failed(loaded.kind, loaded.error, loaded.httpStatus);
}

bool runsOutWithin(const AntigravityLogin &login, int seconds)
{
    return login.expiresAt.isValid() && login.expiresAt <= QDateTime::currentDateTimeUtc().addSecs(seconds);
}

AntigravityAuthResult agyLogin(const AgyTokenStorage &storage, const QByteArray &bytes)
{
    const QJsonObject token = QJsonDocument::fromJson(bytes).object().value(QStringLiteral("token")).toObject();
    const AntigravityLogin login{token.value(QStringLiteral("access_token")).toString(),
                                 token.value(QStringLiteral("refresh_token")).toString(),
                                 QDateTime::fromString(token.value(QStringLiteral("expiry")).toString(), Qt::ISODateWithMs),
                                 storage.unified()};
    const bool works = !login.accessToken.isEmpty() && !runsOutWithin(login, 0);
    return works || !login.refreshToken.isEmpty() ? AntigravityAuthResult{login} : signedOut(SignInMethod::Cli);
}

// The CLI may renew its login meanwhile. Google keeps an account's earlier
// tokens working, so neither needs the other's lock: a renewal is written only
// over the login it renewed.
AntigravityAuthResult renewedAgyLogin()
{
    static QMutex mutex;
    const QMutexLocker lock(&mutex);
    const AgyTokenStorage storage;
    AntigravityAuthResult result = agyLogin(storage, storage.read());
    AntigravityLogin &login = result.login;
    if (result.failure || login.refreshToken.isEmpty()
        || (!login.accessToken.isEmpty() && !runsOutWithin(login, antigravityRenewalLeadSeconds))) {
        return result;
    }
    const OauthRefreshResult renewed = refreshAntigravityToken(login.refreshToken, {storage.unified()}, tokenTimeoutMs);
    if (!renewed.ok) {
        if (!login.accessToken.isEmpty() && !runsOutWithin(login, 0)) return result;
        if (renewed.kind == ProviderFailureKind::Authentication) return signedOut(SignInMethod::Cli);
        return failed(renewed.kind, QStringLiteral("Could not renew the Antigravity CLI sign-in: %1").arg(renewed.error),
                      renewed.httpStatus);
    }
    const QString before = login.refreshToken;
    login.accessToken = renewed.accessToken;
    login.expiresAt = QDateTime::currentDateTimeUtc().addSecs(renewed.expiresIn);
    if (!renewed.refreshToken.isEmpty()) login.refreshToken = renewed.refreshToken;

    QJsonObject stored = QJsonDocument::fromJson(storage.read()).object();
    QJsonObject token = stored.value(QStringLiteral("token")).toObject();
    if (token.value(QStringLiteral("refresh_token")).toString() == before) {
        token.insert(QStringLiteral("access_token"), login.accessToken);
        token.insert(QStringLiteral("refresh_token"), login.refreshToken);
        token.insert(QStringLiteral("expiry"), login.expiresAt.toString(Qt::ISODateWithMs));
        stored.insert(QStringLiteral("token"), token);
        if (!storage.write(QJsonDocument(stored).toJson(QJsonDocument::Compact))) {
            qWarning() << "could not save the renewed Antigravity CLI sign-in";
        }
    }
    return result;
}

// Looked up once a run for a login stored without its project.
std::optional<ProviderFailure> findProject(AntigravityLogin &login)
{
    if (!login.project.isEmpty()) return std::nullopt;
    static QMutex mutex;
    static QHash<QString, QString> projects;
    const QMutexLocker lock(&mutex);
    QString &project = projects[login.refreshToken.isEmpty() ? login.accessToken : login.refreshToken];
    if (project.isEmpty()) {
        const AntigravityProject found = AntigravityApi::findProject(login);
        if (found.failure) return found.failure;
        project = found.id;
    }
    login.project = project;
    return std::nullopt;
}

} // namespace

AntigravityAuthResult read(const AccountSettings &accounts)
{
    if (accounts.geminiSignIn != SignInMethod::Cli) return accountFile(accounts, false);
    const AgyTokenStorage storage;
    return agyLogin(storage, storage.read());
}

AntigravityAuthResult load(const AccountSettings &accounts)
{
    AntigravityAuthResult result =
        accounts.geminiSignIn == SignInMethod::Cli ? renewedAgyLogin() : accountFile(accounts, true);
    if (!result.failure) result.failure = findProject(result.login);
    return result;
}

SignInDocument exchangeCode(const QString &code, const QString &codeVerifier)
{
    const AntigravitySignIn exchanged = exchangeAntigravityCode(code, codeVerifier, tokenTimeoutMs);
    const OauthRefreshResult &tokens = exchanged.tokens;
    if (!tokens.ok) {
        return {.failure = ProviderFailure{tokens.kind, QStringLiteral("Google sign-in failed: %1").arg(tokens.error),
                                           tokens.httpStatus}};
    }
    const QDateTime now = QDateTime::currentDateTimeUtc();
    AntigravityLogin login{tokens.accessToken, tokens.refreshToken, now.addSecs(tokens.expiresIn), true};
    if (auto failure = findProject(login)) return {.failure = failure};
    const QJsonObject account{
        {QStringLiteral("type"), accountType},
        {QStringLiteral("access_token"), login.accessToken},
        {QStringLiteral("refresh_token"), login.refreshToken},
        {QStringLiteral("expires_in"), tokens.expiresIn},
        {QStringLiteral("timestamp"), now.toMSecsSinceEpoch()},
        {QStringLiteral("expired"), login.expiresAt.toString(Qt::ISODate)},
        {QStringLiteral("email"), AntigravityApi::accountEmail(login)},
        {QStringLiteral("project_id"), login.project},
        {QStringLiteral("oauth_client"), QStringLiteral("unified")},
        {QStringLiteral("aicode_scope_granted"), !exchanged.withoutAiCode},
    };
    return {.bytes = QJsonDocument(account).toJson()};
}

std::optional<ProviderFailure> save(const QByteArray &login)
{
    QDir().mkpath(ownDirectory());
    QSaveFile file(QDir(ownDirectory()).filePath(ownFileName));
    if (!file.open(QIODevice::WriteOnly) || !file.setPermissions(QFileDevice::ReadOwner | QFileDevice::WriteOwner)
        || file.write(login) < 0 || !file.commit()) {
        return ProviderFailure{ProviderFailureKind::Unavailable, QStringLiteral("Could not save the Gemini sign-in.")};
    }
    return std::nullopt;
}

bool signOut()
{
    const QString path = QDir(ownDirectory()).filePath(ownFileName);
    return !QFile::exists(path) || QFile::remove(path);
}

} // namespace speecher::AntigravityAuth
