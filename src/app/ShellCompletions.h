#pragma once

#include "app/CommandLine.h"

#include <QString>
#include <QStringList>

namespace speecher {

// The lists a completion script asks `speecher completions --list <list>` for
// each time it completes, because the settings change them.
inline const QString kCompletionProfiles = QStringLiteral("profiles");
inline const QString kCompletionTones = QStringLiteral("tones");
inline const QString kCompletionCleanupLevels = QStringLiteral("cleanup");

inline const QStringList kCompletionShells{QStringLiteral("bash"), QStringLiteral("zsh"), QStringLiteral("fish")};

// The script that completes commands and options in shell, one of
// kCompletionShells, or empty for any other.
QString completionScript(const QString &shell, const CliOptions &options, const QList<CliCommand> &commands);

} // namespace speecher
