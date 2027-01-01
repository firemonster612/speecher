#pragma once

#include "providers/OauthTokenRequest.h"

#include <QJsonObject>
#include <QString>
#include <QUrl>

namespace speecher {

// Google's OAuth grants for Antigravity, as CLI Proxy API makes them
// (sdk/auth/antigravity_grant.go). Each call blocks: worker threads only.

// The OAuth client a sign-in came from, which alone can renew it. Consumer is
// Antigravity's first; Unified its newer one, which names the scopes it wants.
struct AntigravityClient {
    bool unified = false;
    // Google refused this account the scope for AI Code, which transcribes.
    bool withoutAiCode = false;
};

inline constexpr int antigravityRenewalLeadSeconds = 30 * 60;
extern const QString antigravityRedirectUri;

// The client of a CLI Proxy API account file.
AntigravityClient antigravityClient(const QJsonObject &account);

OauthRefreshResult refreshAntigravityToken(const QString &refreshToken, const AntigravityClient &client, int timeoutMs);

// The page a browser signs in on, with the unified client.
QUrl antigravitySignInUrl(const QString &state, const QString &codeVerifier);

// Trades the browser's code for tokens with every scope Antigravity has, or
// all but AI Code's where the account's organization refuses that one.
struct AntigravitySignIn {
    OauthRefreshResult tokens;
    bool withoutAiCode = false;
};
AntigravitySignIn exchangeAntigravityCode(const QString &code, const QString &codeVerifier, int timeoutMs);

} // namespace speecher
