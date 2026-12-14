#include "providers/OpenAiAuthProvider.h"

#include "core/AppSettings.h"
#include "core/ChatGptProfile.h"
#include "core/EndpointUrl.h"

#include "core/SecretStore.h"
#include "providers/CliProxyCredentials.h"
#include "providers/CodexCredentialStorage.h"
#include "providers/OauthTokenRequest.h"
#include "providers/SignInExpiry.h"

#include <QDateTime>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLockFile>
#include <QProcessEnvironment>
#include <QTimeZone>

#include <optional>

namespace speecher {

OpenAiAuthProvider::OpenAiAuthProvider(SecretStore *secretStore,
                                       OpenAiAuthMode mode,
                                       const QString &cliproxyAccount,
                                       const QString &cliproxyDir,
                                       const QString &settingsApiKey,
                                       const QString &settingsStatus,
                                       const QString &cliproxyBaseUrl,
                                       const QString &cliproxyApiKey)
    : m_secretStore(secretStore)
    , m_mode(mode)
    , m_cliproxyAccount(cliproxyAccount)
    , m_cliproxyDir(cliproxyDir)
    , m_settingsApiKey(settingsApiKey)
    , m_settingsStatus(settingsStatus)
    , m_cliproxyBaseUrl(cliproxyBaseUrl)
    , m_cliproxyApiKey(cliproxyApiKey)
{
}

QString OpenAiAuthProvider::signInMessage(ChatGptSignIn method)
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

OpenAiAuthProvider OpenAiAuthProvider::forChatGptSignIn(const AccountSettings &accounts)
{
    if (accounts.chatGptSignIn == ChatGptSignIn::Cliproxy) {
        return OpenAiAuthProvider(nullptr, OpenAiAuthMode::Cliproxy, accounts.openAiCliproxyAccount,
                                  accounts.cliproxyOauthDir);
    }
    OpenAiAuthProvider provider(nullptr, OpenAiAuthMode::CodexOauth);
    provider.m_speecherProfile = accounts.chatGptSignIn == ChatGptSignIn::Speecher;
    return provider;
}

bool OpenAiAuthProvider::usesChatGptPlan(const AccountSettings &accounts)
{
    // Keep an existing plan profile on the plan even after sign-out. Losing
    // access must never turn a dictation into an API charge.
    const auto mode = accounts.openAiAuthMode;
    return mode == OpenAiAuthMode::ChatGpt || mode == OpenAiAuthMode::CodexOauth
        || (mode == OpenAiAuthMode::Cliproxy && accounts.cliproxyBaseUrl.isEmpty())
        || (mode == OpenAiAuthMode::Auto && ChatGptProfile::hasUsedPlan());
}

OpenAiAuthProvider OpenAiAuthProvider::forRefinement(SecretStore *secretStore, const AccountSettings &accounts)
{
    const auto mode = usesChatGptPlan(accounts) ? OpenAiAuthMode::ChatGpt : accounts.openAiAuthMode;
    return OpenAiAuthProvider(secretStore,
                              mode,
                              {},
                              {},
                              {},
                              {},
                              accounts.cliproxyBaseUrl,
                              accounts.cliproxyApiKey);
}

struct ApiKeyCandidate {
    QString key;
    QString organization;
    QString project;
};

static QString firstStringValue(const QJsonObject &object, const QStringList &keys)
{
    for (const QString &key : keys) {
        const QString value = object.value(key).toString().trimmed();
        if (!value.isEmpty()) {
            return value;
        }
    }
    return {};
}

static ApiKeyCandidate objectApiKeyCandidate(const QJsonObject &object)
{
    ApiKeyCandidate candidate;
    for (const QString &key : {QStringLiteral("api_key"), QStringLiteral("key"), QStringLiteral("value")}) {
        const QString value = object.value(key).toString().trimmed();
        if (value.startsWith(QStringLiteral("sk-"))) {
            candidate.key = value;
            break;
        }
    }
    candidate.organization = firstStringValue(object, {QStringLiteral("organization"), QStringLiteral("organization_id"), QStringLiteral("org_id")});
    candidate.project = firstStringValue(object, {QStringLiteral("project"), QStringLiteral("project_id")});
    return candidate;
}

static QString envValue(const QStringList &names)
{
    const QProcessEnvironment env = QProcessEnvironment::systemEnvironment();
    for (const QString &name : names) {
        const QString value = env.value(name).trimmed();
        if (!value.isEmpty()) {
            return value;
        }
    }
    return {};
}

static qint64 jwtExpirySecs(const QString &jwt)
{
    const QStringList parts = jwt.split(QLatin1Char('.'));
    if (parts.size() < 2) {
        return 0;
    }
    QJsonParseError parseError;
    const QJsonDocument payload = QJsonDocument::fromJson(QByteArray::fromBase64(parts.at(1).toUtf8(), QByteArray::Base64UrlEncoding),
                                                          &parseError);
    if (parseError.error != QJsonParseError::NoError || !payload.isObject()) {
        return 0;
    }
    return static_cast<qint64>(payload.object().value(QStringLiteral("exp")).toDouble());
}

static QDateTime jwtExpiry(const QString &jwt)
{
    const qint64 expires = jwtExpirySecs(jwt);
    return expires > 0 ? QDateTime::fromSecsSinceEpoch(expires, QTimeZone::UTC) : QDateTime();
}

static bool jwtExpired(const QString &jwt)
{
    const QDateTime expiry = jwtExpiry(jwt);
    return expiry.isValid() && expiry <= QDateTime::currentDateTimeUtc();
}

// The Codex app's sign-in, of which there is one wherever its storage is,
// and Speecher's own in its helper profile.
static const QString codexSignIn = QStringLiteral("codex");
static const QString speecherSignIn = QStringLiteral("speecher");

static QString cliproxySignIn(const QString &directory, const QString &account)
{
    return QStringLiteral("cliproxy:codex:%1/%2").arg(directory, account);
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
    // Refresh straight against the OAuth token endpoint instead of spawning
    // the Codex CLI: `codex exec` pays CLI startup plus a full model request
    // just to trigger the same refresh_token grant.
    QLockFile lock(storage.lockPath());
    if (!lock.tryLock(refreshLockTimeoutMs(codexRefreshTimeoutMs()))) {
        return ProviderFailure{ProviderFailureKind::Timeout, QStringLiteral("Could not lock Codex credentials for refresh")};
    }

    QString error;
    const QByteArray original = storage.read(&error);
    if (!error.isEmpty()) return unavailable(error);
    QJsonObject root = QJsonDocument::fromJson(original).object();
    QJsonObject tokens = root.value(QStringLiteral("tokens")).toObject();
    if (!jwtExpired(tokens.value(QStringLiteral("access_token")).toString().trimmed())) {
        return std::nullopt;
    }
    const QString refreshToken = tokens.value(QStringLiteral("refresh_token")).toString().trimmed();
    if (refreshToken.isEmpty()) {
        return unavailable(QStringLiteral("Codex login cannot be refreshed; sign in with codex login"));
    }

    root.insert(QStringLiteral("last_refresh"), QDateTime::currentDateTimeUtc().toString(Qt::ISODate));
    if (!storage.canWrite(QJsonDocument(root).toJson(QJsonDocument::Compact), &error)) return unavailable(error);

    const QString overrideUrl = qEnvironmentVariable("SPEECHER_CODEX_TOKEN_URL");
    const OauthRefreshResult refreshed = CliProxyCredentials::oauthRefresh(
        overrideUrl.isEmpty() ? QStringLiteral("https://auth.openai.com/oauth/token") : overrideUrl,
        CliProxyCredentials::codexClientId(),
        refreshToken,
        QStringLiteral("openid profile email"),
        codexRefreshTimeoutMs());
    if (!refreshed.ok) {
        return ProviderFailure{refreshed.kind,
                               QStringLiteral("Could not refresh the Codex OAuth token: %1").arg(refreshed.error),
                               refreshed.httpStatus};
    }

    // A CLI login or logout can occur while the token request is in flight.
    // Leave its document intact and let the caller read the current login.
    const QByteArray current = storage.read(&error);
    if (!error.isEmpty()) return unavailable(error);
    const QJsonObject currentRoot = QJsonDocument::fromJson(current).object();
    if (!sameCodexLogin(root, currentRoot)) return std::nullopt;
    // Metadata and formatting edits do not supersede a rotated OAuth token.
    root = currentRoot;
    tokens = root.value(QStringLiteral("tokens")).toObject();

    tokens.insert(QStringLiteral("access_token"), refreshed.accessToken);
    if (!refreshed.refreshToken.isEmpty()) {
        tokens.insert(QStringLiteral("refresh_token"), refreshed.refreshToken);
    }
    if (!refreshed.idToken.isEmpty()) {
        tokens.insert(QStringLiteral("id_token"), refreshed.idToken);
    }
    root.insert(QStringLiteral("tokens"), tokens);
    root.insert(QStringLiteral("last_refresh"),
                QDateTime::currentDateTimeUtc().toString(Qt::ISODate));

    if (!storage.write(QJsonDocument(root).toJson(QJsonDocument::Compact), &error)) return unavailable(error);
    return std::nullopt;
}

static ApiKeyCandidate readCodexApiKeyCandidate(const CodexCredentialStorage &storage, QString *status)
{
    const QByteArray bytes = storage.read(status);
    if (!status->isEmpty()) return {};
    const QJsonObject root = QJsonDocument::fromJson(bytes).object();
    const QJsonValue apiKey = root.value(QStringLiteral("OPENAI_API_KEY"));
    ApiKeyCandidate candidate;
    if (apiKey.isString()) {
        candidate.key = apiKey.toString().trimmed();
    } else if (apiKey.isObject()) {
        candidate = objectApiKeyCandidate(apiKey.toObject());
    }
    if (candidate.organization.isEmpty()) {
        candidate.organization = firstStringValue(root, {QStringLiteral("OPENAI_ORG_ID"), QStringLiteral("OPENAI_ORGANIZATION")});
    }
    if (candidate.project.isEmpty()) {
        candidate.project = firstStringValue(root, {QStringLiteral("OPENAI_PROJECT_ID"), QStringLiteral("OPENAI_PROJECT")});
    }
    if (candidate.key.startsWith(QStringLiteral("sk-"))) {
        if (status) {
            *status = QStringLiteral("Codex API key found");
        }
        return candidate;
    }
    if (status) {
        *status = QStringLiteral("No Codex API key found");
    }
    return {};
}

static OpenAiAuth authFromCandidate(const ApiKeyCandidate &candidate, const QString &status)
{
    return {true,
            candidate.key,
            status,
            candidate.organization,
            candidate.project,
            QStringLiteral("https://api.openai.com/v1"),
            {},
            false};
}

static ApiKeyCandidate readEnvApiKey()
{
    ApiKeyCandidate candidate;
    candidate.key = envValue({QStringLiteral("OPENAI_API_KEY")});
    candidate.organization = envValue({QStringLiteral("OPENAI_ORG_ID"), QStringLiteral("OPENAI_ORGANIZATION")});
    candidate.project = envValue({QStringLiteral("OPENAI_PROJECT_ID"), QStringLiteral("OPENAI_PROJECT")});
    return candidate;
}

// signIn names the login for SignInExpiry. A missing message replaces the
// storage's own when there is no login to read.
static OpenAiAuth readCodexOauth(const CodexCredentialStorage &storage, bool refreshExpired,
                                 const QString &signIn = codexSignIn, const QString &missing = {})
{
    QString error;
    const QByteArray bytes = storage.read(&error);
    if (!error.isEmpty()) {
        return {false, {}, missing.isEmpty() ? error : missing, {}, {}, {}, {}, true};
    }
    const QJsonObject tokens = QJsonDocument::fromJson(bytes).object().value(QStringLiteral("tokens")).toObject();
    const QString accessToken = tokens.value(QStringLiteral("access_token")).toString().trimmed();
    SignInExpiry::record(signIn, jwtExpiry(accessToken));
    if (accessToken.isEmpty()) {
        return {false, {}, missing.isEmpty() ? QStringLiteral("The Codex app has no sign-in to reuse; sign in with codex login") : missing,
                {}, {}, {}, {}, true};
    }
    if (jwtExpired(accessToken)) {
        if (!refreshExpired) {
            return {false, {}, QStringLiteral("Codex OAuth token expired"), {}, {}, {}, {}, true};
        }

        if (const std::optional<ProviderFailure> failure = refreshCodexAuth(storage)) {
            return {false, {}, failure->message, {}, {}, {}, {}, true,
                    failure->kind, failure->httpStatus};
        }
        return readCodexOauth(storage, false, signIn, missing);
    }
    const QString accountId = tokens.value(QStringLiteral("account_id")).toString().trimmed();
    return {true,
            accessToken,
            QStringLiteral("Signed in with the Codex app"),
            {},
            {},
            QStringLiteral("https://chatgpt.com/backend-api/codex"),
            accountId,
            true};
}

OpenAiAuth OpenAiAuthProvider::resolve(bool refreshExpired) const
{
    QString status;
    if (m_mode == OpenAiAuthMode::CodexApiKey) {
        const CodexCredentialStorage storage;
        const ApiKeyCandidate codexKey = readCodexApiKeyCandidate(storage, &status);
        if (!codexKey.key.isEmpty()) {
            return authFromCandidate(codexKey, status);
        }
        return {false, {}, status, {}, {}, {}, {}, false};
    }
    if (m_mode == OpenAiAuthMode::CodexOauth && m_speecherProfile) {
        const QString profile = ChatGptProfile::path();
        if (profile.isEmpty()) {
            return {false, {}, signInMessage(ChatGptSignIn::Speecher), {}, {}, {}, {}, true};
        }
        return readCodexOauth(CodexCredentialStorage{profile}, refreshExpired, speecherSignIn, signInMessage(ChatGptSignIn::Speecher));
    }
    if (m_mode == OpenAiAuthMode::CodexOauth) {
        return readCodexOauth(CodexCredentialStorage{}, refreshExpired);
    }
    if (m_mode == OpenAiAuthMode::Env) {
        const ApiKeyCandidate envKey = readEnvApiKey();
        if (envKey.key.startsWith(QStringLiteral("sk-"))) {
            OpenAiAuth auth = authFromCandidate(envKey, QStringLiteral("OPENAI_API_KEY found"));
            auth.endpointBase = QStringLiteral("https://api.openai.com/v1");
            return auth;
        }
        return {false, {}, QStringLiteral("OPENAI_API_KEY not found"), {}, {}, {}, {}, false};
    }
    if (m_mode == OpenAiAuthMode::Cliproxy) {
        // Remote proxy: authenticate with the CLI Proxy API server key; the
        // server picks the account and refreshes its own oauth tokens.
        if (!m_cliproxyBaseUrl.isEmpty()) {
            if (m_cliproxyApiKey.isEmpty()) {
                return {false, {}, QStringLiteral("CLI Proxy API key is not set (cliproxy/apiKey)"), {}, {}, {}, {},
                        false};
            }
            return {true,
                    m_cliproxyApiKey,
                    QStringLiteral("Using CLI Proxy API at %1").arg(m_cliproxyBaseUrl),
                    {},
                    {},
                    endpointApiBase(m_cliproxyBaseUrl),
                    {},
                    false};
        }
        const CliProxyCredentialResult credentials = refreshExpired
            ? CliProxyCredentials::loadWithRefresh(m_cliproxyDir, QStringLiteral("codex"),
                                                   m_cliproxyAccount)
            : CliProxyCredentials::load(m_cliproxyDir, QStringLiteral("codex"), m_cliproxyAccount);
        SignInExpiry::record(cliproxySignIn(m_cliproxyDir, m_cliproxyAccount), credentials.expiresAt);
        if (!credentials.ok) {
            return {false, {}, credentials.error, {}, {}, {}, {}, true,
                    credentials.kind, credentials.httpStatus};
        }
        return {true,
                credentials.accessToken,
                QStringLiteral("CLI Proxy API Codex token found"),
                {},
                {},
                QStringLiteral("https://chatgpt.com/backend-api/codex"),
                credentials.accountId,
                true};
    }
    if (m_mode == OpenAiAuthMode::Settings) {
        const QString apiKey = m_secretStore ? m_secretStore->apiKey() : m_settingsApiKey;
        if (apiKey.startsWith(QStringLiteral("sk-"))) {
            return {true,
                    apiKey,
                    m_secretStore ? m_secretStore->status() : m_settingsStatus,
                    {},
                    {},
                    QStringLiteral("https://api.openai.com/v1"),
                    {},
                    false};
        }
        return {false, {}, QStringLiteral("Settings API key not found"), {}, {}, {}, {}, false};
    }

    const OpenAiAuth signIn{.status = QStringLiteral("Sign in to ChatGPT on Models.")};
    if (m_mode == OpenAiAuthMode::ChatGpt) {
        return signIn;
    }
    const ApiKeyCandidate envKey = readEnvApiKey();
    if (envKey.key.startsWith(QStringLiteral("sk-"))) {
        OpenAiAuth auth = authFromCandidate(envKey, QStringLiteral("OPENAI_API_KEY found"));
        auth.endpointBase = QStringLiteral("https://api.openai.com/v1");
        auth.source = OpenAiAuthMode::Env;
        return auth;
    }
    const QString settingsApiKey = m_secretStore ? m_secretStore->apiKey() : m_settingsApiKey;
    if (settingsApiKey.startsWith(QStringLiteral("sk-"))) {
        OpenAiAuth auth{true,
                        settingsApiKey,
                        m_secretStore ? m_secretStore->status() : m_settingsStatus,
                        {},
                        {},
                        QStringLiteral("https://api.openai.com/v1"),
                        {},
                        false};
        auth.source = OpenAiAuthMode::Settings;
        return auth;
    }
    return signIn;
}

bool OpenAiAuthProvider::codexOauthExpiredAsLastRead() const
{
    if (m_mode == OpenAiAuthMode::CodexOauth) {
        return SignInExpiry::lapsed(m_speecherProfile ? speecherSignIn : codexSignIn);
    }
    return m_mode == OpenAiAuthMode::Cliproxy && m_cliproxyBaseUrl.isEmpty()
        && SignInExpiry::lapsed(cliproxySignIn(m_cliproxyDir, m_cliproxyAccount));
}

OpenAiAuthStatus OpenAiAuthProvider::status() const
{
    const OpenAiAuth auth = resolve(false);
    if (!auth.status.isEmpty()) {
        return {auth.status, auth.ok, auth.source};
    }
    return {auth.ok ? QStringLiteral("Signed in") : QStringLiteral("Not signed in"), auth.ok, auth.source};
}

} // namespace speecher
