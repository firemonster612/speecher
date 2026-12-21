#include "app/CliNames.h"

#include "core/settings/SettingsCodecs.h"

#include <QHash>

namespace speecher {
namespace {

// The cleanup levels the command line names by how much they change.
const QHash<QString, QString> kCleanupCliNames{{QStringLiteral("light_cleanup"), QStringLiteral("light")},
                                               {QStringLiteral("balanced"), QStringLiteral("medium")},
                                               {QStringLiteral("strong_polish"), QStringLiteral("high")}};

// The built-in ids, each named by its id with - for _ unless renamed says
// otherwise.
CliNames cliNamesFor(const QStringList &builtIn, const QHash<QString, QString> &renamed = {})
{
    CliNames names;
    for (const QString &id : builtIn) {
        names.append({id, renamed.value(id, QString(id).replace(QLatin1Char('_'), QLatin1Char('-')))});
    }
    return names;
}

// A Writing Profile as the command line names it: a built-in's label or a
// custom profile's name.
struct NamedProfile {
    QString id;
    QString label;
};

// The built-in profiles, then the custom ones the settings hold.
QList<NamedProfile> writingProfiles()
{
    const QList<WritingProfileSettings> saved = SettingsCodecs().writingProfileSettings();
    QList<NamedProfile> profiles;
    for (const WritingProfileSettings &builtIn : defaultWritingProfileSettings()) {
        profiles.append({builtIn.profile, writingProfileLabel(builtIn.profile, {})});
    }
    for (const WritingProfileSettings &profile : saved) {
        if (!isBuiltInWritingProfile(profile.profile)) {
            profiles.append({profile.profile, profile.name});
        }
    }
    return profiles;
}

// A name with a space is quoted, as a shell needs it.
QString namesOf(const QList<NamedProfile> &profiles)
{
    QStringList names;
    for (const NamedProfile &profile : profiles) {
        names << (profile.label.contains(QLatin1Char(' ')) ? QStringLiteral("\"%1\"").arg(profile.label)
                                                           : profile.label);
    }
    return names.join(QStringLiteral(", "));
}

// A profile's name as the command line gives it: its words joined by -, so
// no shell splits it. --profile takes this or the name itself, in any case.
QString writingProfileCliName(const QString &label)
{
    return label.simplified().replace(QLatin1Char(' '), QLatin1Char('-'));
}

// The profiles a command-line value names by their current name, in any case,
// or that name with - between words.
QList<NamedProfile> writingProfilesNamed(const QList<NamedProfile> &profiles, const QString &value)
{
    const QString wanted = value.trimmed().toLower();
    QList<NamedProfile> matches;
    for (const NamedProfile &profile : profiles) {
        const QString name = profile.label.simplified().toLower();
        if (!name.isEmpty() && (wanted == name || wanted == writingProfileCliName(name))) {
            matches << profile;
        }
    }
    return matches;
}

} // namespace

CliNames cleanupNames()
{
    return cliNamesFor(kBuiltInCleanupLevels, kCleanupCliNames);
}

CliNames toneNames()
{
    return cliNamesFor(kBuiltInTones);
}

QStringList cliNames(const CliNames &choices)
{
    QStringList names;
    for (const auto &[id, name] : choices) {
        names << name;
    }
    return names;
}

std::optional<QString> storedId(const CliNames &choices, const QString &name)
{
    const qsizetype index = cliNames(choices).indexOf(name.toLower());
    return index < 0 ? std::nullopt : std::optional(choices.at(index).first);
}

std::optional<QString> writingProfileNamed(const QString &value, QString *error)
{
    const QList<NamedProfile> profiles = writingProfiles();
    const QList<NamedProfile> matches = writingProfilesNamed(profiles, value);
    if (matches.size() == 1) {
        return matches.first().id;
    }
    if (matches.size() > 1) {
        QStringList described;
        for (const NamedProfile &match : std::as_const(matches)) {
            described << QStringLiteral("%1 (%2)").arg(match.label,
                                                       isBuiltInWritingProfile(match.id) ? QStringLiteral("built-in")
                                                                                         : QStringLiteral("custom"));
        }
        *error = QStringLiteral("Writing profile %1 matches more than one profile: %2. Rename one of them.")
                     .arg(value, described.join(QStringLiteral(", ")));
        return std::nullopt;
    }
    for (const NamedProfile &profile : profiles) {
        if (profile.id == value) {
            return profile.id;
        }
    }
    *error = QStringLiteral("Unknown writing profile: %1 (expected %2)").arg(value, namesOf(profiles));
    return std::nullopt;
}

QString writingProfileNames()
{
    return namesOf(writingProfiles());
}

QStringList writingProfileCompletions()
{
    const QList<NamedProfile> profiles = writingProfiles();
    QStringList names;
    for (const NamedProfile &profile : profiles) {
        const QString name = writingProfileCliName(profile.label);
        if (name.isEmpty()) {
            continue;
        }
        if (!name.startsWith(QLatin1Char('-')) && writingProfilesNamed(profiles, name).size() == 1) {
            names << name;
        } else if (writingProfilesNamed(profiles, profile.id).isEmpty()) {
            names << profile.id;
        }
    }
    return names;
}

} // namespace speecher
