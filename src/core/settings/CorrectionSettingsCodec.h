#pragma once

#include "core/LearnedCorrection.h"

#include <QSettings>

// Learning corrections: whether it is on, and the evidence that is not yet a
// Learned Correction (vocabulary/correctionEvidence).

namespace speecher::CorrectionSettingsCodec {

bool learningEnabled(const QSettings &settings);
void storeLearningEnabled(QSettings &settings, bool value);
// Records evidence from one dictation. Callers deduplicate evidence within
// a dictation. Returns whether the Vocabulary changed.
bool recordEvidence(QSettings &settings, const CorrectionEvidence &evidence,
                    const QString &applicationId);

} // namespace speecher::CorrectionSettingsCodec
