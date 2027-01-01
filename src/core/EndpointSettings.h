#pragma once

#include "core/AppSettings.h"
#include <optional>

namespace speecher {

// The refinement server as a request reaches it: its format, API base, the
// key it sends and the "endpoint" entry's model.
struct RefinementEndpoint {
    QString format;
    QString apiBase;
    QString apiKey;
    QString model;
    bool operator==(const RefinementEndpoint &) const = default;
};

RefinementEndpoint resolvedRefinementEndpoint(const RefinementSettings &refinement);

// Only engaged fields are user edits. The key is saved apart, through
// Accounts.
struct RefinementEndpointEdit {
    std::optional<QString> format{};
    std::optional<QString> baseUrl{};
    std::optional<QString> model{};
};
void editRefinementEndpoint(AppSettings &settings, const RefinementEndpointEdit &edit);

} // namespace speecher
