#pragma once

#include <QString>
#include <QStringList>

namespace speecher {

// `speecher completions <shell>` prints the shell's completion script, and
// `completions --list <list>`, which those scripts run, one name a line.
// Reads the settings without starting Speecher, so completing stays quick.
// Returns an error message for a usage mistake.
QString printCompletions(const QStringList &arguments);

} // namespace speecher
