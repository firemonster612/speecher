#pragma once

#include "core/ProviderRatings.h"
#include "providers/CliProxyCredentials.h"

#include <QList>
#include <QString>

namespace speecher {

struct AccountSettings;
struct AppSettings;

// The services whose sign-ins the Accounts page shows.
enum class SignInService { OpenAi, Anthropic, Gemini, CliProxy };

enum class SignInState {
    SignedIn,
    // A token that has run out, which its refresh token may renew.
    Expired,
    Missing,
};

// What Speecher finds of one sign-in with the settings as saved. detail is
// core's own line: the account, or why the sign-in can't be used;
// it is empty where core has nothing to say beyond the state and where the
// sign-in comes from, which the UI words itself.
struct SignInCheck {
    SignInState state = SignInState::Missing;
    QString detail{};
    // The CLI Proxy API account directory it reads.
    QString directory{};
    // What an Antigravity CLI that works without a Google login, such as with an
    // API key, offers, its own default first.
    QList<RefinementModel> models{};
    CliProxyAccounts files{};
};

// Reads the credentials the sign-in method points at, without renewing
// anything. An Antigravity CLI without a Google login is asked for a session.
// ChatGPT's is ChatGptAccount's to check. The macOS Keychain can block
// for seconds: worker threads only.
SignInCheck checkSignIn(SignInService service, const AccountSettings &accounts);
// Renews selected CLI Proxy API accounts before checking them. Worker threads only.
SignInCheck renewSignIn(SignInService service, const AccountSettings &accounts);
// Whether Speecher signs in through the service with these settings, so its
// state can stand in the way: ChatGPT for Astra or GPT Live Transcribe or OpenAI
// refinement, Claude for Claude Voice or Anthropic refinement, each as the
// choice, a fallback or a Writing Profile's own; CLI Proxy API for a sign-in
// method that reads its accounts.
bool signInInUse(SignInService service, const AppSettings &settings);

} // namespace speecher
