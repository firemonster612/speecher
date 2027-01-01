#pragma once

#include "providers/SignInDocument.h"

#include <QDateTime>
#include <QString>
#include <QStringList>

#include <optional>

namespace speecher {

struct ClaudeCredentialResult {
    bool ok = false;
    QString accessToken;
    QString refreshToken;
    // Invalid for a token that doesn't say.
    QDateTime expiresAt;
    QStringList scopes;
    QString error;
    // Why there is no usable token.
    ProviderFailureKind kind = ProviderFailureKind::Unavailable;
    int httpStatus = 0;
};

// A Claude sign-in as Claude Code keeps it: its own, or the one Speecher's
// browser sign-in makes, which is stored the same way.
class ClaudeCredentials {
public:
    // Reads the sign-in at path. With refresh, one within five minutes of its
    // end is renewed first, which blocks: worker threads only.
    static ClaudeCredentialResult load(const QString &path, bool refresh = false);

    // Speecher's own sign-in. Trading the browser's code for it blocks.
    static QString ownPath();
    static SignInDocument exchangeCode(const QString &code, const QString &state, const QString &codeVerifier,
                                       quint16 port);
    static std::optional<ProviderFailure> save(const QByteArray &login);
    static bool signOut();

    static QString installedVersion();
};

} // namespace speecher
