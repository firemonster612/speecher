#include "core/settings/CleanupLevelMigration.h"

#include "core/Target.h"
#include "core/settings/SettingsKeys.h"
#include "core/settings/SettingsCodecs.h"

#include <QJsonObject>

namespace speecher {

void migrateCleanupLevel(QSettings &settings)
{
    if (settings.contains(SettingsKeys::RefinementCleanupLevel)) {
        return;
    }

    const QString profileKey = QStringLiteral("profile");
    const QString levelKey = QStringLiteral("cleanupStrength");
    QJsonArray profiles = storedArray(settings, SettingsKeys::WritingProfiles);
    QString oldLevel;
    if (profiles.isEmpty()) {
        oldLevel = settings.value(SettingsKeys::RefinementStyle).toString();
    } else {
        for (const QJsonValue &item : std::as_const(profiles)) {
            const QJsonObject profile = item.toObject();
            if (writingProfileFromName(profile.value(profileKey).toString()) == WritingProfile::Other) {
                oldLevel = profile.value(levelKey).toString().trimmed().toLower();
                break;
            }
        }
    }

    const QString level = isDefaultCleanupLevel(oldLevel) ? oldLevel : kDefaultCleanupLevel;
    if (!profiles.isEmpty()) {
        QStringList storedIds;
        for (QJsonValueRef item : profiles) {
            QJsonObject profile = item.toObject();
            storedIds.append(writingProfileFromName(profile.value(profileKey).toString()));
            // Before inheritance, a missing or unknown level read as Medium.
            QString stored = profile.value(levelKey).toString().trimmed().toLower();
            if (!kBuiltInCleanupLevels.contains(stored)) {
                stored = kDefaultCleanupLevel;
            }
            profile.insert(levelKey, stored == level ? QString() : stored);
            item = profile;
        }
        if (level != kDefaultCleanupLevel) {
            // Before inheritance, a missing built-in used Medium. A missing AI coding
            // profile still takes Work's tuning when read.
            for (const WritingProfileSettings &profile : defaultWritingProfileSettings()) {
                if (profile.profile != WritingProfile::AiCoding && !storedIds.contains(profile.profile)) {
                    profiles.append(QJsonObject{{profileKey, profile.profile}, {levelKey, kDefaultCleanupLevel}});
                }
            }
        }
        settings.setValue(SettingsKeys::WritingProfiles, QJsonDocument(profiles).toJson(QJsonDocument::Compact));
    }
    settings.setValue(SettingsKeys::RefinementCleanupLevel, level);
}

} // namespace speecher
