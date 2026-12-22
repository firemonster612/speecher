#pragma once

#include "core/VoicePrint.h"

#include <QMap>

#include <optional>

namespace speecher {

// The speech that says who someone is among the voices in a call, and the more
// that shows a voice is none of them.
inline constexpr int kLeastKnownVoiceMs = 1500;
inline constexpr int kLeastNewVoiceMs = 2000;

// Who the voices in one call are. A speaker tracker has only so many labels, so
// it gives several people one once there are more of them; how they sound tells
// them apart.
class CallVoices {
public:
    // Who said a piece the tracker gave label, which sounds like print and has
    // speechMs of speech. Speakers count from 1, in the order they are found.
    int speakerOf(int label, const VoicePrint &print, qint64 speechMs);
    // Who said a piece the tracker gave label while it had labels left, when it
    // tells people apart better than their voices do. Learns how they sound.
    int speakerByLabel(int label, const VoicePrint &print);
    // Who a piece too short to tell is likeliest to be: the last one heard
    // under its label.
    int speakerOf(int label);
    // Who said a piece the tracker has no label for; nobody known where it is
    // too short to be sure of someone new.
    std::optional<int> speakerOf(const VoicePrint &print, qint64 speechMs);

private:
    struct Closest {
        int speaker = 0;
        float closeness = -1;
    };
    Closest closestTo(const VoicePrint &print) const;
    // Unless it is too unlike what is already known of them.
    void remember(int speaker, const VoicePrint &print);

    int m_speakers = 0;
    // Each speaker's prints.
    QMap<int, QList<VoicePrint>> m_voices;
    // By label: the first speaker it stood for, and the last.
    QMap<int, int> m_owners;
    QMap<int, int> m_latest;
};

} // namespace speecher
