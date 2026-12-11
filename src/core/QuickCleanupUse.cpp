#include "core/QuickCleanupUse.h"

#include "core/AppSettings.h"
#include "core/ProviderTable.h"

namespace speecher {

QStringList quickCleanupProfiles(const RefinementSettings &refinement)
{
    const QString service = providerKey(ProviderId::QuickCleanup);
    QStringList profiles;
    for (const WritingProfileSettings &profile : refinement.writingProfiles) {
        if (profile.refinementFirst && profile.refinementFirst->service == service) {
            profiles.append(profile.profile);
        }
    }
    return profiles;
}

bool usesQuickCleanup(const RefinementSettings &refinement)
{
    return refinement.enabled
        && (refinement.services.order.contains(providerKey(ProviderId::QuickCleanup))
            || !quickCleanupProfiles(refinement).isEmpty());
}

QuickCleanupDeleteBlock quickCleanupDeleteBlock(const RefinementSettings &refinement)
{
    if (refinement.services.main() == providerKey(ProviderId::QuickCleanup)) {
        return QuickCleanupDeleteBlock::FirstInOrder;
    }
    return quickCleanupProfiles(refinement).isEmpty() ? QuickCleanupDeleteBlock::None
                                                      : QuickCleanupDeleteBlock::FirstInProfile;
}

} // namespace speecher
