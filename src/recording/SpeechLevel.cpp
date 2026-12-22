#include "recording/SpeechLevel.h"

#include <algorithm>

namespace speecher {
namespace {

// Under this is silence put there, as in a pause or from a muted call, which
// says nothing of the background.
constexpr float kSilence = 0.0001f;
// Speech is never quieter than this.
constexpr float kQuietestSpeech = 0.002f;
// How many times as loud as the background speech is.
constexpr float kOverBackground = 8.0f;
constexpr float kEchoShare = 0.1f;

} // namespace

float speechLevel(QList<float> levels, int thresholdPercent)
{
    const float threshold = float(thresholdPercent) / 100.0f;
    levels.removeIf([](float level) { return level < kSilence; });
    if (levels.isEmpty()) {
        return threshold;
    }
    const auto background = levels.begin() + levels.size() / 10;
    std::ranges::nth_element(levels, background);
    return std::min(threshold, std::max(kQuietestSpeech, *background * kOverBackground));
}

bool overEcho(float level, float callLevel)
{
    return level >= callLevel * kEchoShare;
}

} // namespace speecher
