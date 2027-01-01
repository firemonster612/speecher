#include "core/ProviderReadiness.h"

#include "core/CloudSpeechServices.h"
#include "core/EndpointSettings.h"
#include "core/EndpointUrl.h"
#include "core/LocalModelCatalog.h"
#include "core/settings/SettingsKeys.h"
#include "core/settings/SpokenLanguages.h"

#include <algorithm>

namespace speecher {

namespace {

QString serverUrl(ProviderRole role, const QString &providerId, const AppSettings &settings)
{
    if (const CloudSpeechService *service = findCloudSpeechService(providerId)) {
        return cloudServiceAddress(*service, settings.speech);
    }
    return role == ProviderRole::Speech ? settings.speech.server.baseUrl : settings.refinement.server.baseUrl;
}

// The snapshot has not read the secret holding the cloud keys yet, so
// whether a service has one is unknown.
bool cloudKeysUnread(const AppSettings &settings)
{
    return settings.unreadSecretKeys.contains(SettingsKeys::CloudSpeechKeys);
}

// A role's server connection check, as LiveFacts holds it.
struct EndpointCheckFacts {
    QString status;
    bool checking = false;
    bool ok = false;

    // A check of the server the settings name has answered.
    bool answered() const { return !status.isEmpty() && !checking; }
};

EndpointCheckFacts endpointCheck(ProviderRole role, const QString &providerId, const LiveFacts &facts)
{
    if (findCloudSpeechService(providerId)) {
        const CloudCheckFacts check = facts.cloudChecks.value(providerId);
        return {check.checking ? QStringLiteral("Checking…") : check.status, check.checking, check.ok};
    }
    return role == ProviderRole::Speech
        ? EndpointCheckFacts{facts.speechEndpointStatus, facts.speechEndpointChecking, facts.speechEndpointOk}
        : EndpointCheckFacts{facts.refinementEndpointStatus, facts.refinementEndpointChecking,
                             facts.refinementEndpointOk};
}

// "Ollama isn't running", or that no runner is.
QString runnerNotRunning(const AppSettings &settings)
{
    const QString runner = settings.refinement.localRunner.runner;
    return runner.isEmpty() ? QStringLiteral("No Ollama, LM Studio or llama-server is running")
                            : QStringLiteral("%1 isn't running").arg(localRunnerName(runner));
}

// A Local Model not downloaded, or a Local Runner with no cleanup model named.
QString noModel(ProviderRole role)
{
    return role == ProviderRole::Speech ? QStringLiteral("No model downloaded")
                                        : QStringLiteral("No cleanup model chosen");
}

// The reason a provider's report gives, "Not signed in to ChatGPT.". label is
// the provider's registry label.
QString problemText(FallbackProblem problem, ProviderRole role, const AppSettings &settings,
                    const LiveFacts &facts, const QString &providerId, const QString &label)
{
    if (problem == FallbackProblem::SignedOut) {
        const std::optional<ProviderId> provider = parseProviderId(providerId);
        if (isClaude(provider)) return claudeSignInHelp(settings.accounts.claudeSignIn);
        if (provider == ProviderId::Gemini) return geminiSignInHelp(settings.accounts.geminiSignIn);
    }
    switch (problem) {
    case FallbackProblem::None:
        break;
    case FallbackProblem::SpokenLanguage:
        if (role == ProviderRole::Refinement && parseProviderId(providerId) == ProviderId::QuickCleanup) {
            return QStringLiteral("Quick cleanup only cleans up English.");
        }
        return spokenLanguageProblem(chainSpeechSettings(settings.speech, providerId), label);
    case FallbackProblem::Offline:
        return QStringLiteral("Can't reach %1 right now.").arg(signInName(providerId, label));
    case FallbackProblem::SignedOut:
        return QStringLiteral("Not signed in to %1.").arg(signInName(providerId, label));
    case FallbackProblem::NoModel:
        return noModel(role) + QLatin1Char('.');
    case FallbackProblem::NotDownloaded:
        return facts.quickCleanupDownloadError.isEmpty() ? notDownloadedText(label) : facts.quickCleanupDownloadError;
    case FallbackProblem::NoRunner:
        return runnerNotRunning(settings) + QLatin1Char('.');
    case FallbackProblem::NoServer:
    case FallbackProblem::NoKey:
        if (const CloudSpeechService *service = findCloudSpeechService(providerId)) {
            return cloudServiceProblem(*service, cloudServiceAddress(*service, settings.speech),
                                       cloudServiceKey(settings.speech, service->id));
        }
        return QStringLiteral("No server URL is set.");
    case FallbackProblem::CheckFailed:
        return endpointCheck(role, providerId, facts).status;
    }
    return {};
}

// Whether a speech fallback is skipped because it can't listen for its own
// Spoken Language (chainSpeechSettings), by its own language list or its
// Local Model's catalog entry (listensForSpokenLanguage). A missing model is
// not skipped here; it is unavailable. The primary is never skipped.
bool fallbackSkipsSpokenLanguage(const SpeechSettings &speech, const QString &providerId)
{
    return !listensForSpokenLanguage(chainSpeechSettings(speech, providerId));
}

ProviderReport providerReport(ProviderRole role, const QString &id, const QString &label,
                              const AppSettings &settings, const LiveFacts &facts)
{
    const FallbackProblem problem = fallbackProblem(role, id, settings, facts);
    const std::optional<ProviderId> provider = parseProviderId(id);
    const bool localRunner = role == ProviderRole::Refinement && provider == ProviderId::Local;
    ProviderReport report{id, role, label, providerSignsIn(id) || provider == ProviderId::Gemini};
    report.problemKind = problem;
    report.configured = problem != FallbackProblem::NoModel && problem != FallbackProblem::NoServer
        && problem != FallbackProblem::NoKey && problem != FallbackProblem::NotDownloaded
        && !(localRunner && settings.refinement.localRunner.runner.isEmpty());
    if (facts.signedIn.contains(id)) {
        report.signedIn = facts.signedIn.value(id);
    }
    report.problem = problemText(problem, role, settings, facts, id, label);
    const bool signInUnseen = report.signsIn && !report.signedIn;
    const bool runnerUnchecked = localRunner && (!facts.runnersChecked || facts.detectingRunners);
    const bool serverUnchecked = provider == ProviderId::Endpoint && !endpointCheck(role, id, facts).answered();
    // A cloud service with a key works until a check says otherwise.
    const bool keyUnread = provider == ProviderId::Cloud && cloudKeysUnread(settings);
    if (problem != FallbackProblem::None) {
        report.usable = false;
    } else if (!signInUnseen && !runnerUnchecked && !serverUnchecked && !keyUnread) {
        report.usable = true;
    }
    return report;
}

} // namespace

#ifdef SPEECHER_WITH_QUICK_CLEANUP
// The language a dictation hands cleanup: the one the first speech service
// that can run listens for, else the Spoken Language.
static QString heardLanguage(const AppSettings &settings, const LiveFacts &facts)
{
    for (const QString &id : settings.speech.services.order) {
        if (fallbackProblem(ProviderRole::Speech, id, settings, facts) == FallbackProblem::None) {
            return chainSpeechSettings(settings.speech, id).language;
        }
    }
    return settings.speech.language;
}
#endif

FallbackProblem fallbackProblem(ProviderRole role, const QString &providerId, const AppSettings &settings,
                                const LiveFacts &facts)
{
    const std::optional<ProviderId> provider = parseProviderId(providerId);
    if (role == ProviderRole::Refinement && provider == ProviderId::QuickCleanup) {
#ifdef SPEECHER_WITH_QUICK_CLEANUP
        if (!quickCleanupSupportsSpokenLanguage(heardLanguage(settings, facts))) {
            return FallbackProblem::SpokenLanguage;
        }
#endif
        return facts.quickCleanupInstalled ? FallbackProblem::None : FallbackProblem::NotDownloaded;
    }
    if (provider == ProviderId::Local && role == ProviderRole::Speech) {
        if (!facts.downloadedModels.contains(localModelId(settings.speech))) {
            return FallbackProblem::NoModel;
        }
        return fallbackSkipsSpokenLanguage(settings.speech, providerId) ? FallbackProblem::SpokenLanguage
                                                                         : FallbackProblem::None;
    }
    if (provider == ProviderId::Local) {
        const QString runner = settings.refinement.localRunner.runner;
        // The Local Runner refuses to clean up without a model.
        if (!runner.isEmpty()
            && settings.refinement.localRunner.lacksModel(settings.refinement.services.choice(providerId).model)) {
            return FallbackProblem::NoModel;
        }
        const bool running = std::any_of(facts.runners.cbegin(), facts.runners.cend(),
                                         [&runner](const FoundRunner &found) { return found.id == runner; });
        return facts.runnersChecked && !facts.detectingRunners && !running ? FallbackProblem::NoRunner
                                                                            : FallbackProblem::None;
    }
    if (role == ProviderRole::Speech && fallbackSkipsSpokenLanguage(settings.speech, providerId)) {
        return FallbackProblem::SpokenLanguage;
    }
    if ((provider == ProviderId::Endpoint || provider == ProviderId::Cloud)
        && serverUrl(role, providerId, settings).isEmpty()) {
        return FallbackProblem::NoServer;
    }
    if (provider == ProviderId::Cloud && !cloudKeysUnread(settings)
        && cloudServiceKey(settings.speech, providerId).isEmpty()) {
        return FallbackProblem::NoKey;
    }
    if (provider == ProviderId::Endpoint || provider == ProviderId::Cloud) {
        const EndpointCheckFacts check = endpointCheck(role, providerId, facts);
        if (check.answered() && !check.ok) {
            return FallbackProblem::CheckFailed;
        }
    }
    if (!facts.signedIn.value(providerId, true)) {
        return FallbackProblem::SignedOut;
    }
    return facts.reachability == Reachability::Offline && needsInternet(role, providerId, settings)
        ? FallbackProblem::Offline
        : FallbackProblem::None;
}

bool needsInternet(ProviderRole role, const QString &providerId, const AppSettings &settings)
{
    const std::optional<ProviderId> provider = parseProviderId(providerId);
    if (provider == ProviderId::Endpoint || provider == ProviderId::Cloud) {
        return !isLocalNetworkServer(serverUrl(role, providerId, settings));
    }
    return provider == ProviderId::Gemini || providerSignsIn(providerId);
}

ProviderFailure noInternetFailure()
{
    return {ProviderFailureKind::Network, QStringLiteral("No internet connection")};
}

QList<ProviderReport> providerReports(const AppSettings &settings, const LiveFacts &facts,
                                      const QStringList &speechProviders,
                                      const QStringList &refinementProviders, const ProviderLabels &labels)
{
    QList<ProviderReport> reports;
    for (const QString &id : speechProviders) {
        reports.append(providerReport(ProviderRole::Speech, id, labels(ProviderRole::Speech, id), settings, facts));
    }
    for (const QString &id : refinementProviders) {
        reports.append(
            providerReport(ProviderRole::Refinement, id, labels(ProviderRole::Refinement, id), settings, facts));
    }
    return reports;
}

QList<QStringList> providerReportTable(const QList<ProviderReport> &reports)
{
    const auto state = [](std::optional<bool> known) {
        if (!known) {
            return QStringLiteral("Unknown");
        }
        return *known ? QStringLiteral("Yes") : QStringLiteral("No");
    };
    QList<QStringList> rows{{QStringLiteral("Role"), QStringLiteral("ID"), QStringLiteral("Name"),
                             QStringLiteral("Configured"), QStringLiteral("Signed in"), QStringLiteral("Usable"),
                             QStringLiteral("Problem")}};
    for (const ProviderReport &report : reports) {
        rows.append({report.role == ProviderRole::Speech ? QStringLiteral("Speech") : QStringLiteral("Refinement"),
                     report.id, report.label, state(report.configured),
                     report.signsIn ? state(report.signedIn) : QStringLiteral("-"), state(report.usable),
                     report.problem});
    }
    return rows;
}

bool failedOffline(ProviderRole role, const QString &providerId, ProviderFailureKind kind,
                   const AppSettings &settings, Reachability reachability)
{
    return (kind == ProviderFailureKind::Network || kind == ProviderFailureKind::Timeout)
        && reachability == Reachability::Offline && needsInternet(role, providerId, settings);
}

QString geminiSignInHelp(SignInMethod method)
{
    switch (method) {
    case SignInMethod::Cli:
        return QStringLiteral("Run agy login to sign in to Gemini.");
    case SignInMethod::Cliproxy:
        return QStringLiteral("Choose a CLI Proxy API account for Gemini on Models.");
    case SignInMethod::Speecher:
        break;
    }
    return QStringLiteral("Sign in to Gemini on Models.");
}

QString claudeSignInHelp(SignInMethod method)
{
    switch (method) {
    case SignInMethod::Cli:
        return QStringLiteral("Run claude and use /login to sign in to Claude.");
    case SignInMethod::Cliproxy:
        return QStringLiteral("Choose a CLI Proxy API account for Claude on Models.");
    case SignInMethod::Speecher:
        break;
    }
    return QStringLiteral("Sign in to Claude on Models.");
}

bool signInDescribes(const QString &providerId, const AccountSettings &accounts, const AccountSettings &saved)
{
    const std::optional<ProviderId> provider = parseProviderId(providerId);
    if (provider == ProviderId::Gemini) return sameGeminiSignIn(accounts, saved);
    if (isClaude(provider)) return sameClaudeSignIn(accounts, saved);
    if (provider == ProviderId::Codex || provider == ProviderId::AstraPlan || provider == ProviderId::OpenAi) {
        return sameChatGptSignIn(accounts, saved);
    }
    return providerSignsIn(providerId);
}

bool providerSignsIn(const QString &providerId)
{
    const std::optional<ProviderId> provider = parseProviderId(providerId);
    return provider && !providerAccountName(*provider).isEmpty();
}

QString signInName(const QString &providerId, const QString &label)
{
    // A speech provider is named for the account it signs in to; a refinement
    // provider keeps the label its registry gives it.
    const std::optional<ProviderId> provider = parseProviderId(providerId);
    if (provider == ProviderId::Claude || provider == ProviderId::Codex) {
        return providerAccountName(*provider);
    }
    return label;
}

QString notDownloadedText(const QString &label)
{
    return QStringLiteral("%1 isn't downloaded yet.").arg(label);
}

} // namespace speecher
