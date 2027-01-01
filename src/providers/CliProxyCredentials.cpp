#include "providers/CliProxyCredentials.h"

#include "providers/AntigravityGrant.h"
#include "providers/ClaudeGrant.h"
#include "providers/CodexGrant.h"
#include "providers/CredentialLocks.h"

#include <QDateTime>
#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSaveFile>
#include <QTimeZone>

#include <optional>

namespace speecher {
namespace {

constexpr int accountRefreshTimeoutMs = 10000;

QJsonObject readAccountObject(const QString &directory, const QString &fileName)
{
    QFile file(QDir(directory).filePath(fileName));
    if (!file.open(QIODevice::ReadOnly)) {
        return {};
    }
    return QJsonDocument::fromJson(file.readAll()).object();
}

const QString antigravityType = QStringLiteral("antigravity");

bool isAntigravity(const QJsonObject &account)
{
    return account.value(QStringLiteral("type")).toString() == antigravityType;
}

// Files without an email are named for their account.
QString accountLabel(const QString &fileName, const QString &type, const QJsonObject &account)
{
    const QString email = account.value(QStringLiteral("email")).toString();
    if (!email.isEmpty()) return email;
    const QString prefix = type + QLatin1Char('-');
    return fileName.startsWith(prefix) ? fileName.sliced(prefix.size()).chopped(QStringLiteral(".json").size()) : fileName;
}

// A date, or seconds or milliseconds since 1970.
QDateTime timeValue(const QJsonValue &value)
{
    bool number = value.isDouble();
    const qint64 since = number ? value.toInteger() : value.toString().trimmed().toLongLong(&number);
    if (!number) return QDateTime::fromString(value.toString().trimmed(), Qt::ISODate);
    if (since <= 0) return {};
    return QDateTime::fromMSecsSinceEpoch(since > 1'000'000'000'000 ? since : since * 1000, QTimeZone::UTC);
}

// As CLI Proxy API finds it: in the token where it is a JWT, then in the file.
QDateTime accountExpiry(const QJsonObject &account)
{
    if (const QDateTime expiry = jwtExpiry(account.value(QStringLiteral("access_token")).toString().trimmed()); expiry.isValid()) {
        return expiry;
    }
    for (const char *key : {"expired", "expire", "expires_at", "expiresAt", "expiry", "expires"}) {
        if (const QDateTime expiry = timeValue(account.value(QLatin1String(key))); expiry.isValid()) return expiry;
    }
    const qint64 seconds = account.value(QStringLiteral("expires_in")).toInteger();
    const QDateTime issued = timeValue(account.value(QStringLiteral("timestamp")));
    return seconds > 0 && issued.isValid() ? issued.addSecs(seconds) : QDateTime();
}

bool runsOutWithin(const QJsonObject &account, int seconds)
{
    const QDateTime expiry = accountExpiry(account);
    return expiry.isValid() && expiry <= QDateTime::currentDateTimeUtc().addSecs(seconds);
}

// CLI Proxy API renews a Google token half an hour before its hour is up.
bool renewalDue(const QJsonObject &account)
{
    return runsOutWithin(account, isAntigravity(account) ? antigravityRenewalLeadSeconds : 0);
}

// A Google account renews its token every hour, so one that can isn't expired.
bool accountExpired(const QJsonObject &account)
{
    return runsOutWithin(account, 0)
        && !(isAntigravity(account) && !account.value(QStringLiteral("refresh_token")).toString().isEmpty());
}

CliProxyCredentialResult accountToken(const QJsonObject &account)
{
    return {true,
            account.value(QStringLiteral("access_token")).toString().trimmed(),
            account.value(QStringLiteral("account_id")).toString(),
            {},
            ProviderFailureKind::Unavailable,
            0,
            accountExpiry(account),
            account};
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
    if (!expiredValue.isEmpty() && !accountExpiry(account).isValid()) {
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
    const QList<CliProxyAccount> accounts = CliProxyCredentials::listAccounts(directory).value(type);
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

OauthRefreshResult refreshTokens(const QString &type, const QString &refreshToken, const QJsonObject &account)
{
    if (type == antigravityType) {
        return refreshAntigravityToken(refreshToken, antigravityClient(account), accountRefreshTimeoutMs);
    }
    if (type == QStringLiteral("claude")) {
        return refreshClaudeToken(refreshToken, claudeOauthClientId, claudeScopes, accountRefreshTimeoutMs);
    }
    return refreshCodexAccountToken(refreshToken, accountRefreshTimeoutMs);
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

    const OauthRefreshResult refreshed = refreshTokens(type, refreshToken, account);
    if (!refreshed.ok) {
        return ProviderFailure{refreshed.kind,
                               QStringLiteral("Could not refresh the CLI Proxy API %1 token: %2").arg(type, refreshed.error),
                               refreshed.httpStatus};
    }

    // The request above can be outstanding for seconds while CLI Proxy API —
    // which owns these files and locks only Codex ones — rewrites or removes
    // the account. Apply the rotated tokens to the document as it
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
    if (type == antigravityType) {
        updated.insert(QStringLiteral("expires_in"), refreshed.expiresIn);
        updated.insert(QStringLiteral("timestamp"), now.toMSecsSinceEpoch());
    }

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
    if (!renewalDue(account)) {
        return accountToken(account);
    }

    const QString path = QFileInfo(QDir(directory).filePath(resolved)).canonicalFilePath();
    if (path.isEmpty()) { // Removed since it was read.
        return {false, {}, {}, accountValidationError(directory, type, resolved, {})};
    }
    FileLock lock(path + QStringLiteral(".lock"));
    if (!lock.lock(refreshLockTimeoutMs(accountRefreshTimeoutMs))) {
        return {false, {}, {}, QStringLiteral("Could not lock CLI Proxy API account %1 for refresh").arg(resolved),
                ProviderFailureKind::Timeout, 0, accountExpiry(account)};
    }
    account = readAccountObject(directory, resolved);
    const QString lockedError = accountValidationError(directory, type, resolved, account);
    if (!lockedError.isEmpty()) {
        return {false, {}, {}, lockedError, ProviderFailureKind::Unavailable, 0, accountExpiry(account)};
    }
    if (!renewalDue(account)) {
        return accountToken(account);
    }
    if (const std::optional<ProviderFailure> failure = refreshAccountFile(directory, type, resolved, account)) {
        // Renewing early may fail while the token still works.
        if (!runsOutWithin(account, 0)) {
            return accountToken(account);
        }
        return {false, {}, {}, failure->message, failure->kind, failure->httpStatus, accountExpiry(account)};
    }
    return load(directory, type, resolved);
}

CliProxyAccounts CliProxyCredentials::listAccounts(const QString &directory)
{
    CliProxyAccounts byType;
    // As CLI Proxy API finds them: in folders too, and by the type inside.
    QStringList fileNames;
    for (QDirIterator files(directory, {QStringLiteral("*.json")}, QDir::Files, QDirIterator::Subdirectories); files.hasNext();) {
        fileNames.append(QDir(directory).relativeFilePath(files.next()));
    }
    fileNames.sort();
    for (const QString &fileName : fileNames) {
        const QJsonObject account = readAccountObject(directory, fileName);
        const QString type = account.value(QStringLiteral("type")).toString();
        if (type.isEmpty()) continue;
        byType[type].append({fileName, accountLabel(fileName, type, account), account.value(QStringLiteral("disabled")).toBool(),
                         accountExpired(account), accountValidationError(directory, type, fileName, account)});
    }
    // One email may have an account in each of its organizations.
    for (QList<CliProxyAccount> &accounts : byType) {
        QHash<QString, int> emails;
        for (const auto &account : std::as_const(accounts)) ++emails[account.label];
        for (auto &account : accounts) {
            if (emails.value(account.label) > 1) account.label += QStringLiteral(" (%1)").arg(account.fileName);
        }
    }
    return byType;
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
                ProviderFailureKind::Unavailable, 0, accountExpiry(account), account};
    }
    return accountToken(account);
}

} // namespace speecher
