#pragma once

#include "core/AppSettings.h"
#include "providers/SignInDocument.h"

#include <QDateTime>
#include <QString>

#include <optional>

namespace speecher {

// A Google account signed in to Antigravity, whichever Sign-in Method holds it.
struct AntigravityLogin {
    QString accessToken;
    QString refreshToken;
    QDateTime expiresAt{};
    // From Antigravity's newer OAuth client, whose requests say so.
    bool unified = false;
    // Of those, one on Google's business track rather than the consumer one.
    bool business = false;
    // The Google Cloud project its requests go to, once known.
    QString project{};
    QString email{};
};

struct AntigravityAuthResult {
    AntigravityLogin login{};
    std::optional<ProviderFailure> failure{};
};

namespace AntigravityAuth {

// Reads the login the Sign-in Method points at, without the network. It fails
// when there is none, or none that works or can be renewed.
AntigravityAuthResult read(const AccountSettings &accounts);
// As read, then renews a token with under half an hour left, keeping it where
// the login is stored, and finds the account's project. Worker threads only.
AntigravityAuthResult load(const AccountSettings &accounts);

// Speecher's own login, kept as CLI Proxy API keeps an account. Trading the
// browser's code for it blocks: worker threads only.
SignInDocument exchangeCode(const QString &code, const QString &codeVerifier);
std::optional<ProviderFailure> save(const QByteArray &login);
bool signOut();

} // namespace AntigravityAuth

} // namespace speecher
