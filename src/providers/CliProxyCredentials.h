#pragma once

#include "core/ProviderFailure.h"

#include <QDateTime>
#include <QJsonObject>
#include <QList>
#include <QMap>
#include <QString>

namespace speecher {

struct CliProxyAccount {
    // Its path in the account directory, which may have folders.
    QString fileName;
    QString label;
    bool disabled = false;
    bool expired = false;
    // Why load() refuses the file other than for its expiry (disabled, no
    // access token, an expiry it can't read), or nothing.
    QString problem{};
    // A chosen account whose file is gone.
    bool missing = false;
    bool operator==(const CliProxyAccount &) const = default;
};

using CliProxyAccounts = QMap<QString, QList<CliProxyAccount>>;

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
    // The file's fields, once it loaded or only its token has run out.
    QJsonObject account{};
};

class CliProxyCredentials {
public:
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
    static CliProxyAccounts listAccounts(const QString &directory);
    static CliProxyCredentialResult load(const QString &directory, const QString &type, const QString &fileName);
};

} // namespace speecher
