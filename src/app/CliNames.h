#pragma once

// The names the command line gives what the settings keep by id: cleanup
// levels, tones and Writing Profiles.

#include <QList>
#include <QString>
#include <QStringList>

#include <optional>
#include <utility>

namespace speecher {

// Each stored id and the name the command line gives it. Made from the ids
// rather than the settings labels, so renaming a label never changes the
// command line.
using CliNames = QList<std::pair<QString, QString>>;

CliNames cleanupNames();
CliNames toneNames();
QStringList cliNames(const CliNames &choices);
// The stored id for a command-line name, or nothing for a name not offered.
std::optional<QString> storedId(const CliNames &choices, const QString &name);

// The id of the Writing Profile a command-line value names: its current name,
// in any case, or that name with - between words. Failing that, an exact id,
// which is how a command hands the profile to the daemon it starts. Sets error
// when the value names no profile or more than one.
std::optional<QString> writingProfileNamed(const QString &value, QString *error);
// The profiles' current names, for --help and errors.
QString writingProfileNames();
// The name `completions --list profiles` offers for each profile, one that
// --profile takes for it alone: its command-line name, or its id where
// another profile has that name too or the name starts with -, as --help
// and --version do, which the command line reads before --profile.
QStringList writingProfileCompletions();

} // namespace speecher
