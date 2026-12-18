#pragma once

#include "core/ProviderFailure.h"

#include <QDateTime>
#include <QList>
#include <QString>

namespace speecher {

struct CliProxyAccount {
    QString fileName;
    QString label;
    bool disabled = false;
    bool expired = false;
    // Why load() refuses the file other than for its expiry (disabled, no
    // access token, an expiry it can't read), or nothing.
    QString problem{};
    // A chosen account whose file is gone; see ProviderSignIn::accounts.
    bool missing = false;
    bool operator==(const CliProxyAccount &) const = default;
};

struct CliProxyCredentialResult {
    bool ok = false;
    QString accessToken;
    QString accountId;
    QString error;
    // A missing, disabled or expired account unless a refresh said otherwise.
    ProviderFailureKind kind = ProviderFailureKind::Unavailable;
    int httpStatus = 0;
    // When the account's token runs out, once its file was read.
    QDateTime expiresAt{};
};

struct OauthRefreshResult {
    bool ok = false;
    QString accessToken;
    QString refreshToken;
    QString idToken;
    int expiresIn = 0;
    QString error;
    ProviderFailureKind kind = ProviderFailureKind::Unavailable;
    int httpStatus = 0;
};

class CliProxyCredentials {
public:
    // Standard OAuth refresh_token grant against the provider's token
    // endpoint. Bounded nested event loop - worker threads only.
    static OauthRefreshResult oauthRefresh(const QString &tokenUrl,
                                           const QString &clientId,
                                           const QString &refreshToken,
                                           const QString &scope,
                                           int timeoutMs);
    static QString claudeClientId();
    static QString codexClientId();
    // Fast, file-only check: does the selected account's token need a refresh?
    static bool accountNeedsRefresh(const QString &directory, const QString &type, const QString &fileName);
    // Like load(), but an expired token is refreshed against the provider's
    // OAuth endpoint using the account's refresh_token, and the rotated tokens
    // are written back to the account file (refresh tokens rotate; keeping the
    // old file would strand CLI Proxy API's copy). Runs a bounded nested event
    // loop for the network call - worker threads only, never the GUI thread.
    static CliProxyCredentialResult loadWithRefresh(const QString &directory,
                                                    const QString &type,
                                                    const QString &fileName);
    static QList<CliProxyAccount> listAccounts(const QString &directory, const QString &type);
    static CliProxyCredentialResult load(const QString &directory, const QString &type, const QString &fileName);
};

} // namespace speecher
