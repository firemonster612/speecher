#pragma once

#include <QSettings>

namespace speecher {

// Keeps one-pass cleanup for installs that had Astra first in the speech Service Order.
void migrateAstraCleanup(QSettings &settings);

} // namespace speecher
