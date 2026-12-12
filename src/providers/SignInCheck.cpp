#include "providers/SignInCheck.h"

#include "core/AppSettings.h"
#include "core/CliToolDiscovery.h"
#include "core/ProviderChain.h"
#include "core/ProviderTable.h"
#include "core/SecretStore.h"
#include "core/SettingsStore.h"
#include "providers/ClaudeCodeEnvironment.h"
#include "providers/CliProxyCredentials.h"
#include "providers/OpenAiAuthProvider.h"

#include <QJsonDocument>
#include <QJsonObject>
#include <QProcess>

namespace speecher {

namespace {

// CLI Proxy API's account types, each with the setting that chooses one.
const struct CliproxyAccountType {
    QString type;
    QString AccountSettings::*chosen;
} cliproxyAccountTypes[] = {
    {QStringLiteral("codex"), &AccountSettings::openAiCliproxyAccount},
    {QStringLiteral("claude"), &AccountSettings::anthropicCliproxyAccount},
};

// The CLI Proxy API server's key, when a server is set and the snapshot left
// the key unread. Why the keyring could not answer, or nothing.
QString readServerKey(AppSettings &settings, SecretStore *secrets)
{
    using Secret = SecretStore::Secret;
    if (settings.accounts.cliproxyBaseUrl.isEmpty() || !secrets
        || !settings.unreadSecretKeys.contains(SecretStore::settingsKey(Secret::CliproxyApiKey))) {
        return {};
    }
    settings.accounts.cliproxyApiKey = secrets->secret(Secret::CliproxyApiKey);
    return settings.accounts.cliproxyApiKey.isEmpty() ? secrets->readFailure(Secret::CliproxyApiKey) : QString();
}

// Reads the secret the service's sign-in needs that the snapshot left
// unread. Why the keyring could not answer, or nothing.
QString readSecrets(SignInService service, AppSettings &settings, SecretStore *secrets)
{
    switch (service) {
    case SignInService::OpenAi:
        return SettingsStore::resolveProviderSecrets(settings, ProviderRole::Refinement,
                                                     providerKey(ProviderId::OpenAi));
    case SignInService::Anthropic:
        return SettingsStore::resolveProviderSecrets(settings, ProviderRole::Refinement,
                                                     providerKey(ProviderId::Anthropic));
    case SignInService::CliProxy:
        return readServerKey(settings, secrets);
    }
    return {};
}

SignInCheck checkOpenAi(const AppSettings &settings, SecretStore *secrets)
{
    const OpenAiAuthStatus status = OpenAiAuthProvider::forRefinement(secrets, settings.accounts).status();
    if (status.ready) {
        const bool automatic = settings.accounts.openAiAuthMode == OpenAiAuthMode::Auto;
        return {SignInState::SignedIn, status.text, {}, {}, automatic ? openAiAuthModeName(status.source) : QString()};
    }
    // The saved API key is read as the mode needs it, so only now is it known
    // whether the keyring answered.
    const auto mode = settings.accounts.openAiAuthMode;
    if (secrets && (mode == OpenAiAuthMode::Auto || mode == OpenAiAuthMode::Settings)) {
        if (const QString failure = secrets->readFailure(SecretStore::Secret::OpenAiApiKey); !failure.isEmpty()) {
            return {SignInState::Unknown, failure};
        }
    }
    return {SignInState::Missing, status.text};
}

SignInCheck checkAnthropic(const AppSettings &settings)
{
    if (settings.accounts.anthropicAuthMode == AnthropicAuthMode::Cliproxy) {
        const QString &server = settings.accounts.cliproxyBaseUrl;
        if (server.isEmpty()) {
            return {SignInState::Missing, QStringLiteral("Local accounts are for speech only. Set a CLI Proxy API server or choose Claude Code for cleanup.")};
        }
        if (settings.accounts.cliproxyApiKey.isEmpty()) {
            return {SignInState::Missing, QStringLiteral("CLI Proxy API key is not set (cliproxy/apiKey)"), server};
        }
        return {SignInState::SignedIn, {}, server};
    }
    const QString executable = CliToolDiscovery::claudeCodeExecutable();
    if (executable.isEmpty()) {
        return {SignInState::Missing, QStringLiteral("Install Claude Code to use Claude for text cleanup.")};
    }
    QProcess status;
    status.setProcessEnvironment(claudeCodeEnvironment());
    status.setStandardErrorFile(QProcess::nullDevice());
    status.setStandardInputFile(QProcess::nullDevice());
    status.start(executable, {QStringLiteral("--safe-mode"), QStringLiteral("auth"), QStringLiteral("status"),
                              QStringLiteral("--json")});
    if (!status.waitForFinished(5000)) {
        status.kill();
        status.waitForFinished(1000);
        return {SignInState::Unknown, QStringLiteral("Could not check Claude Code sign-in.")};
    }
    const auto loggedIn = QJsonDocument::fromJson(status.readAllStandardOutput()).object().value(QStringLiteral("loggedIn"));
    if (!loggedIn.isBool()) {
        return {SignInState::Unknown, QStringLiteral("Could not read Claude Code sign-in status.")};
    }
    return loggedIn.toBool() ? SignInCheck{SignInState::SignedIn}
                             : SignInCheck{SignInState::Missing, QStringLiteral("Sign in with /login in Claude Code.")};
}

// Signed in while the server has its key, or any enabled account file loads;
// expired when the enabled ones that could load have all run out. An account
// file load() refuses says why when nothing else is found.
SignInCheck checkCliproxy(const AppSettings &settings)
{
    const QString &server = settings.accounts.cliproxyBaseUrl;
    if (!server.isEmpty()) {
        if (settings.accounts.cliproxyApiKey.isEmpty()) {
            return {SignInState::Missing, QStringLiteral("CLI Proxy API key is not set (cliproxy/apiKey)"), server};
        }
        return {SignInState::SignedIn, {}, server};
    }
    const QString &directory = settings.accounts.cliproxyOauthDir;
    bool expired = false;
    QString problem;
    for (const CliproxyAccountType &type : cliproxyAccountTypes) {
        for (const CliProxyAccount &account : CliProxyCredentials::listAccounts(directory, type.type)) {
            if (account.disabled) {
                continue;
            }
            if (!account.problem.isEmpty()) {
                problem = problem.isEmpty() ? account.problem : problem;
                continue;
            }
            if (!account.expired) {
                return {SignInState::SignedIn, {}, {}, directory};
            }
            expired = true;
        }
    }
    if (expired) {
        return {SignInState::Expired, {}, {}, directory};
    }
    return {SignInState::Missing, problem, {}, directory};
}

SignInCheck check(SignInService service, const AppSettings &settings, SecretStore *secrets)
{
    switch (service) {
    case SignInService::OpenAi:
        return checkOpenAi(settings, secrets);
    case SignInService::Anthropic:
        return checkAnthropic(settings);
    case SignInService::CliProxy:
        return checkCliproxy(settings);
    }
    return {};
}

// Renews the expired account Codex dictation and Claude Voice each use, leaving the
// others alone: their tokens rotate, and nobody chose them. Why renewing
// failed, or nothing.
QString renewCliproxyAccounts(const AppSettings &settings)
{
    if (!settings.accounts.cliproxyBaseUrl.isEmpty()) {
        return {}; // the server owns and refreshes its accounts
    }
    const AccountSettings &accounts = settings.accounts;
    QString failure;
    for (const CliproxyAccountType &type : cliproxyAccountTypes) {
        if (type.type == QStringLiteral("codex") && accounts.codexSpeechAuthMode != CodexSpeechAuthMode::Cliproxy) {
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

// Why renewing the sign-in failed, or nothing once it is current.
QString renew(SignInService service, const AppSettings &settings, SecretStore *secrets)
{
    switch (service) {
    case SignInService::OpenAi: {
        const OpenAiAuth renewed =
            OpenAiAuthProvider::forRefinement(secrets, settings.accounts).resolve(true);
        return renewed.ok ? QString() : renewed.status;
    }
    case SignInService::Anthropic:
        return {}; // Claude Code and remote servers manage their own sign-ins.
    case SignInService::CliProxy:
        return renewCliproxyAccounts(settings);
    }
    return {};
}

} // namespace

SignInCheck checkSignIn(SignInService service, AppSettings settings, SecretStore *secrets)
{
    if (const QString failure = readSecrets(service, settings, secrets); !failure.isEmpty()) {
        return {SignInState::Unknown, failure};
    }
    return check(service, settings, secrets);
}

SignInCheck renewSignIn(SignInService service, AppSettings settings, SecretStore *secrets)
{
    if (const QString failure = readSecrets(service, settings, secrets); !failure.isEmpty()) {
        return {SignInState::Unknown, failure};
    }
    const QString failure = renew(service, settings, secrets);
    SignInCheck renewed = check(service, settings, secrets);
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
        return settings.accounts.codexSpeechAuthMode == CodexSpeechAuthMode::Cliproxy
            || settings.accounts.anthropicAuthMode == AnthropicAuthMode::Cliproxy
            || !settings.accounts.cliproxyBaseUrl.isEmpty();
    }
    QStringList speech = serviceChain(settings.speech);
    QStringList refiners = serviceChain(refinement);
    for (const WritingProfileSettings &profile : refinement.writingProfiles) {
        speech << (profile.speechFirst ? profile.speechFirst->service : QString());
        if (refinement.enabled && profile.refinementFirst) {
            refiners << profile.refinementFirst->service;
        }
    }
    if (service == SignInService::OpenAi) {
        return speech.contains(providerKey(ProviderId::AstraPlan)) || refiners.contains(providerKey(ProviderId::OpenAi));
    }
    return speech.contains(providerKey(ProviderId::Claude)) || refiners.contains(providerKey(ProviderId::Anthropic));
}

} // namespace speecher
