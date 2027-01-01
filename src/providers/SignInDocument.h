#pragma once

#include "core/ProviderFailure.h"

#include <QByteArray>

#include <optional>

namespace speecher {

// What a browser sign-in's code was traded for: the login as Speecher stores
// it, not stored yet, or why there is none.
struct SignInDocument {
    std::optional<ProviderFailure> failure{};
    QByteArray bytes{};
};

} // namespace speecher
