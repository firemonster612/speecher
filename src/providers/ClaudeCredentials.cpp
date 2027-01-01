#include "providers/ClaudeCredentials.h"

#include "core/CliToolDiscovery.h"
#include "core/ProviderReadiness.h"
#include "providers/ClaudeCredentialStorage.h"
#include "providers/ClaudeGrant.h"
#include "providers/CredentialLocks.h"

#include <QDebug>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMutex>
#include <QMutexLocker>
#include <QProcess>
#include <QRegularExpression>
#include <QStandardPaths>
#include <QTimeZone>

namespace speecher {

namespace {

// As Claude Code renews its sign-in.
constexpr int renewalLeadSeconds = 5 * 60;
constexpr int tokenTimeoutMs = 30000;
constexpr int saveLockTimeoutMs = 10000;
const QString oauthKey = QStringLiteral("claudeAiOauth");

bool runsOutWithin(const ClaudeCredentialResult &login, int seconds)
{
    return login.expiresAt.isValid() && login.expiresAt <= QDateTime::currentDateTimeUtc().addSecs(seconds);
}

bool renewalDue(const ClaudeCredentialResult &login)
{
    return !login.refreshToken.isEmpty() && runsOutWithin(login, renewalLeadSeconds);
}

QString signInHelp(const QString &path)
{
    return claudeSignInHelp(path == ClaudeCredentials::ownPath() ? SignInMethod::Speecher : SignInMethod::Cli);
}

ClaudeCredentialResult readCredentials(ClaudeCredentialStorage &storage, const QString &path)
{
    const QJsonObject oauth = QJsonDocument::fromJson(storage.read()).object().value(oauthKey).toObject();
    ClaudeCredentialResult result;
    result.accessToken = oauth.value(QStringLiteral("accessToken")).toString();
    result.refreshToken = oauth.value(QStringLiteral("refreshToken")).toString();
    if (const QJsonValue expires = oauth.value(QStringLiteral("expiresAt")); expires.isDouble()) {
        result.expiresAt = QDateTime::fromMSecsSinceEpoch(expires.toInteger(), QTimeZone::UTC);
    }
    for (const QJsonValue &scope : oauth.value(QStringLiteral("scopes")).toArray()) {
        result.scopes << scope.toString();
    }
    result.ok = !result.accessToken.isEmpty() && !runsOutWithin(result, 0);
    if (!result.ok) {
        result.error = signInHelp(path);
        result.kind = ProviderFailureKind::Authentication;
    }
    return result;
}

// What Claude Code asks for: everything it uses for a sign-in that may run
// models. 2.1.358 added the last scope, and its own sign-in keeps it.
QString refreshScope(const QStringList &stored, bool own)
{
    if (!stored.isEmpty() && !stored.contains(QStringLiteral("user:inference"))) return stored.join(QLatin1Char(' '));
    return own ? claudeScopes : claudeScopes + QStringLiteral(" user:plugins");
}

QJsonObject withTokens(QJsonObject oauth, const OauthRefreshResult &tokens, const QString &askedScope)
{
    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    oauth.insert(QStringLiteral("accessToken"), tokens.accessToken);
    if (!tokens.refreshToken.isEmpty()) oauth.insert(QStringLiteral("refreshToken"), tokens.refreshToken);
    oauth.insert(QStringLiteral("expiresAt"), now + tokens.expiresIn * 1000LL);
    const QString scope = tokens.scope.isEmpty() ? askedScope : tokens.scope;
    oauth.insert(QStringLiteral("scopes"),
                 QJsonArray::fromStringList(scope.split(QLatin1Char(' '), Qt::SkipEmptyParts)));
    // The old refresh token's end says nothing of the new one's.
    oauth.remove(QStringLiteral("refreshTokenExpiresAt"));
    if (tokens.refreshExpiresIn > 0) {
        oauth.insert(QStringLiteral("refreshTokenExpiresAt"), now + tokens.refreshExpiresIn * 1000);
    }
    return oauth;
}

// Replaces only the sign-in, and only the one that was renewed: the rest of
// the document, such as MCP servers' sign-ins, is Claude Code's.
bool saveRenewed(ClaudeCredentialStorage &storage, const QString &before, const OauthRefreshResult &tokens,
                 const QString &askedScope, QString *error)
{
    DirectoryLock lock(storage.saveLocks());
    if (!lock.lock(saveLockTimeoutMs)) {
        *error = QStringLiteral("Claude Code is saving its sign-in");
        return false;
    }
    QJsonObject root = QJsonDocument::fromJson(storage.read()).object();
    const QJsonObject oauth = root.value(oauthKey).toObject();
    if (oauth.value(QStringLiteral("refreshToken")).toString() != before) {
        *error = QStringLiteral("the sign-in changed meanwhile");
        return false;
    }
    root.insert(oauthKey, withTokens(oauth, tokens, askedScope));
    return storage.write(QJsonDocument(root).toJson(QJsonDocument::Compact), error);
}

} // namespace

QString ClaudeCredentials::installedVersion()
{
    const QString executable = CliToolDiscovery::claudeCodeExecutable();
    if (executable.isEmpty()) {
        return {};
    }

    const QFileInfo executableInfo(executable);
    struct VersionCacheEntry {
        QDateTime modified;
        QString version;
    };
    static QHash<QString, VersionCacheEntry> cache;
    static QMutex cacheMutex;
    const QMutexLocker cacheLock(&cacheMutex);
    const QString cacheKey = executableInfo.absoluteFilePath();
    const QDateTime modified = executableInfo.lastModified();
    const auto cached = cache.constFind(cacheKey);
    if (cached != cache.cend() && cached->modified == modified) {
        return cached->version;
    }

    static const QRegularExpression versionPattern(QStringLiteral("\\b\\d+\\.\\d+\\.\\d+(?:[-+][A-Za-z0-9._-]+)?\\b"));
    const QString version = [&] {
        const QRegularExpressionMatch pathMatch = versionPattern.match(executableInfo.fileName());
        if (pathMatch.hasMatch()) {
            return pathMatch.captured(0);
        }

        QProcess process;
        process.setProgram(executable);
        process.setArguments({QStringLiteral("--version")});
        process.start();
        if (!process.waitForStarted(1000)) {
            return QString();
        }
        if (!process.waitForFinished(2000)) {
            process.kill();
            process.waitForFinished(1000);
            return QString();
        }
        if (process.exitStatus() != QProcess::NormalExit || process.exitCode() != 0) {
            return QString();
        }

        const QString output = QString::fromUtf8(
            process.readAllStandardOutput() + process.readAllStandardError());
        const QRegularExpressionMatch outputMatch = versionPattern.match(output);
        return outputMatch.hasMatch() ? outputMatch.captured(0) : QString();
    }();
    cache.insert(cacheKey, {modified, version});
    return version;
}

QString ClaudeCredentials::ownPath()
{
    return QDir(QStandardPaths::writableLocation(QStandardPaths::AppConfigLocation))
        .filePath(QStringLiteral("claude-account.json"));
}

ClaudeCredentialResult ClaudeCredentials::load(const QString &path, bool refresh)
{
    const bool own = path == ownPath();
    // Claude Code uses this token before any it stored.
    if (const QString token = qEnvironmentVariable("CLAUDE_CODE_OAUTH_TOKEN"); !own && !token.isEmpty()) {
        ClaudeCredentialResult result;
        result.ok = true;
        result.accessToken = token;
        return result;
    }
    ClaudeCredentialStorage storage(path);
    ClaudeCredentialResult result = readCredentials(storage, path);
    if (!refresh || !renewalDue(result)) return result;

    DirectoryLock lock(storage.refreshLocks());
    const bool locked = lock.lock(refreshLockTimeoutMs(tokenTimeoutMs));
    // Whoever held the lock has likely renewed it.
    result = readCredentials(storage, path);
    if (!renewalDue(result) || (!locked && result.ok)) return result;
    if (!locked) {
        result.error = QStringLiteral("Could not lock the Claude sign-in for renewal.");
        result.kind = ProviderFailureKind::Timeout;
        return result;
    }

    const QString codesClientId = qEnvironmentVariable("CLAUDE_CODE_OAUTH_CLIENT_ID");
    const QString clientId = own || codesClientId.isEmpty() ? claudeOauthClientId : codesClientId;
    const QString scope = refreshScope(result.scopes, own);
    const OauthRefreshResult renewed = refreshClaudeToken(result.refreshToken, clientId, scope, tokenTimeoutMs);
    if (!renewed.ok) {
        // The token may have minutes left, or someone may have signed in again.
        result = readCredentials(storage, path);
        if (result.ok) return result;
        if (renewed.kind != ProviderFailureKind::Authentication) {
            result.error = QStringLiteral("Could not renew the Claude sign-in: %1").arg(renewed.error);
        }
        result.kind = renewed.kind;
        result.httpStatus = renewed.httpStatus;
        return result;
    }
    QString error;
    if (!saveRenewed(storage, result.refreshToken, renewed, scope, &error)) {
        qWarning().noquote() << "could not save the renewed Claude sign-in:" << error;
        // Someone signed in again meanwhile.
        const ClaudeCredentialResult current = readCredentials(storage, path);
        if (current.ok && current.refreshToken != result.refreshToken) return current;
    }
    result.ok = true;
    result.accessToken = renewed.accessToken;
    if (!renewed.refreshToken.isEmpty()) result.refreshToken = renewed.refreshToken;
    result.expiresAt = QDateTime::currentDateTimeUtc().addSecs(renewed.expiresIn);
    return result;
}

SignInDocument ClaudeCredentials::exchangeCode(const QString &code, const QString &state,
                                               const QString &codeVerifier, quint16 port)
{
    const OauthRefreshResult tokens = exchangeClaudeCode(code, state, codeVerifier, port, tokenTimeoutMs);
    if (!tokens.ok) {
        return {.failure = ProviderFailure{tokens.kind, QStringLiteral("Claude sign-in failed: %1").arg(tokens.error),
                                           tokens.httpStatus}};
    }
    const QJsonObject root{{oauthKey, withTokens({}, tokens, claudeScopes)}};
    return {.bytes = QJsonDocument(root).toJson(QJsonDocument::Compact)};
}

std::optional<ProviderFailure> ClaudeCredentials::save(const QByteArray &login)
{
    QString error;
    if (!ClaudeCredentialStorage(ownPath()).write(login, &error)) {
        return ProviderFailure{ProviderFailureKind::Unavailable, error};
    }
    return std::nullopt;
}

bool ClaudeCredentials::signOut()
{
    return !QFile::exists(ownPath()) || QFile::remove(ownPath());
}

} // namespace speecher
