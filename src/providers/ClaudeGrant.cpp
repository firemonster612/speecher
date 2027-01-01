#include "providers/ClaudeGrant.h"

namespace speecher {
namespace {

OauthRefreshResult grant(const QJsonObject &body, int timeoutMs)
{
    const auto url = qEnvironmentVariable("SPEECHER_CLAUDE_TOKEN_URL", QStringLiteral("https://platform.claude.com/v1/oauth/token"));
    QNetworkRequest request{QUrl(url)};
    request.setHeader(QNetworkRequest::ContentTypeHeader, QStringLiteral("application/json"));
    request.setRawHeader("Accept", "application/json, text/plain, */*");
    // Claude rejects Qt's default user agent before processing the grant.
    request.setRawHeader("User-Agent", "axios/1.15.2");
    return readTokenReply(postGrant(request, QJsonDocument(body).toJson(QJsonDocument::Compact), timeoutMs));
}

QString redirectUri(quint16 port)
{
    return QStringLiteral("http://localhost:%1/callback").arg(port);
}

} // namespace

QUrl claudeSignInUrl(const QString &state, const QString &codeVerifier, quint16 port)
{
    return authorizationUrl(QUrl(QStringLiteral("https://claude.com/cai/oauth/authorize")), state, codeVerifier,
                            {{"code", "true"}, {"client_id", claudeOauthClientId}, {"response_type", "code"},
                             {"redirect_uri", redirectUri(port)}, {"scope", QStringLiteral("org:create_api_key ") + claudeScopes}});
}

OauthRefreshResult exchangeClaudeCode(const QString &code, const QString &state, const QString &codeVerifier,
                                      quint16 port, int timeoutMs)
{
    return grant({{"grant_type", "authorization_code"}, {"code", code}, {"redirect_uri", redirectUri(port)},
                  {"client_id", claudeOauthClientId}, {"code_verifier", codeVerifier}, {"state", state}}, timeoutMs);
}

OauthRefreshResult refreshClaudeToken(const QString &refreshToken, const QString &clientId, const QString &scope,
                                      int timeoutMs)
{
    return grant({{"grant_type", "refresh_token"}, {"refresh_token", refreshToken},
                  {"client_id", clientId}, {"scope", scope}}, timeoutMs);
}

} // namespace speecher
