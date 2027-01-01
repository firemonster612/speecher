#pragma once

#include "core/AppSettings.h"
#include "core/ProviderFailure.h"

#include <QString>

#include <optional>

namespace speecher {

struct AnthropicAuth {
    bool ok = false;
    QString accessToken{};
    // The token ran out, but its refresh token can renew it.
    bool renewable = false;
    // Why there is no token.
    QString error{};
    ProviderFailureKind kind = ProviderFailureKind::Unavailable;
    int httpStatus = 0;

    std::optional<ProviderFailure> failure() const
    {
        return ok ? std::nullopt : std::optional(ProviderFailure{kind, error, httpStatus});
    }
};

// The access token of the Claude sign-in the settings point at, for Claude
// Voice and cleanup alike.
class AnthropicAuthProvider {
public:
    explicit AnthropicAuthProvider(const AccountSettings &accounts) : m_accounts(accounts) {}

    // With refreshExpired an expired token is renewed over the network first,
    // so only a worker thread may ask for that.
    AnthropicAuth resolve(bool refreshExpired) const;
    // Whether the token last resolved for this sign-in has expired
    // by now, without reading anything: what the GUI thread asks.
    bool expiredAsLastRead() const;

private:
    QString credentialsPath() const;
    QString signInKey() const;

    AccountSettings m_accounts;
};

} // namespace speecher
