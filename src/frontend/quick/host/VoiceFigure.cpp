#include "VoiceFigure.h"

#include "ShaderQuad.h"

#include <QQuickWindow>
#include <QSGRendererInterface>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <iterator>
#include <numbers>

namespace speecher {

namespace {

static_assert(offsetof(FigureFrame, line) == 256 && offsetof(FigureFrame, middle) == 280
              && sizeof(FigureFrame) == 340);

constexpr qreal kPi = std::numbers::pi;
// A stalled frame resumes the figure rather than leaping it on.
constexpr qreal kLongestStep = 0.05;
// From here the pill counts as back in.
constexpr qreal kPillIn = 0.04;

// The Cut: half its length, and how often its opening is sampled.
constexpr qreal kReach = 112;
constexpr qreal kCutRate = 60;
constexpr int kCutHeld = 24;
constexpr qreal kHeal = 0.42;
// Hot Echo: half the line's length, its ridges, and how many leave a second.
constexpr qreal kEchoHalf = 86;
constexpr int kRidges = 15;
constexpr qreal kRidgeRate = 17;
// Exposure and Trace: how often the voice is sampled, where on their ending's
// clock each waits while the words are worked on, when it is over, and how
// much faster it runs once the text is out.
constexpr qreal kHeatRate = 90;
constexpr qreal kExposureWait = 0.46;
constexpr qreal kTraceWait = 0.6;
constexpr qreal kEndingOver = 1.49;
constexpr qreal kEndingRate = 1.5;
// About as far as either reaches at its loudest.
constexpr qreal kGlowSpan = 140;

qreal ease(qreal t)
{
    t = std::clamp(t, 0.0, 1.0);
    return t * t * (3 - 2 * t);
}

// Eases value toward target at rate, the same at any frame rate.
qreal follow(qreal value, qreal target, qreal rate, qreal dt)
{
    return value + (target - value) * (1 - std::exp(-dt * rate));
}

void spring(qreal &at, qreal &speed, qreal to, qreal stiffness, qreal damping, qreal dt)
{
    constexpr int parts = 4;
    for (int i = 0; i < parts; ++i) {
        speed += ((to - at) * stiffness - speed * damping) * dt / parts;
        at += speed * dt / parts;
    }
}

} // namespace

void FigureMotion::setStyle(Style style)
{
    m_style = style;
    m_phase = Phase::Gone;
}

void FigureMotion::enter(Phase phase)
{
    if (phase == Phase::Listening && (m_phase == Phase::Gone || m_phase == Phase::Leaving)) {
        // Each showing starts afresh, even over the last one's ending.
        const Style style = m_style;
        *this = FigureMotion();
        m_style = style;
        m_frame.pulse = -1;
    }
    m_phase = phase;
    m_since = 0;
    m_pillIn = 0;
}

void FigureMotion::step(qreal dt, const Now &now)
{
    const Phase phase = now.shown ? (now.working ? Phase::Working : Phase::Listening)
        : m_phase == Phase::Gone ? Phase::Gone : Phase::Leaving;
    if (phase != m_phase) {
        if (phase == Phase::Working && (m_phase == Phase::Gone || m_phase == Phase::Leaving)) {
            enter(Phase::Listening);
        }
        enter(phase);
    }
    if (m_phase == Phase::Gone) {
        return;
    }
    m_age += dt;
    m_since += dt;
    const qreal loud = m_phase == Phase::Listening ? m_loudness.hear(now.level, dt) : 0;
    if (now.calm) {
        m_loud = m_slow = follow(m_loud, loud * 0.6, 1.1, dt);
        m_frame.alpha = float(follow(m_frame.alpha, m_phase == Phase::Leaving ? 0 : 1, 14, dt));
    } else {
        m_loud = follow(m_loud, loud, loud > m_loud ? 30 : 10, dt);
        m_slow = follow(m_slow, m_loud, m_loud > m_slow ? 9 : 2.4, dt);
        m_frame.alpha = 1;
        m_frame.time = float(m_age);
    }
    m_frame.loud = float(m_loud);
    m_frame.age = float(now.calm ? 10 : m_age);
    switch (m_style) {
    case Style::Cut:
        stepCut(dt, now);
        break;
    case Style::HotEcho:
        stepEcho(dt, now);
        break;
    case Style::Exposure:
    case Style::Trace:
        stepHeat(dt, now);
        break;
    }
    if (now.calm && m_phase == Phase::Leaving && m_frame.alpha < 0.01f) {
        m_phase = Phase::Gone;
    }
}

void FigureMotion::stepCut(qreal dt, const Now &now)
{
    qreal from = -kReach, to = kReach, pull = 0, glint = 0, along = 0, bulge = 0, sealed = 0;
    if (m_phase == Phase::Listening) {
        // One stroke, a beat, then the tension wins.
        constexpr qreal stroke = 0.17, beat = 0.36;
        const qreal t = now.calm ? 1 : m_age;
        to = -kReach + 2 * kReach * std::pow(std::min(t / stroke, 1.0), 1.6);
        glint = t < stroke ? -1 : -std::exp(-(t - stroke) * 22);
        pull = t < beat ? 0 : 4 + 15 * m_loud;
    } else if (m_phase == Phase::Working) {
        // Something runs along inside it, back and forth.
        constexpr qreal wait = 0.2, pass = 0.95;
        pull = 2.2;
        const qreal passes = std::max(m_since - wait, 0.0) / pass;
        const qreal part = passes - std::floor(passes);
        if (!now.calm) {
            along = (-0.9 + 1.8 * part) * (int(passes) % 2 ? -1 : 1);
            bulge = 9 * std::sin(kPi * part);
        }
    } else if (now.pill > kPillIn && !now.calm) {
        m_pillIn = m_since;
        pull = 5;
    } else if (!now.calm) {
        // It heals from both ends to the middle.
        const qreal heal = (m_since - m_pillIn) / kHeal;
        to = kReach * (1 - ease(heal));
        from = -to;
        glint = heal < 1 ? 0.75 * ease(heal * 4) : std::exp(-(heal - 1) * 6);
        sealed = std::max(heal - 1, 0.0) * kHeal;
        if (heal > 2.8) {
            m_phase = Phase::Gone;
        }
    }
    // Wider while the pill passes through.
    pull += 26 * now.pill * (1 - now.pill);
    spring(m_pull, m_pullSpeed, pull, 620, now.calm ? 50 : 21, dt);
    for (m_sub += dt * kCutRate; m_sub >= 1; m_sub -= 1) {
        std::copy_backward(m_frame.history, m_frame.history + kCutHeld - 1, m_frame.history + kCutHeld);
        m_frame.history[0] = float(std::max(m_pull, 0.0));
    }
    m_frame.line[0] = float(from);
    m_frame.line[1] = float(to);
    m_frame.bulge[0] = float(along);
    m_frame.bulge[1] = float(bulge);
    m_frame.glint = float(glint);
    m_frame.sealed = float(sealed);
    m_frame.sub = float(m_sub);
}

void FigureMotion::stepEcho(qreal dt, const Now &now)
{
    qreal half = kEchoHalf, glint = 0, combed = -kReach, depth = 0;
    if (m_phase == Phase::Listening) {
        const qreal t = now.calm ? 1 : m_age;
        half = kEchoHalf * ease(t / 0.3);
        glint = 0.8 * (1 - ease((t - 0.15) / 0.25));
        // Quiet, the ridges fold back into the one line.
        depth = 1.35 * std::max(std::sqrt(m_slow) - 0.12, 0.0);
    } else if (m_phase == Phase::Working) {
        // Combed flat from left to right, then light runs back through them.
        constexpr qreal comb = 1.15, run = 1.4;
        depth = 0.6;
        combed = now.calm ? kReach : -kReach + 2 * kReach * ease((m_since - 0.15) / (comb - 0.15));
        const qreal runs = (m_since - comb) / run;
        m_frame.pulse = float(now.calm || runs < 0 ? -1 : runs - std::floor(runs));
    } else {
        combed = kReach;
        m_frame.pulse = -1;
        if (now.pill > kPillIn) {
            m_pillIn = m_since;
        }
        if (!now.calm) {
            const qreal gone = (m_since - m_pillIn - 0.12) / 0.36;
            half = kEchoHalf * (1 - ease(gone));
            glint = gone < 1 ? 0.8 * ease(gone * 3) : std::exp(-(gone - 1) * 5);
            if (gone > 2) {
                m_phase = Phase::Gone;
            }
        }
    }
    spring(m_pull, m_pullSpeed, depth, 130, now.calm ? 23 : 15, dt);
    m_pull = std::max(m_pull, 0.0);
    if (now.calm) {
        std::fill_n(m_frame.history, kRidges, float(m_loud));
    } else {
        m_frame.history[0] = float(m_loud);
        for (m_sub += m_phase == Phase::Working ? 0 : dt * kRidgeRate; m_sub >= 1; m_sub -= 1) {
            std::copy_backward(m_frame.history, m_frame.history + kRidges - 1, m_frame.history + kRidges);
            m_first = (m_first + 1) % 4096;
        }
    }
    m_frame.line[0] = float(-half);
    m_frame.line[1] = float(half);
    m_frame.bulge[0] = float(combed);
    m_frame.glint = float(glint);
    m_frame.sub = float(m_sub);
    m_frame.first = float(m_first);
    m_frame.depth = float(m_pull);
}

void FigureMotion::stepHeat(qreal dt, const Now &now)
{
    const qreal wait = m_style == Style::Exposure ? kExposureWait : kTraceWait;
    if (now.calm) {
        std::fill(std::begin(m_frame.history), std::end(m_frame.history), float(m_loud));
        m_ending = m_phase == Phase::Listening ? -1 : wait;
    } else if (m_phase == Phase::Listening) {
        m_frame.travel += float(m_loud * dt);
        for (m_sub += dt * kHeatRate; m_sub >= 1; m_sub -= 1) {
            std::copy_backward(std::begin(m_frame.history), std::end(m_frame.history) - 1, std::end(m_frame.history));
            m_frame.history[0] = float(m_loud);
        }
    } else {
        m_ending = std::max(m_ending, 0.0) + dt * (m_phase == Phase::Leaving ? kEndingRate : 1);
        if (m_phase == Phase::Working && m_ending > wait) {
            // As long as the work takes, it holds here and keeps moving.
            m_frame.spin += float(m_ending - wait);
            m_ending = wait;
        } else if (m_ending > kEndingOver) {
            m_phase = Phase::Gone;
        }
    }
    m_frame.sub = float(m_sub);
    m_frame.ending = float(m_ending);
}

VoiceFigure::VoiceFigure(QQuickItem *parent)
    : QQuickItem(parent)
{
    setFlag(ItemHasContents);
    // Room for the widest figure and what it gives off.
    setImplicitSize(360, 160);
}

void VoiceFigure::setStyle(const QString &style)
{
    if (style == m_styleName) {
        return;
    }
    const bool wasGone = gone();
    m_styleName = style;
    m_motion.setStyle(style == QLatin1String("exposure") ? FigureMotion::Style::Exposure
                      : style == QLatin1String("hotEcho") ? FigureMotion::Style::HotEcho
                      : style == QLatin1String("trace")   ? FigureMotion::Style::Trace
                                                          : FigureMotion::Style::Cut);
    update();
    emit styleChanged();
    if (gone() != wasGone) {
        emit goneChanged();
    }
}

qreal VoiceFigure::span() const
{
    switch (m_motion.style()) {
    case FigureMotion::Style::Cut:
        return 2 * kReach;
    case FigureMotion::Style::HotEcho:
        return 2 * kEchoHalf;
    case FigureMotion::Style::Exposure:
    case FigureMotion::Style::Trace:
        break;
    }
    return kGlowSpan;
}

void VoiceFigure::setShown(bool shown)
{
    const bool wasGone = gone();
    m_shown = shown;
    if (gone() != wasGone) {
        emit goneChanged();
    }
}

void VoiceFigure::advance(qreal seconds)
{
    const bool wasGone = gone();
    m_motion.step(std::min(seconds, kLongestStep),
                  {.shown = m_shown, .working = m_working, .level = m_level, .pill = m_pill, .calm = m_movement <= 0});
    update();
    if (gone() != wasGone) {
        emit goneChanged();
    }
}

QSGNode *VoiceFigure::updatePaintNode(QSGNode *old, UpdatePaintNodeData *)
{
    if (m_motion.gone() || width() <= 0 || height() <= 0
        || !QSGRendererInterface::isApiRhiBased(window()->rendererInterface()->graphicsApi())) {
        delete old;
        return nullptr;
    }
    // One type, so one pipeline, for each style's shader.
    static QSGMaterialType types[4];
    static const QString shaders[4] = {QStringLiteral("cut.frag"), QStringLiteral("exposure.frag"),
                                       QStringLiteral("hotecho.frag"), QStringLiteral("trace.frag")};
    const int style = int(m_motion.style());
    FigureFrame frame = m_motion.frame();
    frame.size[0] = float(width());
    frame.size[1] = float(height());
    frame.middle = float(kMiddle);
    frame.px = float(1 / window()->effectiveDevicePixelRatio());
    return ShaderQuad::update(old, &types[style], QStringLiteral("voicefigure.vert"), shaders[style], boundingRect(),
                              QByteArray(reinterpret_cast<const char *>(&frame), sizeof frame));
}

} // namespace speecher
