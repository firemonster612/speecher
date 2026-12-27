#include "core/ProviderTable.h"

#include "core/CloudSpeechServices.h"

#include <algorithm>
#include <iterator>

namespace speecher {

namespace {

const struct ProviderInfo {
    ProviderId id;
    // Null for Cloud, whose keys are its rows'.
    const char *key;
    bool speech;
    bool refinement;
    // Null for one that needs no sign-in.
    const char *account;
} kProviders[] = {
    {ProviderId::Gemini, "gemini-ai", true, true, nullptr},
    {ProviderId::Claude, "claude", true, false, "Claude"},
    {ProviderId::Codex, "codex", true, false, "ChatGPT"},
    {ProviderId::AstraPlan, "chatgpt-astra", true, false, "ChatGPT"},
    {ProviderId::OpenAi, "openai", false, true, "ChatGPT"},
    {ProviderId::Anthropic, "anthropic", false, true, "Claude"},
    {ProviderId::Local, "local", true, true, nullptr},
    {ProviderId::QuickCleanup, "quickcleanup", false, true, nullptr},
    {ProviderId::Endpoint, "endpoint", true, true, nullptr},
    {ProviderId::Cloud, nullptr, true, false, nullptr},
};

const ProviderInfo &info(ProviderId id)
{
    return *std::find_if(std::cbegin(kProviders), std::cend(kProviders),
                         [id](const ProviderInfo &provider) { return provider.id == id; });
}

} // namespace

std::optional<ProviderId> parseProviderId(const QString &key)
{
    const auto found = std::find_if(std::cbegin(kProviders), std::cend(kProviders), [&key](const ProviderInfo &provider) {
        return provider.key && key == QLatin1String(provider.key);
    });
    if (found != std::cend(kProviders)) {
        return found->id;
    }
    return findCloudSpeechService(key) ? std::optional(ProviderId::Cloud) : std::nullopt;
}

QString providerKey(ProviderId id)
{
    return QLatin1String(info(id).key);
}

bool providerServes(ProviderId id, ProviderRole role)
{
    return role == ProviderRole::Speech ? info(id).speech : info(id).refinement;
}

QString providerAccountName(ProviderId id)
{
    return QLatin1String(info(id).account);
}

bool servicePicksModel(ProviderRole role, const QString &providerKey)
{
    const std::optional<ProviderId> id = parseProviderId(providerKey);
    if (!id || !providerServes(*id, role)) {
        return false;
    }
    if (id == ProviderId::Cloud) {
        return !findCloudSpeechService(providerKey)->models.isEmpty();
    }
    if (id == ProviderId::QuickCleanup) {
        return false;
    }
    return role == ProviderRole::Refinement || id == ProviderId::Gemini || id == ProviderId::Local || id == ProviderId::Endpoint;
}

} // namespace speecher
