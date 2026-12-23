#pragma once

#include <QtGlobal>

#include <algorithm>
#include <cmath>

namespace speecher {

// Loudness as the popup's animations show it, 0 to 1: against the speaker's
// recent peak and the room's floor, on a square-root scale, so a quiet
// speaker moves them as much as a loud one.
class AutoLevel {
public:
    qreal hear(qreal loudness, qreal dt)
    {
        m_floor = loudness < m_floor ? loudness : m_floor + (loudness - m_floor) * dt / 4;
        m_peak = std::max({loudness, m_peak * std::exp(-dt / 3), m_floor + 0.15});
        return std::sqrt(std::clamp((loudness - m_floor) / (m_peak - m_floor), 0.0, 1.0));
    }

private:
    qreal m_peak = 0.2;
    qreal m_floor = 0;
};

} // namespace speecher
