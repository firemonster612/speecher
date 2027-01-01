#include "providers/SignInCheck.h"

#include "core/AppSettings.h"
#include "core/ProviderChain.h"
#include "core/ProviderTable.h"
#include "providers/AgyRefiner.h"
#include "providers/AnthropicAuthProvider.h"
#include "providers/AntigravityAuth.h"

#include <algorithm>
#include <utility>

namespace speecher {

namespace {

// CLI Proxy API's account types, each with the settings that use and choose
// one.
const struct CliproxyAccountType {
    QString type;
    SignInMethod AccountSettings::*signIn;
    QString AccountSettings::*chosen;
} cliproxyAccountTypes[] = {
    {QStringLiteral("codex"), &AccountSettings::chatGptSignIn, &AccountSettings::openAiCliproxyAccount},
    {QStringLiteral("claude"), &AccountSettings::claudeSignIn, &AccountSettings::anthropicCliproxyAccount},
    {QStringLiteral("antigravity"), &AccountSettings::geminiSignIn, &AccountSettings::geminiCliproxyAccount},
};

SignInCheck checkGemini(const AccountSettings &accounts)
{
    const AntigravityAuthResult found = AntigravityAuth::read(accounts);
    if (!found.failure) return {SignInState::SignedIn, found.login.email};
    if (accounts.geminiSignIn == SignInMethod::Cli) {
        if (const QList<RefinementModel> offered = AgyRefiner::offeredModels(); !offered.isEmpty()) {
            return {.state = SignInState::SignedIn, .models = offered};
        }
    }
    // Speecher's own sign-in has its button beside the state.
    return {SignInState::Missing, accounts.geminiSignIn == SignInMethod::Speecher ? QString() : found.failure->message};
}

SignInCheck checkAnthropic(const AccountSettings &accounts)
{
    const AnthropicAuth found = AnthropicAuthProvider(accounts).resolve(false);
    if (found.ok || found.renewable) return {SignInState::SignedIn};
    return {SignInState::Missing, accounts.claudeSignIn == SignInMethod::Speecher ? QString() : found.error};
}

// Use the same files for the picker and its status. A missing selection
// remains visible until the user chooses another account.
SignInCheck checkCliproxy(const AccountSettings &accounts)
{
    SignInCheck check{.directory = accounts.cliproxyOauthDir};
    const auto files = CliProxyCredentials::listAccounts(check.directory);
    for (const auto &type : cliproxyAccountTypes) {
        auto listed = files.value(type.type);
        for (const auto &file : std::as_const(listed)) {
            if (file.disabled || check.state == SignInState::SignedIn) continue;
            if (file.problem.isEmpty()) {
                check.state = file.expired ? SignInState::Expired : SignInState::SignedIn;
                check.detail.clear();
            } else if (check.state == SignInState::Missing && check.detail.isEmpty()) {
                check.detail = file.problem;
            }
        }
        const QString &chosen = accounts.*type.chosen;
        if (!chosen.isEmpty() && std::ranges::find(listed, chosen, &CliProxyAccount::fileName) == listed.end()) {
            listed.append({.fileName = chosen, .label = chosen, .missing = true});
        }
        if (!listed.isEmpty()) check.files.insert(type.type, listed);
    }
    return check;
}

// Renews the expired accounts the services sign in with. Returns the first
// renewal error, if any.
QString renewCliproxyAccounts(const AccountSettings &accounts)
{
    QString failure;
    for (const CliproxyAccountType &type : cliproxyAccountTypes) {
        if (accounts.*type.signIn != SignInMethod::Cliproxy) {
            continue;
        }
        const QString &chosen = accounts.*type.chosen;
        if (!CliProxyCredentials::accountNeedsRefresh(accounts.cliproxyOauthDir, type.type, chosen)) {
            continue;
        }
        const CliProxyCredentialResult renewed =
            CliProxyCredentials::loadWithRefresh(accounts.cliproxyOauthDir, type.type, chosen);
        if (!renewed.ok && failure.isEmpty()) {
            failure = renewed.error;
        }
    }
    return failure;
}

} // namespace

SignInCheck checkSignIn(SignInService service, const AccountSettings &accounts)
{
    switch (service) {
    case SignInService::OpenAi:
        break; // ChatGptAccount checks it.
    case SignInService::Anthropic:
        return checkAnthropic(accounts);
    case SignInService::Gemini:
        return checkGemini(accounts);
    case SignInService::CliProxy:
        return checkCliproxy(accounts);
    }
    return {};
}

SignInCheck renewSignIn(SignInService service, const AccountSettings &accounts)
{
    // The others renew their own as they are used.
    const QString failure = service == SignInService::CliProxy ? renewCliproxyAccounts(accounts) : QString();
    SignInCheck renewed = checkSignIn(service, accounts);
    // The refresh's own error says more than "expired".
    if (renewed.state != SignInState::SignedIn && !failure.isEmpty()) {
        renewed.detail = failure;
    }
    return renewed;
}

bool signInInUse(SignInService service, const AppSettings &settings)
{
    const RefinementSettings &refinement = settings.refinement;
    if (service == SignInService::CliProxy) {
        return std::ranges::any_of(cliproxyAccountTypes, [&settings](const auto &type) {
            return settings.accounts.*type.signIn == SignInMethod::Cliproxy;
        });
    }
    QStringList speech = serviceChain(settings.speech);
    QStringList refiners = serviceChain(refinement);
    for (const WritingProfileSettings &profile : refinement.writingProfiles) {
        speech << (profile.speechFirst ? profile.speechFirst->service : QString());
        if (refinement.enabled && profile.refinementFirst) {
            refiners << profile.refinementFirst->service;
        }
    }
    if (service == SignInService::Gemini) {
        return speech.contains(providerKey(ProviderId::Gemini)) || refiners.contains(providerKey(ProviderId::Gemini));
    }
    if (service == SignInService::OpenAi) {
        return speech.contains(providerKey(ProviderId::AstraPlan)) || speech.contains(providerKey(ProviderId::Codex))
            || refiners.contains(providerKey(ProviderId::OpenAi));
    }
    return speech.contains(providerKey(ProviderId::Claude)) || refiners.contains(providerKey(ProviderId::Anthropic));
}

} // namespace speecher
