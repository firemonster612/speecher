#pragma once

#include <QSettings>

// The migration that gives the settings a default Cleanup Level, which
// Writing Profiles follow unless they choose their own.

namespace speecher {

// Seeds the default and profile choices together once, at startup after migrateRules.
void migrateCleanupLevel(QSettings &settings);

} // namespace speecher
