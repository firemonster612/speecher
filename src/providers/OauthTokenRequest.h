#pragma once

#include "providers/BlockingHttp.h"

#include <QCryptographicHash>
#include <QJsonDocument>
#include <QJsonObject>
#include <QUrl>

#include <utility>

namespace speecher {

// Give an overlapping refresh time to save its result under the same lock.
inline int refreshLockTimeoutMs(int refreshTimeoutMs)
{
    return refreshTimeoutMs + 5000;
}

// A grant goes to no other address, so a redirect fails.
inline HttpResult postGrant(QNetworkRequest request, const QByteArray &body, int timeoutMs)
{
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::ManualRedirectPolicy);
    return blockingRequest([&](QNetworkAccessManager &network) { return network.post(request, body); }, timeoutMs);
}

inline QByteArray encodeForm(const QList<std::pair<QString, QString>> &fields)
{
    QByteArray body;
    for (const auto &[name, value] : fields) {
        body += (body.isEmpty() ? "" : "&") + QUrl::toPercentEncoding(name) + '=' + QUrl::toPercentEncoding(value);
    }
    return body;
}

inline QUrl authorizationUrl(QUrl url, const QString &state, const QString &verifier,
                             QList<std::pair<QString, QString>> fields)
{
    const auto challenge = QCryptographicHash::hash(verifier.toLatin1(), QCryptographicHash::Sha256)
                               .toBase64(QByteArray::Base64UrlEncoding | QByteArray::OmitTrailingEquals);
    fields.emplaceBack("code_challenge", QString::fromLatin1(challenge));
    fields.emplaceBack("code_challenge_method", "S256");
    fields.emplaceBack("state", state);
    url.setQuery(QString::fromLatin1(encodeForm(fields)));
    return url;
}

inline HttpResult postTokenForm(const QString &url, const QList<std::pair<QString, QString>> &fields, int timeoutMs)
{
    QNetworkRequest request{QUrl(url)};
    request.setHeader(QNetworkRequest::ContentTypeHeader, QStringLiteral("application/x-www-form-urlencoded"));
    return postGrant(request, encodeForm(fields), timeoutMs);
}

inline ProviderFailureKind refreshFailureKind(const HttpResult &reply, const QJsonObject &response)
{
    if (response.value(QStringLiteral("error")).toString() == QStringLiteral("invalid_grant")) {
        return ProviderFailureKind::Authentication;
    }
    // Even an unclassified failure leaves no usable sign-in.
    return reply.kind == ProviderFailureKind::Other ? ProviderFailureKind::Unavailable : reply.kind;
}

struct OauthRefreshResult {
    bool ok = false;
    QString accessToken;
    QString refreshToken;
    QString idToken;
    int expiresIn = 0;
    // What it granted and how long the refresh token lasts, where it says.
    QString scope;
    qint64 refreshExpiresIn = 0;
    QString error;
    ProviderFailureKind kind = ProviderFailureKind::Unavailable;
    int httpStatus = 0;
};

inline OauthRefreshResult readTokenReply(const HttpResult &reply)
{
    OauthRefreshResult result;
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
    result.scope = response.value(QStringLiteral("scope")).toString();
    result.refreshExpiresIn = response.value(QStringLiteral("refresh_token_expires_in")).toInteger();
    result.ok = true;
    return result;
}

} // namespace speecher
