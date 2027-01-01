#pragma once

#include "providers/OauthTokenRequest.h"

#include <QString>
#include <QUrl>

namespace speecher {

// Claude's OAuth grants, as Claude Code makes them. Each call that asks for
// tokens blocks: worker threads only.

inline const QString claudeOauthClientId = QStringLiteral("9d1c250a-e61b-44d9-88ed-5944d1962f5e");
inline const QString claudeScopes =
    QStringLiteral("user:profile user:inference user:sessions:claude_code user:mcp_servers user:file_upload");

// The page a browser signs in on, which returns to port on this computer.
QUrl claudeSignInUrl(const QString &state, const QString &codeVerifier, quint16 port);

OauthRefreshResult exchangeClaudeCode(const QString &code, const QString &state, const QString &codeVerifier,
                                      quint16 port, int timeoutMs);

OauthRefreshResult refreshClaudeToken(const QString &refreshToken, const QString &clientId, const QString &scope,
                                      int timeoutMs);

} // namespace speecher
