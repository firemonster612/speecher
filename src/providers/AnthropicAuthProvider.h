#pragma once

#include "core/AppSettings.h"
#include "core/ProviderFailure.h"

#include <QString>

#include <optional>

// Credentials for Claude Voice only. Claude Code manages its own sign-in for cleanup.

namespace speecher {

struct AnthropicAuth {
    bool ok = false;
    QString accessToken;
    // Why there is no token.
    QString error{};
    // A missing or expired sign-in unless a refresh said otherwise.
    ProviderFailureKind kind = ProviderFailureKind::Unavailable;
    int httpStatus = 0;

    std::optional<ProviderFailure> failure() const
    {
        return ok ? std::nullopt : std::optional(ProviderFailure{kind, error, httpStatus});
    }
};

class AnthropicAuthProvider {
public:
    // Claude Voice dictation's sign-in. Its websocket connects to Anthropic
    // itself, so it reads the account files even while refinement goes
    // through a CLI Proxy API server.
    static AnthropicAuthProvider forSpeech(const AccountSettings &accounts);
    // The access token the sign-in points at. With refreshExpired an expired
    // token is renewed over the network first, so only a worker thread may
    // ask for that.
    AnthropicAuth resolve(bool refreshExpired) const;
    // Whether the token last resolved for this sign-in has expired
    // by now, without reading anything: what the GUI thread asks.
    bool expiredAsLastRead() const;

private:
    QString signInKey() const;

    explicit AnthropicAuthProvider(const AccountSettings &accounts) : m_accounts(accounts) {}

    AccountSettings m_accounts;
};

} // namespace speecher
