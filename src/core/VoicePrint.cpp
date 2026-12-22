#include "core/VoicePrint.h"

#include <algorithm>
#include <cmath>
#include <numeric>

namespace speecher {
namespace {

// Measured with CAM++. In recorded meetings of 20 people, each known from one
// and heard for 20 seconds in another, everyone was at 0.60 or more and no
// stranger came closer than 0.58; for 26 people through the codecs and noise of
// calls that was 76 to 100 in 100, and 0.53.
constexpr float kSure = 0.60F;
constexpr float kLikely = 0.48F;
// How much closer than the next person a sure one is.
constexpr float kMargin = 0.10F;
// What teaches a voice without the person saying so. Over a dozen meetings of
// the same people it taught nobody a wrong voice, and those named without a
// question went from 90 to 98 in 100.
constexpr float kCertain = 0.65F;
constexpr float kCertainMargin = 0.20F;

float dot(const QList<float> &a, const QList<float> &b)
{
    return std::inner_product(a.cbegin(), a.cend(), b.cbegin(), 0.0F);
}

} // namespace

std::optional<float> voiceCloseness(const VoicePrint &print, const QList<VoicePrint> &prints)
{
    QList<float> middle(print.values.size(), 0.0F);
    for (const VoicePrint &one : prints) {
        if (one.model == print.model && one.values.size() == middle.size()) {
            std::ranges::transform(middle, one.values, middle.begin(), std::plus());
        }
    }
    const float length = std::sqrt(dot(middle, middle));
    return length > 0 ? std::optional(dot(print.values, middle) / length) : std::nullopt;
}

std::optional<VoiceMatch> matchVoice(const VoicePrint &print, const QMap<QString, QList<VoicePrint>> &known)
{
    QString name;
    float best = -1;
    float next = -1;
    for (auto person = known.cbegin(); person != known.cend(); ++person) {
        const float close = voiceCloseness(print, person.value()).value_or(-1);
        if (close > best) {
            next = best;
            best = close;
            name = person.key();
        } else {
            next = std::max(next, close);
        }
    }
    if (best < kLikely) {
        return std::nullopt;
    }
    return VoiceMatch{name, best >= kSure && best - next >= kMargin,
                      best >= kCertain && best - next >= kCertainMargin};
}

} // namespace speecher
