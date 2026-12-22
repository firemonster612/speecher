#include "core/VoicePrint.h"

#include <algorithm>
#include <cmath>
#include <numeric>

namespace speecher {
namespace {

// Measured with CAM++ on 26 people, each known from one recording and heard in
// another through the codecs and noise of calls: a stranger never came closer
// than 0.52, and the person themself was at 0.60 or more 80 to 100 times in 100.
constexpr float kSure = 0.60F;
constexpr float kLikely = 0.48F;
// How much closer than the next person a sure one is.
constexpr float kMargin = 0.10F;

float dot(const QList<float> &a, const QList<float> &b)
{
    return std::inner_product(a.cbegin(), a.cend(), b.cbegin(), 0.0F);
}

// How close print is to the middle of a person's prints, -1 to 1.
std::optional<float> closeness(const VoicePrint &print, const QList<VoicePrint> &prints)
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

} // namespace

std::optional<VoiceMatch> matchVoice(const VoicePrint &print, const QMap<QString, QList<VoicePrint>> &known)
{
    QString name;
    float best = -1;
    float next = -1;
    for (auto person = known.cbegin(); person != known.cend(); ++person) {
        const float close = closeness(print, person.value()).value_or(-1);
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
    return VoiceMatch{name, best >= kSure && best - next >= kMargin};
}

} // namespace speecher
