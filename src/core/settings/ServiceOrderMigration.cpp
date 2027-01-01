#include "core/settings/ServiceOrderMigration.h"

#include "core/AppSettings.h"
#include "core/EndpointUrl.h"
#include "core/ProviderChain.h"
#include "core/settings/ServiceOrderSettingsCodec.h"
#include "core/settings/SettingsKeys.h"

namespace speecher {
namespace {

using ServiceOrderSettingsCodec::legacyRefinementProvider;

ServiceOrder legacySpeechServices(const QSettings &settings)
{
    const QString claude = providerKey(ProviderId::Claude);
    const QString provider = settings.value(SettingsKeys::SpeechProvider, claude).toString();
    ServiceOrder services = defaultSpeechServices();
    services.order = QStringList{provider.isEmpty() ? claude : provider}
        + settings.value(SettingsKeys::SpeechFallbackProviders).toStringList();
    // Settings saved before fallbacks had their own language have none.
    const QString prefix = SettingsKeys::SpeechFallbackLanguages + QLatin1Char('/');
    for (const QString &key : settings.allKeys()) {
        if (key.startsWith(prefix)) {
            services.choice(key.mid(prefix.size())).language = settings.value(key).toString();
        }
    }
    services.choice(providerKey(ProviderId::Local)).model =
        settings.value(SettingsKeys::LocalModel, localModelId(SpeechSettings{})).toString();
    services.choice(providerKey(ProviderId::Endpoint)).model =
        settings.value(SettingsKeys::SpeechEndpointModel).toString().trimmed();
    return services;
}

// The refinement order an older release saved, and in enabled whether it
// cleaned up words at all. A model or effort missing or unknown reads as the
// default's.
ServiceOrder legacyRefinementServices(const QSettings &settings, bool *enabled)
{
    const QString key = SettingsKeys::RefinementProvider;
    const QString provider = settings.contains(key) ? settings.value(key).toString() : legacyRefinementProvider();
    *enabled = provider != kNoRefinementProvider;
    ServiceOrder services = defaultRefinementServices();
    // None kept no order, nor did a release that saved only a model or
    // effort: both start from the default, first the provider the coding
    // apps installed suggest.
    if (*enabled && (settings.contains(key) || settings.contains(SettingsKeys::RefinementFallbackProviders))) {
        services.order = QStringList{provider} + settings.value(SettingsKeys::RefinementFallbackProviders).toStringList();
    } else {
        services.order.first() = legacyRefinementProvider();
    }
    const auto speedOf = [&settings](const QString &fastModeKey, bool fastByDefault) {
        return settings.value(fastModeKey, fastByDefault).toBool() ? QStringLiteral("fast") : QStringLiteral("standard");
    };
    const QString openAi = providerKey(ProviderId::OpenAi);
    const QString anthropic = providerKey(ProviderId::Anthropic);
    services.choice(openAi) = {openAi, settings.value(SettingsKeys::OpenAiModel).toString(), {},
                               settings.value(SettingsKeys::OpenAiEffort).toString(),
                               settings.value(SettingsKeys::OpenAiSpeed).toString()};
    services.choice(anthropic) = {anthropic, settings.value(SettingsKeys::AnthropicModel).toString(), {},
                                  settings.value(SettingsKeys::AnthropicEffort).toString(),
                                  speedOf(SettingsKeys::AnthropicFastMode, false)};
    services.choice(providerKey(ProviderId::Local)).model =
        settings.value(SettingsKeys::LocalRunnerModel).toString().trimmed();
    services.choice(providerKey(ProviderId::Endpoint)).model =
        settings.value(SettingsKeys::RefinementEndpointModel).toString().trimmed();
    // ChatGPT's Speed replaced its Fast mode, which a missing or unknown
    // speed still follows.
    ServiceOrder fallbacks = defaultRefinementServices();
    fallbacks.choice(openAi).speed = speedOf(SettingsKeys::OpenAiFastMode, true);
    return ServiceOrderSettingsCodec::withValidRefinementChoices(services, fallbacks);
}

} // namespace

void migrateServiceOrder(QSettings &settings, bool existingInstall)
{
    constexpr int currentMigrationVersion = 2;
    const int version = settings.value(SettingsKeys::ServiceOrderMigrationVersion, 0).toInt();
    if (version >= currentMigrationVersion) return;
    settings.setValue(SettingsKeys::ServiceOrderMigrationVersion, currentMigrationVersion);
    if (!existingInstall) return;
    if (version == 1) {
        // The previous release left unchanged defaults out of the settings file.
        if (!settings.contains(SettingsKeys::SpeechServices)) {
            ServiceOrder services = defaultSpeechServices();
            services.order = {providerKey(ProviderId::Claude)};
            ServiceOrderSettingsCodec::storeSpeech(settings, services);
        }
        if (!settings.contains(SettingsKeys::RefinementServices)) {
            ServiceOrder services = defaultRefinementServices();
            services.order.first() = legacyRefinementProvider();
            ServiceOrderSettingsCodec::storeChosenRefinement(settings, services);
        }
        return;
    }
    if (!settings.contains(SettingsKeys::SpeechServices)) {
        ServiceOrderSettingsCodec::storeSpeech(settings, legacySpeechServices(settings));
    }
    if (!settings.contains(SettingsKeys::RefinementServices)) {
        bool enabled = true;
        // Saved even when it matches the default: the person's saved order
        // is a choice.
        ServiceOrderSettingsCodec::storeChosenRefinement(settings, legacyRefinementServices(settings, &enabled));
        if (!settings.contains(SettingsKeys::RefinementEnabled)) {
            settings.setValue(SettingsKeys::RefinementEnabled, enabled);
        }
    }
    // The CLI Proxy preset becomes the server at the proxy's address with no
    // key of its own. A key kept for
    // a Custom server entered before is let go, so it doesn't go to the
    // proxy; the preset stays for an older release.
    if (settings.value(SettingsKeys::RefinementEndpointPreset).toString() == QStringLiteral("cliproxy")) {
        settings.setValue(SettingsKeys::RefinementEndpointBaseUrl,
                          endpointApiBase(settings.value(SettingsKeys::CliproxyBaseUrl).toString()));
        settings.remove(SettingsKeys::RefinementEndpointApiKey);
        QStringList inKeyring = settings.value(SettingsKeys::SecretsInKeyring).toStringList();
        if (inKeyring.removeAll(QStringLiteral("refinement-endpoint-key")) > 0) {
            settings.setValue(SettingsKeys::SecretsInKeyring, inKeyring);
        }
    }
}

} // namespace speecher
