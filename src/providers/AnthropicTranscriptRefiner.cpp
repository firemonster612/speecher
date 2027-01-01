#include "providers/AnthropicTranscriptRefiner.h"

#include "core/CliToolDiscovery.h"
#include "core/ProviderReadiness.h"
#include "providers/AnthropicAuthProvider.h"
#include "providers/ClaudeCredentials.h"
#include "providers/ProviderProbe.h"

#include <memory>

namespace speecher {
namespace {

ServiceChoice claudeChoice(const RefinementSettings &settings)
{
    return settings.services.choice(providerKey(ProviderId::Anthropic));
}

} // namespace

AnthropicTranscriptRefiner::AnthropicTranscriptRefiner(QObject *parent)
    : TranscriptRefiner(parent)
{
    connect(&m_claudeCode, &ClaudeCodeRefiner::delta, this, &AnthropicTranscriptRefiner::delta);
    connect(&m_claudeCode, &ClaudeCodeRefiner::completed, this, &AnthropicTranscriptRefiner::completed);
    connect(&m_claudeCode, &ClaudeCodeRefiner::failed, this, &AnthropicTranscriptRefiner::failed);
    connect(&m_claudeCode, &ClaudeCodeRefiner::unavailable, this, [this] { m_retryWithToken(); });
    connect(&m_claudeCode, &ClaudeCodeRefiner::modelNotFound, this, [this](const QString &model) {
        m_missingModels.insert(model);
        m_retryWithToken();
    });
    connect(&m_api, &AnthropicApiRefiner::delta, this, &AnthropicTranscriptRefiner::delta);
    connect(&m_api, &AnthropicApiRefiner::completed, this, &AnthropicTranscriptRefiner::completed);
    connect(&m_api, &AnthropicApiRefiner::failed, this, &AnthropicTranscriptRefiner::failed);
}

// The one choice between the two.
bool AnthropicTranscriptRefiner::usesClaudeCode(const RefinementSettings &settings, const AccountSettings &accounts) const
{
    return accounts.claudeSignIn == SignInMethod::Cli && CliToolDiscovery::isClaudeCodeInstalled()
        && !m_missingModels.contains(claudeChoice(settings).model) && !m_claudeCode.startFailure();
}

PreparationJob AnthropicTranscriptRefiner::tokenJob(const AccountSettings &accounts)
{
    auto accessToken = std::make_shared<QString>();
    // With no token to turn to, why Claude Code didn't start is the reason.
    const auto claudeCodeFailure = accounts.claudeSignIn == SignInMethod::Cli ? m_claudeCode.startFailure() : std::nullopt;
    return {
        .run = [accounts, accessToken, claudeCodeFailure] {
            // Read here once for the request's user agent, as it may run claude.
            ClaudeCredentials::installedVersion();
            const AnthropicAuth auth = AnthropicAuthProvider(accounts).resolve(true);
            *accessToken = auth.accessToken;
            const std::optional<ProviderFailure> failure = auth.failure();
            return failure && claudeCodeFailure ? claudeCodeFailure : failure;
        },
        .apply = [this, accessToken](const std::optional<ProviderFailure> &) { m_accessToken = *accessToken; },
    };
}

std::optional<PreparationJob> AnthropicTranscriptRefiner::createRefreshJob(const RefinementSettings &settings,
                                                                           const AccountSettings &accounts)
{
    if (usesClaudeCode(settings, accounts)) {
        // refine() reads it again if it comes to that.
        m_accessToken.clear();
        return m_claudeCode.createRefreshJob(settings, accounts);
    }
    m_claudeCode.cancel();
    return tokenJob(accounts);
}

std::optional<ProviderFailure> AnthropicTranscriptRefiner::prepare(const RefinementSettings &settings,
                                                                  const AccountSettings &accounts)
{
    if (usesClaudeCode(settings, accounts)) {
        // Where it can't start, refine() turns to the token.
        m_claudeCode.prepare(settings, accounts);
        return std::nullopt;
    }
    if (!m_accessToken.isEmpty()) return std::nullopt;
    return ProviderFailure{ProviderFailureKind::Authentication, claudeSignInHelp(accounts.claudeSignIn)};
}

void AnthropicTranscriptRefiner::refine(const QString &rawTranscript,
                                        const QStringList &vocabulary,
                                        const RefinementContext &context,
                                        const RefinementSettings &settings,
                                        const AccountSettings &accounts)
{
    const ServiceChoice choice = claudeChoice(settings);
    const quint64 request = ++m_request;
    m_retryWithToken = [=, this] {
        const PreparationJob job = tokenJob(accounts);
        runProviderProbe<std::optional<ProviderFailure>>(
            this, this, job.run, [=, this](const std::optional<ProviderFailure> &failure) {
                if (request != m_request) return;
                job.apply(failure);
                if (failure) emit failed(*failure);
                else refine(rawTranscript, vocabulary, context, settings, accounts);
            });
    };
    if (usesClaudeCode(settings, accounts)) {
        m_claudeCode.refine(rawTranscript, vocabulary, context, settings, accounts);
        return;
    }
    if (m_accessToken.isEmpty()) {
        m_retryWithToken();
        return;
    }
    m_api.refine(rawTranscript, vocabulary, m_accessToken, settings.anthropicEndpointBase, choice.model, choice.effort,
                 choice.speed == QStringLiteral("fast"), settings.style, context);
}

void AnthropicTranscriptRefiner::cancel()
{
    ++m_request;
    m_claudeCode.cancel();
    m_api.cancel();
}

} // namespace speecher
