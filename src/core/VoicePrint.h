#pragma once

#include <QList>
#include <QMap>
#include <QString>

#include <optional>

namespace speecher {

// How a voice sounds, as the numbers model gives it: the closer two are, the
// likelier they are one person's. Prints by two models can't be compared.
struct VoicePrint {
    QString model;
    // Of length 1.
    QList<float> values;

    bool operator==(const VoicePrint &) const = default;
};

// The least speech worth a print, and more than one gains from.
inline constexpr int kLeastVoiceMs = 5000;
inline constexpr int kMostVoiceMs = 60000;

// How close print is to the middle of one person's prints, -1 to 1; nothing
// where none can be compared with it.
std::optional<float> voiceCloseness(const VoicePrint &print, const QList<VoicePrint> &prints);

struct VoiceMatch {
    QString name;
    // Sure enough to name them; otherwise a question for the person.
    bool sure = false;
    // So sure that it can teach their voice.
    bool certain = false;
};

// Whose voice print is, among the prints known of each person; nothing where
// it sounds like none of them.
std::optional<VoiceMatch> matchVoice(const VoicePrint &print, const QMap<QString, QList<VoicePrint>> &known);

} // namespace speecher
