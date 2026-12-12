#pragma once

// What one edit after pasting shows Speecher should have written instead:
// the evidence a Learned Correction is learned from.

#include <QString>

#include <optional>

namespace speecher {

struct CorrectionEvidence {
    QString original;
    QString corrected;
    double confidence = 0.0;
    // The edit unambiguously corrects a mishearing. Evidence from a text
    // diff alone does not establish that the original is safe to replace.
    bool allowReplacement = false;
};

std::optional<CorrectionEvidence> analyzeCorrection(const QString &inserted,
                                                    const QString &edited);

} // namespace speecher
