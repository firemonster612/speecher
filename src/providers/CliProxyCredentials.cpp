#include "providers/CliProxyCredentials.h"

#include "providers/OauthTokenRequest.h"

#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLockFile>
#include <QSaveFile>

#include <optional>

namespace speecher {
namespace {

// The same public OAuth clients the CLIs themselves use; only the
// refresh_token grant is exercised, never a login.
constexpr auto codexOauthClientId = "app_EMoamEEZ73f0CkXaXp7hrann";
constexpr int accountRefreshTimeoutMs = 10000;

QString refreshTokenUrl(const QString &type)
{
    if (type == QStringLiteral("claude")) {
        const QString override = qEnvironmentVariable("SPEECHER_CLIPROXY_CLAUDE_TOKEN_URL");
        return override.isEmpty() ? QStringLiteral("https://platform.claude.com/v1/oauth/token") : override;
    }
    const QString override = qEnvironmentVariable("SPEECHER_CLIPROXY_CODEX_TOKEN_URL");
    return override.isEmpty() ? QStringLiteral("https://auth.openai.com/oauth/token") : override;
}

QJsonObject readAccountObject(const QString &directory, const QString &fileName)
{
    QFile file(QDir(directory).filePath(fileName));
    if (!file.open(QIODevice::ReadOnly)) {
        return {};
    }
    return QJsonDocument::fromJson(file.readAll()).object();
}

QString accountLabel(const QString &fileName, const QString &type)
{
    QString label = fileName;
    label.remove(0, type.size() + 1);
    label.chop(QStringLiteral(".json").size());
    return label;
}

QDateTime accountExpiry(const QJsonObject &account)
{
    return QDateTime::fromString(account.value(QStringLiteral("expired")).toString(), Qt::ISODate);
}

bool accountExpired(const QJsonObject &account)
{
    const QDateTime expiry = accountExpiry(account);
    return expiry.isValid() && expiry <= QDateTime::currentDateTimeUtc();
}

CliProxyCredentialResult accountToken(const QJsonObject &account)
{
    return {true,
            account.value(QStringLiteral("access_token")).toString().trimmed(),
            account.value(QStringLiteral("account_id")).toString(),
            {},
            ProviderFailureKind::Unavailable,
            0,
            accountExpiry(account)};
}

QString accountValidationError(const QString &directory,
                               const QString &type,
                               const QString &fileName,
                               const QJsonObject &account)
{
    if (account.isEmpty()) {
        return QStringLiteral("Could not read CLI Proxy API account %1 in %2").arg(fileName, directory);
    }
    if (account.value(QStringLiteral("type")).toString() != type) {
        return QStringLiteral("CLI Proxy API account %1 is not a %2 account").arg(fileName, type);
    }
    if (account.value(QStringLiteral("disabled")).toBool()) {
        return QStringLiteral("CLI Proxy API account %1 is disabled").arg(fileName);
    }
    if (account.value(QStringLiteral("access_token")).toString().trimmed().isEmpty()) {
        return QStringLiteral("No access token in CLI Proxy API account %1").arg(fileName);
    }
    const QString expiredValue = account.value(QStringLiteral("expired")).toString();
    if (!expiredValue.isEmpty() && !QDateTime::fromString(expiredValue, Qt::ISODate).isValid()) {
        return QStringLiteral("Could not parse expiry \"%1\" in CLI Proxy API account %2").arg(expiredValue, fileName);
    }
    return {};
}

QString resolveAccountFileName(const QString &directory,
                               const QString &type,
                               const QString &fileName,
                               QString *error)
{
    if (!fileName.isEmpty()) {
        return fileName;
    }
    const QList<CliProxyAccount> accounts = CliProxyCredentials::listAccounts(directory, type);
    if (accounts.size() == 1) {
        return accounts.first().fileName;
    }
    if (error) {
        *error = accounts.isEmpty()
            ? QStringLiteral("No CLI Proxy API %1 accounts found in %2").arg(type, directory)
            : QStringLiteral("Multiple CLI Proxy API %1 accounts found; choose one on Models").arg(type);
    }
    return {};
}

// Why the refresh failed, or nothing once the account file is current.
std::optional<ProviderFailure> refreshAccountFile(const QString &directory,
                                                  const QString &type,
                                                  const QString &fileName,
                                                  const QJsonObject &account)
{
    const auto unavailable = [](const QString &message) {
        return ProviderFailure{ProviderFailureKind::Unavailable, message};
    };
    const QString refreshToken = account.value(QStringLiteral("refresh_token")).toString().trimmed();
    if (refreshToken.isEmpty()) {
        return unavailable(QStringLiteral("CLI Proxy API account %1 has no refresh token; sign in again through CLI Proxy API").arg(fileName));
    }

    const OauthRefreshResult refreshed = CliProxyCredentials::oauthRefresh(
        refreshTokenUrl(type),
        type == QStringLiteral("claude") ? CliProxyCredentials::claudeClientId()
                                         : CliProxyCredentials::codexClientId(),
        refreshToken,
        type == QStringLiteral("codex") ? QStringLiteral("openid profile email") : QString(),
        accountRefreshTimeoutMs);
    if (!refreshed.ok) {
        return ProviderFailure{refreshed.kind,
                               QStringLiteral("Could not refresh the CLI Proxy API %1 token: %2").arg(type, refreshed.error),
                               refreshed.httpStatus};
    }

    // The request above can be outstanding for seconds while CLI Proxy API —
    // which owns these files and does not share this lock protocol — rewrites
    // or removes the account. Apply the rotated tokens to the document as it
    // is NOW, never to the pre-request snapshot: writing that snapshot back
    // would re-enable a disabled account, resurrect a deleted one, or clobber
    // a replaced login. The native Claude and Codex paths follow this same
    // re-read-before-save rule.
    if (!QFileInfo::exists(QDir(directory).filePath(fileName))) {
        return unavailable(QStringLiteral("CLI Proxy API account %1 was removed during refresh").arg(fileName));
    }
    QJsonObject current = readAccountObject(directory, fileName);
    if (current.value(QStringLiteral("refresh_token")).toString().trimmed() != refreshToken) {
        // Another writer replaced the login mid-refresh. Its document wins;
        // the rotation belongs to a superseded login. Report success without
        // writing so the caller reads the current file.
        return std::nullopt;
    }
    QJsonObject updated = current;
    updated.insert(QStringLiteral("access_token"), refreshed.accessToken);
    if (!refreshed.refreshToken.isEmpty()) {
        updated.insert(QStringLiteral("refresh_token"), refreshed.refreshToken);
    }
    if (!refreshed.idToken.isEmpty()) {
        updated.insert(QStringLiteral("id_token"), refreshed.idToken);
    }
    const QDateTime now = QDateTime::currentDateTimeUtc();
    updated.insert(QStringLiteral("expired"), now.addSecs(refreshed.expiresIn).toString(Qt::ISODate));
    updated.insert(QStringLiteral("last_refresh"), now.toString(Qt::ISODate));

    QSaveFile file(QDir(directory).filePath(fileName));
    const QString writeError = QStringLiteral("Could not write refreshed CLI Proxy API account %1").arg(fileName);
    if (!file.open(QIODevice::WriteOnly)) {
        return unavailable(writeError);
    }
    file.write(QJsonDocument(updated).toJson());
    if (!file.commit()) {
        return unavailable(writeError);
    }
    return std::nullopt;
}

} // namespace

QString CliProxyCredentials::claudeClientId()
{
    return QString::fromLatin1(claudeOauthClientId);
}

QString CliProxyCredentials::codexClientId()
{
    return QString::fromLatin1(codexOauthClientId);
}

OauthRefreshResult CliProxyCredentials::oauthRefresh(const QString &tokenUrl,
                                                     const QString &clientId,
                                                     const QString &refreshToken,
                                                     const QString &scope,
                                                     int timeoutMs)
{
    OauthRefreshResult result;
    const HttpResult reply = postTokenRefresh(tokenUrl, clientId, refreshToken,
                                              scope.isEmpty() ? std::nullopt : std::optional(scope), timeoutMs);
    if (reply.timedOut) {
        result.error = QStringLiteral("the token endpoint timed out");
        result.kind = ProviderFailureKind::Timeout;
        return result;
    }
    const QJsonObject response = QJsonDocument::fromJson(reply.body).object();
    result.accessToken = response.value(QStringLiteral("access_token")).toString().trimmed();
    if (!reply.error.isEmpty() || result.accessToken.isEmpty()) {
        const QJsonValue errorValue = response.value(QStringLiteral("error"));
        const QString detail = errorValue.isObject()
            ? errorValue.toObject().value(QStringLiteral("message")).toString()
            : errorValue.toString();
        result.error = detail.isEmpty() ? QStringLiteral("the token endpoint rejected the refresh") : detail;
        result.httpStatus = reply.status;
        result.kind = refreshFailureKind(reply, response);
        return result;
    }
    result.refreshToken = response.value(QStringLiteral("refresh_token")).toString().trimmed();
    result.idToken = response.value(QStringLiteral("id_token")).toString().trimmed();
    bool expiresInValid = false;
    const int expiresIn = response.value(QStringLiteral("expires_in")).toVariant().toInt(&expiresInValid);
    result.expiresIn = expiresInValid ? expiresIn : 3600;
    result.ok = true;
    return result;
}

bool CliProxyCredentials::accountNeedsRefresh(const QString &directory, const QString &type, const QString &fileName)
{
    const QString resolved = resolveAccountFileName(directory, type, fileName, nullptr);
    if (resolved.isEmpty()) {
        return false;
    }
    return accountExpired(readAccountObject(directory, resolved));
}

CliProxyCredentialResult CliProxyCredentials::loadWithRefresh(const QString &directory,
                                                              const QString &type,
                                                              const QString &fileName)
{
    QString resolveError;
    const QString resolved = resolveAccountFileName(directory, type, fileName, &resolveError);
    if (resolved.isEmpty()) {
        return {false, {}, {}, resolveError};
    }
    QJsonObject account = readAccountObject(directory, resolved);
    const QString initialError = accountValidationError(directory, type, resolved, account);
    if (!initialError.isEmpty()) {
        return {false, {}, {}, initialError, ProviderFailureKind::Unavailable, 0, accountExpiry(account)};
    }
    if (!accountExpired(account)) {
        return accountToken(account);
    }

    QLockFile lock(QDir(directory).filePath(resolved) + QStringLiteral(".lock"));
    if (!lock.tryLock(refreshLockTimeoutMs(accountRefreshTimeoutMs))) {
        return {false, {}, {}, QStringLiteral("Could not lock CLI Proxy API account %1 for refresh").arg(resolved),
                ProviderFailureKind::Timeout, 0, accountExpiry(account)};
    }
    account = readAccountObject(directory, resolved);
    const QString lockedError = accountValidationError(directory, type, resolved, account);
    if (!lockedError.isEmpty()) {
        return {false, {}, {}, lockedError, ProviderFailureKind::Unavailable, 0, accountExpiry(account)};
    }
    if (!accountExpired(account)) {
        return accountToken(account);
    }
    if (const std::optional<ProviderFailure> failure = refreshAccountFile(directory, type, resolved, account)) {
        return {false, {}, {}, failure->message, failure->kind, failure->httpStatus, accountExpiry(account)};
    }
    return load(directory, type, resolved);
}

QList<CliProxyAccount> CliProxyCredentials::listAccounts(const QString &directory, const QString &type)
{
    QList<CliProxyAccount> accounts;
    const QStringList fileNames = QDir(directory).entryList({type + QStringLiteral("-*.json")}, QDir::Files, QDir::Name);
    for (const QString &fileName : fileNames) {
        const QJsonObject account = readAccountObject(directory, fileName);
        if (account.value(QStringLiteral("type")).toString() != type) {
            continue;
        }
        accounts.append({fileName, accountLabel(fileName, type), account.value(QStringLiteral("disabled")).toBool(),
                         accountExpired(account), accountValidationError(directory, type, fileName, account)});
    }
    return accounts;
}

CliProxyCredentialResult CliProxyCredentials::load(const QString &directory, const QString &type, const QString &fileName)
{
    QString resolveError;
    const QString resolved = resolveAccountFileName(directory, type, fileName, &resolveError);
    if (resolved.isEmpty()) {
        return {false, {}, {}, resolveError};
    }
    const QJsonObject account = readAccountObject(directory, resolved);
    const QString validationError = accountValidationError(directory, type, resolved, account);
    if (!validationError.isEmpty()) {
        return {false, {}, {}, validationError, ProviderFailureKind::Unavailable, 0, accountExpiry(account)};
    }
    // CLI Proxy API and Speecher may both refresh these rotating tokens. The
    // refresh path serializes its read-network-write sequence with the account lock.
    if (accountExpired(account)) {
        return {false, {}, {},
                QStringLiteral("CLI Proxy API token for %1 is expired; run CLI Proxy API to refresh it").arg(resolved),
                ProviderFailureKind::Unavailable, 0, accountExpiry(account)};
    }
    return accountToken(account);
}

} // namespace speecher
