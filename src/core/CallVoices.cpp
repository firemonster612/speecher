#include "core/CallVoices.h"

#include <optional>

namespace speecher {
namespace {

// Measured with CAM++ within one recording, on 26 people through the codecs and
// noise of calls: 2 s of a voice, or more, was under 0.35 to the same one 0 to
// 4 times in 100, and at or over it to another's 1 to 14. 1.5 s was closest to
// its own voice 94 to 100 times in 100.
constexpr float kOther = 0.35F;
// Close enough to be a voice already heard, where the tracker's label is wrong,
// and where it thinks it is someone new.
constexpr float kKnown = 0.50F;
constexpr float kSame = 0.60F;
// How much closer another voice is before it wins over the label's own.
constexpr float kMargin = 0.20F;
constexpr qsizetype kMostPrints = 10;

} // namespace

CallVoices::Closest CallVoices::closestTo(const VoicePrint &print) const
{
    Closest closest;
    for (auto voice = m_voices.cbegin(); voice != m_voices.cend(); ++voice) {
        if (const float closeness = voiceCloseness(print, voice.value()).value_or(-1); closeness > closest.closeness) {
            closest = {voice.key(), closeness};
        }
    }
    return closest;
}

void CallVoices::remember(int speaker, const VoicePrint &print)
{
    QList<VoicePrint> &voice = m_voices[speaker];
    if (voice.size() < kMostPrints && voiceCloseness(print, voice).value_or(1) >= kOther) {
        voice.append(print);
    }
}

int CallVoices::speakerOf(int label, const VoicePrint &print, qint64 speechMs)
{
    const Closest closest = closestTo(print);
    const int owner = m_owners.value(label);
    int speaker = owner;
    if (!m_voices.contains(owner)) {
        // The label's first voice, unless the tracker lost someone and found
        // them again.
        if (closest.closeness >= kSame) {
            speaker = closest.speaker;
        } else if (!owner) {
            speaker = ++m_speakers;
        }
        m_owners.insert(label, speaker);
    } else {
        const float own = voiceCloseness(print, m_voices.value(owner)).value_or(-1);
        if (closest.closeness >= kKnown && (own < kOther || closest.closeness - own >= kMargin)) {
            speaker = closest.speaker;
        } else if (own < kOther && speechMs >= kLeastNewVoiceMs) {
            speaker = ++m_speakers;
        }
    }
    m_latest.insert(label, speaker);
    remember(speaker, print);
    return speaker;
}

std::optional<int> CallVoices::speakerOf(const VoicePrint &print, qint64 speechMs)
{
    const Closest closest = closestTo(print);
    int speaker = closest.speaker;
    if (closest.closeness < kKnown) {
        if (speechMs < kLeastNewVoiceMs) {
            return std::nullopt;
        }
        speaker = ++m_speakers;
    }
    remember(speaker, print);
    return speaker;
}

int CallVoices::speakerByLabel(int label, const VoicePrint &print)
{
    const int speaker = speakerOf(label);
    remember(speaker, print);
    return speaker;
}

int CallVoices::speakerOf(int label)
{
    if (!m_latest.contains(label)) {
        const int speaker = ++m_speakers;
        m_owners.insert(label, speaker);
        m_latest.insert(label, speaker);
    }
    return m_latest.value(label);
}

} // namespace speecher
