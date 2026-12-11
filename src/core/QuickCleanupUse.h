#pragma once

// Where the refinement settings use Quick cleanup: whether Speecher should
// download it on its own, and whether its download can be deleted.

#include <QStringList>

namespace speecher {

struct RefinementSettings;

// Why Quick cleanup's download can't be deleted now, or None.
enum class QuickCleanupDeleteBlock {
    None,
    // It is first in the refinement Service Order.
    FirstInOrder,
    // A Writing Profile puts it first.
    FirstInProfile,
};

// The Writing Profiles that put Quick cleanup first, in settings order.
QStringList quickCleanupProfiles(const RefinementSettings &refinement);

// Whether Speecher should download Quick cleanup on its own.
bool usesQuickCleanup(const RefinementSettings &refinement);

QuickCleanupDeleteBlock quickCleanupDeleteBlock(const RefinementSettings &refinement);

} // namespace speecher
