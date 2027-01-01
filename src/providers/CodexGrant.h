#pragma once

#include "providers/OauthTokenRequest.h"

#include <QJsonObject>
#include <QString>

namespace speecher {

// ChatGPT's refresh grants, as the Codex CLI and CLI Proxy API make them.
// Each call blocks: worker threads only.

// Why Codex would renew a login now, in the words it tells the token
// endpoint, or nothing. login is the document auth.json holds.
QString codexRenewalReason(const QJsonObject &login);

// Renews a login's tokens, which hold where they came from and who may renew
// them. Codex's own overrides in the environment count.
OauthRefreshResult refreshCodexToken(const QJsonObject &tokens, const QString &reason, int timeoutMs);
// The renewed tokens' oauth_provenance. Codex drops it once an override sent
// the grant elsewhere.
QJsonValue renewedCodexProvenance(const QJsonObject &tokens);

// Renews a CLI Proxy API account.
OauthRefreshResult refreshCodexAccountToken(const QString &refreshToken, int timeoutMs);

// When a JWT runs out; invalid when it doesn't say.
QDateTime jwtExpiry(const QString &jwt);

} // namespace speecher
