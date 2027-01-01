#include "core/EndpointSettings.h"
#include "core/EndpointUrl.h"
#include "core/SecretStore.h"

namespace speecher {

RefinementEndpoint resolvedRefinementEndpoint(const RefinementSettings &refinement)
{
    return {refinement.server.format, refinement.server.baseUrl, refinement.server.apiKey,
            refinement.services.choice(providerKey(ProviderId::Endpoint)).model};
}

void editRefinementEndpoint(AppSettings &settings, const RefinementEndpointEdit &edit)
{
    ServerSettings &server = settings.refinement.server;
    // A key belongs to its server. Moved to another one, the server has no
    // key until one is entered for it there; a first server keeps a key
    // entered before it.
    const bool movedServer = edit.baseUrl && !QUrl(server.baseUrl.trimmed()).host().isEmpty()
        && !sameOrigin(*edit.baseUrl, server.baseUrl);
    if (movedServer) {
        server.apiKey.clear();
        settings.unreadSecretKeys.removeAll(SecretStore::settingsKey(SecretStore::Secret::RefinementEndpointKey));
    }
    // Stored as typed: a field that is re-read while someone types must not
    // lose the "/" they just entered. Saving and requests drop trailing slashes.
    if (edit.baseUrl && edit.baseUrl->trimmed() != server.baseUrl) server.baseUrl = edit.baseUrl->trimmed();
    if (edit.format) server.format = *edit.format;
    if (edit.model) settings.refinement.services.choice(providerKey(ProviderId::Endpoint)).model = edit.model->trimmed();
}

} // namespace speecher
