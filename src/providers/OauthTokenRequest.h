#pragma once

#include "providers/BlockingHttp.h"

#include <QJsonDocument>
#include <QJsonObject>
#include <QUrl>

#include <optional>

namespace speecher {

inline constexpr auto claudeOauthClientId = "9d1c250a-e61b-44d9-88ed-5944d1962f5e";

// platform.claude.com's bot rules answer any request bearing Qt's unset-UA
// default ("Mozilla/5.0") with 429 rate_limit_error before the OAuth grant is
// processed, so token-endpoint requests identify as the native CLI's HTTP
// client (Claude Code's refresh goes through axios). The same identity is
// deliberately sent to every token endpoint, including auth.openai.com, which
// does not discriminate by User-Agent.
inline constexpr auto tokenRequestUserAgent = "axios/1.15.2";

// How long a sign-in renewal waits for another one renewing the same
// credentials, which holds their lock for at most its token request
// (refreshTimeoutMs) and the reads and writes around it. Once it has the
// lock, the waiting renewal reads what the other wrote rather than renew
// again, so renewals that overlap, as a recording's microphone and system
// audio streams do, share one result instead of the second failing.
inline int refreshLockTimeoutMs(int refreshTimeoutMs)
{
    return refreshTimeoutMs + 5000;
}

inline void applyTokenRequestHeaders(QNetworkRequest &request)
{
    request.setHeader(QNetworkRequest::ContentTypeHeader, QStringLiteral("application/json"));
    request.setRawHeader("Accept", "application/json, text/plain, */*");
    request.setRawHeader("User-Agent", tokenRequestUserAgent);
}

inline HttpResult postTokenRefresh(const QString &url, const QString &clientId, const QString &refreshToken,
                                   const std::optional<QString> &scope, int timeoutMs)
{
    QJsonObject body{
        {QStringLiteral("grant_type"), QStringLiteral("refresh_token")},
        {QStringLiteral("refresh_token"), refreshToken},
        {QStringLiteral("client_id"), clientId},
    };
    if (scope) body.insert(QStringLiteral("scope"), *scope);

    QNetworkRequest request{QUrl(url)};
    applyTokenRequestHeaders(request);
    return blockingRequest([&](QNetworkAccessManager &network) {
        return network.post(request, QJsonDocument(body).toJson(QJsonDocument::Compact));
    }, timeoutMs);
}

inline ProviderFailureKind refreshFailureKind(const HttpResult &reply, const QJsonObject &response)
{
    if (response.value(QStringLiteral("error")).toString() == QStringLiteral("invalid_grant")) {
        return ProviderFailureKind::Authentication;
    }
    // Even an unclassified failure leaves no usable sign-in.
    return reply.kind == ProviderFailureKind::Other ? ProviderFailureKind::Unavailable : reply.kind;
}

} // namespace speecher
