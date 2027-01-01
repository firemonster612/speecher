#include "providers/CodexGrant.h"

#include <QDateTime>
#include <QSysInfo>
#include <QTimeZone>

namespace speecher {
namespace {

constexpr int renewalLeadSeconds = 5 * 60;
constexpr int renewalIntervalDays = 8;
const QString clientId = QStringLiteral("app_EMoamEEZ73f0CkXaXp7hrann");
const QString tokenUrl = QStringLiteral("https://auth.openai.com/oauth/token");
// Codex's user agent, as of the release cmake/CodexAppServer.cmake bundles.
const QString userAgent = QStringLiteral("codex_cli_rs/0.177.3 (%1 %2; %3) unknown")
                              .arg(QSysInfo::productType(), QSysInfo::productVersion(), QSysInfo::currentCpuArchitecture());
const QString provenanceKey = QStringLiteral("oauth_provenance");

QString issuerUrl(const QJsonObject &provenance)
{
    QString issuer = provenance.value(QStringLiteral("issuer")).toString();
    while (issuer.endsWith(QLatin1Char('/'))) issuer.chop(1);
    return issuer + QStringLiteral("/oauth/token");
}

QString endpoint(const QJsonObject &tokens)
{
    const QJsonObject provenance = tokens.value(provenanceKey).toObject();
    return qEnvironmentVariable("CODEX_REFRESH_TOKEN_URL_OVERRIDE",
                                provenance.isEmpty() ? tokenUrl : issuerUrl(provenance));
}

QString client(const QJsonObject &tokens)
{
    const QJsonObject provenance = tokens.value(provenanceKey).toObject();
    if (!provenance.isEmpty()) return provenance.value(QStringLiteral("client_id")).toString();
    const QString override = qEnvironmentVariable("CODEX_APP_SERVER_LOGIN_CLIENT_ID");
    return override.trimmed().isEmpty() ? clientId : override;
}

} // namespace

QDateTime jwtExpiry(const QString &jwt)
{
    const QStringList parts = jwt.split(QLatin1Char('.'));
    if (parts.size() != 3) return {};
    const QJsonObject claims =
        QJsonDocument::fromJson(QByteArray::fromBase64(parts.at(1).toLatin1(), QByteArray::Base64UrlEncoding)).object();
    const qint64 expires = claims.value(QStringLiteral("exp")).toInteger();
    return expires > 0 ? QDateTime::fromSecsSinceEpoch(expires, QTimeZone::UTC) : QDateTime();
}

QString codexRenewalReason(const QJsonObject &login)
{
    const QDateTime now = QDateTime::currentDateTimeUtc();
    const QJsonObject tokens = login.value(QStringLiteral("tokens")).toObject();
    const QDateTime expiry = jwtExpiry(tokens.value(QStringLiteral("access_token")).toString().trimmed());
    if (expiry.isValid()) {
        return expiry <= now.addSecs(renewalLeadSeconds) ? QStringLiteral("proactive_expiry") : QString();
    }
    const QDateTime refreshed =
        QDateTime::fromString(login.value(QStringLiteral("last_refresh")).toString(), Qt::ISODateWithMs);
    return refreshed.isValid() && refreshed < now.addDays(-renewalIntervalDays) ? QStringLiteral("scheduled") : QString();
}

OauthRefreshResult refreshCodexToken(const QJsonObject &tokens, const QString &reason, int timeoutMs)
{
    QNetworkRequest request{QUrl(endpoint(tokens))};
    request.setHeader(QNetworkRequest::ContentTypeHeader, QStringLiteral("application/json"));
    request.setRawHeader("originator", "codex_cli_rs");
    request.setHeader(QNetworkRequest::UserAgentHeader, userAgent);
    const QJsonObject body{{QStringLiteral("grant_type"), QStringLiteral("refresh_token")},
                           {QStringLiteral("client_id"), client(tokens)},
                           {QStringLiteral("refresh_token"), tokens.value(QStringLiteral("refresh_token")).toString().trimmed()},
                           {QStringLiteral("refresh_reason"), reason}};
    return readTokenReply(postGrant(request, QJsonDocument(body).toJson(QJsonDocument::Compact), timeoutMs));
}

QJsonValue renewedCodexProvenance(const QJsonObject &tokens)
{
    const QJsonValue provenance = tokens.value(provenanceKey);
    return provenance.isObject() && endpoint(tokens) == issuerUrl(provenance.toObject())
        ? provenance : QJsonValue(QJsonValue::Undefined);
}

OauthRefreshResult refreshCodexAccountToken(const QString &refreshToken, int timeoutMs)
{
    return readTokenReply(postTokenForm(qEnvironmentVariable("SPEECHER_CLIPROXY_CODEX_TOKEN_URL", tokenUrl),
                                        {{QStringLiteral("client_id"), clientId},
                                         {QStringLiteral("grant_type"), QStringLiteral("refresh_token")},
                                         {QStringLiteral("refresh_token"), refreshToken},
                                         {QStringLiteral("scope"), QStringLiteral("openid profile email")}},
                                        timeoutMs));
}

} // namespace speecher
