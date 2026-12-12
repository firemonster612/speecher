#include "providers/AnthropicTranscriptRefiner.h"

#include "core/EndpointUrl.h"
#include "providers/AnthropicApiRefiner.h"
#include "providers/ClaudeCodeRefiner.h"

namespace speecher {
namespace {

std::optional<ProviderFailure> proxyConfigurationFailure(const AccountSettings &accounts)
{
    if (accounts.cliproxyBaseUrl.isEmpty()) {
        return ProviderFailure{ProviderFailureKind::Unavailable,
                               QStringLiteral("Set a CLI Proxy API server URL to use Claude for text refinement.")};
    }
    if (accounts.cliproxyApiKey.isEmpty()) {
        return ProviderFailure{ProviderFailureKind::Unavailable,
                               QStringLiteral("CLI Proxy API key is not set (cliproxy/apiKey)")};
    }
    return std::nullopt;
}

} // namespace

AnthropicTranscriptRefiner::AnthropicTranscriptRefiner(QObject *parent)
    : TranscriptRefiner(parent)
    , m_apiRefiner(new AnthropicApiRefiner(this))
    , m_claudeCode(new ClaudeCodeRefiner(this))
{
    connect(m_apiRefiner, &AnthropicApiRefiner::delta, this, &AnthropicTranscriptRefiner::delta);
    connect(m_apiRefiner, &AnthropicApiRefiner::completed, this, &AnthropicTranscriptRefiner::completed);
    connect(m_apiRefiner, &AnthropicApiRefiner::failed, this, &AnthropicTranscriptRefiner::failed);
    connect(m_claudeCode, &ClaudeCodeRefiner::delta, this, &AnthropicTranscriptRefiner::delta);
    connect(m_claudeCode, &ClaudeCodeRefiner::completed, this, &AnthropicTranscriptRefiner::completed);
    connect(m_claudeCode, &ClaudeCodeRefiner::failed, this, &AnthropicTranscriptRefiner::failed);
}

std::optional<PreparationJob> AnthropicTranscriptRefiner::createRefreshJob(const RefinementSettings &settings,
                                                                           const AccountSettings &accounts)
{
    if (accounts.anthropicAuthMode != AnthropicAuthMode::Cliproxy) {
        return m_claudeCode->createRefreshJob(settings, accounts);
    }
    m_claudeCode->cancel();
    return std::nullopt;
}

std::optional<ProviderFailure> AnthropicTranscriptRefiner::prepare(const RefinementSettings &settings,
                                                                  const AccountSettings &accounts)
{
    if (accounts.anthropicAuthMode != AnthropicAuthMode::Cliproxy) {
        return m_claudeCode->prepare(settings, accounts);
    }
    m_claudeCode->cancel();
    return proxyConfigurationFailure(accounts);
}

void AnthropicTranscriptRefiner::refine(const QString &rawTranscript,
                                        const QStringList &vocabulary,
                                        const RefinementContext &context,
                                        const RefinementSettings &settings,
                                        const AccountSettings &accounts)
{
    m_apiRefiner->cancel();
    if (accounts.anthropicAuthMode != AnthropicAuthMode::Cliproxy) {
        m_claudeCode->refine(rawTranscript, vocabulary, context, settings, accounts);
        return;
    }
    if (const auto failure = prepare(settings, accounts)) {
        emit failed(*failure);
        return;
    }
    const ServiceChoice choice = settings.services.choice(providerKey(ProviderId::Anthropic));
    m_apiRefiner->refine(rawTranscript, vocabulary, accounts.cliproxyApiKey,
                         endpointApiBase(accounts.cliproxyBaseUrl), choice.model, choice.effort,
                         choice.speed == QStringLiteral("fast"), settings.style, context);
}

void AnthropicTranscriptRefiner::cancel()
{
    m_claudeCode->cancel();
    m_apiRefiner->cancel();
}

} // namespace speecher
