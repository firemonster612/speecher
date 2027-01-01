#include "providers/AntigravityGrant.h"

#include "AntigravityClients.h"

namespace speecher {
const QString antigravityRedirectUri = QStringLiteral("http://localhost:%1/oauth-callback").arg(antigravity::CallbackPort);

namespace {

QString scopes(bool withoutAiCode)
{
    QStringList urls;
    for (const char *name : {"cloud-platform", "userinfo.email", "userinfo.profile", "aicode", "cclog", "experimentsandconfigs"}) {
        if (!withoutAiCode || qstrcmp(name, "aicode") != 0) {
            urls.append(QStringLiteral("https://www.googleapis.com/auth/") + QLatin1String(name));
        }
    }
    return urls.join(QLatin1Char(' '));
}

QString tokenUrl()
{
    return qEnvironmentVariable("SPEECHER_ANTIGRAVITY_TOKEN_URL", QStringLiteral("https://oauth2.googleapis.com/token"));
}

// An organization's policy may refuse one scope where fewer are allowed.
bool refusesScope(const OauthRefreshResult &result)
{
    static const QStringList refusals{
        QStringLiteral("org_internal"), QStringLiteral("access_denied"), QStringLiteral("invalid_scope"),
        QStringLiteral("policy_enforced"), QStringLiteral("restricted_client"), QStringLiteral("access_not_configured"),
        QStringLiteral("admin_policy_enforced"), QStringLiteral("insufficient_scope_authorize")};
    return (result.httpStatus == 400 || result.httpStatus == 403) && refusals.contains(result.error);
}

OauthRefreshResult refreshUnified(const QString &refreshToken, bool withoutAiCode, int timeoutMs)
{
    return readTokenReply(postTokenForm(tokenUrl(),
                                        {{QStringLiteral("grant_type"), QStringLiteral("refresh_token")},
                                         {QStringLiteral("refresh_token"), refreshToken},
                                         {QStringLiteral("client_id"), QLatin1String(antigravity::UnifiedClientID)},
                                         {QStringLiteral("client_secret"), QLatin1String(antigravity::UnifiedClientSecret)},
                                         {QStringLiteral("scope"), scopes(withoutAiCode)}},
                                        timeoutMs));
}

} // namespace

AntigravityClient antigravityClient(const QJsonObject &account)
{
    static const QStringList unified{QStringLiteral("unified"), QStringLiteral("enterprise"), QStringLiteral("gcp")};
    const QString client = account.value(QStringLiteral("oauth_client")).toString().trimmed().toLower();
    // A file that doesn't name its client is from before there were two.
    return {client.isEmpty() ? account.value(QStringLiteral("unified")).toBool()
                                   || account.value(QStringLiteral("client_id")).toString() == QLatin1String(antigravity::UnifiedClientID)
                             : unified.contains(client),
            !account.value(QStringLiteral("aicode_scope_granted")).toBool(true)};
}

OauthRefreshResult refreshAntigravityToken(const QString &refreshToken, const AntigravityClient &client, int timeoutMs)
{
    if (!client.unified) {
        return readTokenReply(postTokenForm(tokenUrl(),
                                            {{QStringLiteral("grant_type"), QStringLiteral("refresh_token")},
                                             {QStringLiteral("refresh_token"), refreshToken},
                                             {QStringLiteral("client_id"), QLatin1String(antigravity::ClientID)},
                                             {QStringLiteral("client_secret"), QLatin1String(antigravity::ClientSecret)}},
                                            timeoutMs));
    }
    const OauthRefreshResult refreshed = refreshUnified(refreshToken, client.withoutAiCode, timeoutMs);
    return !client.withoutAiCode && refusesScope(refreshed) ? refreshUnified(refreshToken, true, timeoutMs) : refreshed;
}

QUrl antigravitySignInUrl(const QString &state, const QString &codeVerifier)
{
    return authorizationUrl(QUrl(QStringLiteral("https://accounts.google.com/o/oauth2/v2/auth")), state, codeVerifier,
                            {{"access_type", "offline"}, {"client_id", QLatin1String(antigravity::UnifiedClientID)}, {"prompt", "consent"},
                             {"redirect_uri", antigravityRedirectUri}, {"response_type", "code"},
                             {"scope", QLatin1String(antigravity::FlexibleAPIScope)}});
}

AntigravitySignIn exchangeAntigravityCode(const QString &code, const QString &codeVerifier, int timeoutMs)
{
    const OauthRefreshResult exchanged =
        readTokenReply(postTokenForm(tokenUrl(),
                                     {{QStringLiteral("code"), code},
                                      {QStringLiteral("client_id"), QLatin1String(antigravity::UnifiedClientID)},
                                      {QStringLiteral("client_secret"), QLatin1String(antigravity::UnifiedClientSecret)},
                                      {QStringLiteral("redirect_uri"), antigravityRedirectUri},
                                      {QStringLiteral("grant_type"), QStringLiteral("authorization_code")},
                                      {QStringLiteral("code_verifier"), codeVerifier}},
                                     timeoutMs));
    if (!exchanged.ok) return {exchanged};
    // The sign-in page grants one umbrella scope; the refresh names the real ones.
    AntigravitySignIn signIn{refreshUnified(exchanged.refreshToken, false, timeoutMs)};
    if (refusesScope(signIn.tokens)) signIn = {refreshUnified(exchanged.refreshToken, true, timeoutMs), true};
    if (signIn.tokens.refreshToken.isEmpty()) signIn.tokens.refreshToken = exchanged.refreshToken;
    return signIn;
}

} // namespace speecher
