#include "providers/OpenAiAuthProvider.h"

#include "core/ChatGptProfile.h"
#include "core/CliToolDiscovery.h"
#include "providers/CliProxyCredentials.h"
#include "providers/CodexAppServer.h"
#include "providers/CodexCredentialStorage.h"
#include "providers/CodexGrant.h"
#include "providers/CredentialLocks.h"
#include "providers/SignInExpiry.h"

#include <QDateTime>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMutex>
#include <QMutexLocker>

#include <optional>

namespace speecher {

// As long as Codex waits for it.
constexpr int saveLockTimeoutMs = 5000;

OpenAiAuthProvider::OpenAiAuthProvider(const AccountSettings &accounts)
    : m_method(accounts.chatGptSignIn)
    , m_cliproxyAccount(accounts.openAiCliproxyAccount)
    , m_cliproxyDir(accounts.cliproxyOauthDir)
{
}

QString OpenAiAuthProvider::signInMessage(SignInMethod method)
{
    switch (method) {
    case SignInMethod::Cli:
        return QStringLiteral("Sign in with `codex login`, then check again.");
    case SignInMethod::Cliproxy:
        return QStringLiteral("Check your CLI Proxy API account.");
    case SignInMethod::Speecher:
        break;
    }
    return QStringLiteral("Sign in to ChatGPT on Models to use your plan.");
}

static bool jwtExpired(const QString &jwt)
{
    const QDateTime expiry = jwtExpiry(jwt);
    return expiry.isValid() && expiry <= QDateTime::currentDateTimeUtc();
}

static int codexRefreshTimeoutMs()
{
    bool ok = false;
    const int timeoutMs = qEnvironmentVariableIntValue("SPEECHER_CODEX_REFRESH_TIMEOUT_MS", &ok);
    return ok && timeoutMs > 0 ? timeoutMs : 15000;
}

static bool sameCodexLogin(const QJsonObject &before, const QJsonObject &current)
{
    if (before.value(QStringLiteral("auth_mode")) != current.value(QStringLiteral("auth_mode"))) return false;
    const QJsonObject previousTokens = before.value(QStringLiteral("tokens")).toObject();
    const QJsonObject currentTokens = current.value(QStringLiteral("tokens")).toObject();
    for (const auto *field : {"access_token", "refresh_token", "id_token", "account_id"}) {
        if (previousTokens.value(QLatin1String(field)) != currentTokens.value(QLatin1String(field))) return false;
    }
    return true;
}

// Why the refresh failed, or nothing once the stored login is current.
static std::optional<ProviderFailure> refreshCodexAuth(const CodexCredentialStorage &storage)
{
    const auto unavailable = [](const QString &message) {
        return ProviderFailure{ProviderFailureKind::Unavailable, message};
    };
    // As in Codex, one renewal at a time in this process, such as a
    // recording's microphone and system audio, and no file lock during the
    // request.
    static QMutex renewal;
    const QMutexLocker renewing(&renewal);

    QString error;
    const QByteArray original = storage.read(&error);
    if (!error.isEmpty()) return unavailable(error);
    const QJsonObject login = QJsonDocument::fromJson(original).object();
    const QJsonObject tokens = login.value(QStringLiteral("tokens")).toObject();
    const QString reason = codexRenewalReason(login);
    if (reason.isEmpty()) return std::nullopt;
    if (tokens.value(QStringLiteral("refresh_token")).toString().trimmed().isEmpty()) {
        return unavailable(QStringLiteral("Codex login cannot be refreshed; sign in with codex login"));
    }
    if (storage.codexMustWrite() && CliToolDiscovery::isCodexInstalled()) {
        return CodexAppServer::renewInstalledLogin(codexRefreshTimeoutMs())
            ? std::nullopt : std::optional(unavailable(QStringLiteral("Codex could not renew its sign-in; run codex login")));
    }
    if (!storage.canWrite(original, &error)) return unavailable(error);

    const OauthRefreshResult refreshed = refreshCodexToken(tokens, reason, codexRefreshTimeoutMs());

    FileLock homeLock(storage.homeLockPath());
    FileLock fileLock(storage.fileLockPath());
    const bool locked = homeLock.lock(saveLockTimeoutMs) && fileLock.lock(saveLockTimeoutMs);
    // Codex can renew the login, or the user sign in or out, while the
    // request is in flight. Leave that document alone and let the caller
    // read it.
    const QByteArray current = storage.read(&error);
    if (!error.isEmpty()) return unavailable(error);
    QJsonObject root = QJsonDocument::fromJson(current).object();
    if (!sameCodexLogin(login, root)) return std::nullopt;
    if (!refreshed.ok) {
        return ProviderFailure{refreshed.kind,
                               QStringLiteral("Could not refresh the Codex OAuth token: %1").arg(refreshed.error),
                               refreshed.httpStatus};
    }
    if (!locked) {
        return ProviderFailure{ProviderFailureKind::Timeout, QStringLiteral("Could not lock Codex credentials to save them")};
    }

    QJsonObject renewed = root.value(QStringLiteral("tokens")).toObject();
    renewed.insert(QStringLiteral("access_token"), refreshed.accessToken);
    if (!refreshed.refreshToken.isEmpty()) renewed.insert(QStringLiteral("refresh_token"), refreshed.refreshToken);
    if (!refreshed.idToken.isEmpty()) renewed.insert(QStringLiteral("id_token"), refreshed.idToken);
    // An undefined value removes the field.
    renewed.insert(QStringLiteral("oauth_provenance"), renewedCodexProvenance(tokens));
    root.insert(QStringLiteral("tokens"), renewed);
    root.insert(QStringLiteral("last_refresh"), QDateTime::currentDateTimeUtc().toString(Qt::ISODate));
    if (!storage.write(QJsonDocument(root).toJson(QJsonDocument::Compact), &error)) return unavailable(error);
    return std::nullopt;
}

// signIn names the login for SignInExpiry. A missing message replaces the
// storage's own when there is no login to read.
static OpenAiAuth readCodexOauth(const CodexCredentialStorage &storage, bool refreshExpired, const QString &signIn,
                                 const QString &missing = {})
{
    QString error;
    const QByteArray bytes = storage.read(&error);
    if (!error.isEmpty()) {
        return {.status = missing.isEmpty() ? error : missing};
    }
    const QJsonObject login = QJsonDocument::fromJson(bytes).object();
    const QJsonObject tokens = login.value(QStringLiteral("tokens")).toObject();
    const QString accessToken = tokens.value(QStringLiteral("access_token")).toString().trimmed();
    SignInExpiry::record(signIn, jwtExpiry(accessToken));
    if (accessToken.isEmpty()) {
        return {.status = missing.isEmpty()
                    ? QStringLiteral("The Codex app has no sign-in to reuse; sign in with codex login") : missing};
    }
    if (refreshExpired && !codexRenewalReason(login).isEmpty()) {
        const std::optional<ProviderFailure> failure = refreshCodexAuth(storage);
        // Renewing early may fail while the token still works.
        if (failure && jwtExpired(accessToken)) {
            return {.status = failure->message, .kind = failure->kind, .httpStatus = failure->httpStatus};
        }
        if (!failure) return readCodexOauth(storage, false, signIn, missing);
    }
    if (jwtExpired(accessToken)) return {.status = QStringLiteral("Codex OAuth token expired")};
    return {.ok = true,
            .bearerToken = accessToken,
            .status = QStringLiteral("Signed in with the Codex app"),
            .accountId = tokens.value(QStringLiteral("account_id")).toString().trimmed(),
            .baseUrl = storage.baseUrl()};
}

OpenAiAuth OpenAiAuthProvider::resolve(bool refreshExpired) const
{
    switch (m_method) {
    case SignInMethod::Cli:
        return readCodexOauth(CodexCredentialStorage{}, refreshExpired, signInKey());
    case SignInMethod::Cliproxy: {
        const CliProxyCredentialResult credentials = refreshExpired
            ? CliProxyCredentials::loadWithRefresh(m_cliproxyDir, QStringLiteral("codex"), m_cliproxyAccount)
            : CliProxyCredentials::load(m_cliproxyDir, QStringLiteral("codex"), m_cliproxyAccount);
        SignInExpiry::record(signInKey(), credentials.expiresAt);
        if (!credentials.ok) {
            return {.status = credentials.error, .kind = credentials.kind, .httpStatus = credentials.httpStatus};
        }
        return {.ok = true,
                .bearerToken = credentials.accessToken,
                .status = QStringLiteral("CLI Proxy API Codex token found"),
                .accountId = credentials.accountId};
    }
    case SignInMethod::Speecher:
        break;
    }
    const QString profile = ChatGptProfile::path();
    const QString missing = signInMessage(SignInMethod::Speecher);
    return profile.isEmpty() ? OpenAiAuth{.status = missing}
                             : readCodexOauth(CodexCredentialStorage{profile}, refreshExpired, signInKey(), missing);
}

bool OpenAiAuthProvider::expiredAsLastRead() const
{
    return SignInExpiry::lapsed(signInKey());
}

// The login's name in SignInExpiry. There is one Codex CLI login, wherever
// its storage is.
QString OpenAiAuthProvider::signInKey() const
{
    switch (m_method) {
    case SignInMethod::Cli:
        return QStringLiteral("codex");
    case SignInMethod::Cliproxy:
        return QStringLiteral("cliproxy:codex:%1/%2").arg(m_cliproxyDir, m_cliproxyAccount);
    case SignInMethod::Speecher:
        break;
    }
    return QStringLiteral("speecher");
}

} // namespace speecher
