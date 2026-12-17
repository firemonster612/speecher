#include "core/settings/AstraCleanupMigration.h"

#include "core/AppSettings.h"
#include "core/settings/ServiceOrderSettingsCodec.h"
#include "core/settings/SettingsKeys.h"

namespace speecher {

void migrateAstraCleanup(QSettings &settings)
{
    constexpr int currentMigrationVersion = 1;
    if (settings.value(SettingsKeys::AstraCleanupMigrationVersion, 0).toInt() >= currentMigrationVersion) {
        return;
    }
    if (settings.contains(SettingsKeys::SpeechServices)) {
        const ServiceOrder speech = ServiceOrderSettingsCodec::speech(settings);
        if (usesAstraSpeech(speech, speech.main())) {
            const QString openAi = providerKey(ProviderId::OpenAi);
            ServiceOrder refinement = ServiceOrderSettingsCodec::refinement(settings).withMain(openAi);
            refinement.choice(openAi).model = QStringLiteral("gpt-6.3-astra");
            ServiceOrderSettingsCodec::storeChosenRefinement(settings, refinement);
        }
    }
    settings.setValue(SettingsKeys::AstraCleanupMigrationVersion, currentMigrationVersion);
}

} // namespace speecher
