#include "platform/audio/SilenceGate.h"

#include "platform/audio/AudioPcmConverter.h"

#include <algorithm>
#include <cmath>
#include <utility>

namespace speecher {
namespace {

// How much each window at or above the slider threshold moves the learned level.
constexpr float kLevelWeight = 0.02f;
// The share of the learned level that marks the quietest speech.
constexpr float kQuietShare = 1.0f / 8;

} // namespace

void SilenceGate::setSizes(int preRollBytes, int postRollBytes)
{
    m_preRollBytes = preRollBytes;
    m_postRollBytes = postRollBytes;
}

void SilenceGate::holdQuiet(const QByteArray &pcm)
{
    if (m_preRollBytes <= 0) {
        m_preRoll.clear();
        return;
    }
    if (pcm.size() >= m_preRollBytes) {
        m_preRoll = pcm.right(m_preRollBytes);
        return;
    }
    m_preRoll.append(pcm);
    if (m_preRoll.size() > m_preRollBytes) {
        m_preRoll.remove(0, m_preRoll.size() - m_preRollBytes);
    }
}

QList<QByteArray> SilenceGate::passWindows(const QByteArray &pcm, int windowBytes, int thresholdPercent)
{
    QList<QByteArray> out;
    const float ceiling = float(thresholdPercent) / 100.0f;
    for (qsizetype offset = 0; offset < pcm.size();) {
        const qsizetype rest = pcm.size() - offset;
        const qsizetype length = rest < 2 * windowBytes ? rest : windowBytes;
        const QByteArray window = pcm.mid(offset, length);
        const float rms = rmsForPcm16(window);
        if (rms >= ceiling) {
            m_speechLevel = m_speechLevel == 0.0f ? rms : std::lerp(m_speechLevel, rms, kLevelWeight);
        }
        const float bar = m_speechLevel == 0.0f ? ceiling : std::min(ceiling, m_speechLevel * kQuietShare);
        out += pass(window, rms >= bar);
        offset += length;
    }
    return out;
}

QList<QByteArray> SilenceGate::pass(const QByteArray &pcm, bool voiced)
{
    QList<QByteArray> out;
    if (!m_speaking) {
        if (!voiced) {
            holdQuiet(pcm);
            return out;
        }

        m_speaking = true;
        m_heardSpeech = true;
        // The buffered lead-in first, then the whole voiced chunk. Folding the
        // chunk into the size-capped pre-roll buffer before this check used to
        // truncate the start of any voiced chunk longer than the pre-roll
        // window.
        if (!m_preRoll.isEmpty()) {
            out.append(takePreRoll());
        }
        out.append(pcm);
        m_pendingPostRoll.clear();
        return out;
    }

    if (voiced) {
        if (!m_pendingPostRoll.isEmpty()) {
            out.append(std::exchange(m_pendingPostRoll, {}));
        }
        out.append(pcm);
        return out;
    }

    if (m_postRollBytes <= 0) {
        m_pendingPostRoll.clear();
        m_speaking = false;
        holdQuiet(pcm);
        return out;
    }

    m_pendingPostRoll.append(pcm);
    if (m_pendingPostRoll.size() >= m_postRollBytes) {
        // The post-roll is sent; only the quiet after it can lead in again.
        m_preRoll = m_pendingPostRoll.mid(m_postRollBytes).right(m_preRollBytes);
        out.append(flushPostRoll());
        m_speaking = false;
    }
    return out;
}

QByteArray SilenceGate::takePreRoll()
{
    return std::exchange(m_preRoll, {});
}

QByteArray SilenceGate::flushTail()
{
    return m_heardSpeech ? takeHeld() : QByteArray();
}

QByteArray SilenceGate::takeHeld()
{
    m_speaking = false;
    // All of it, though the post-roll may have shrunk since it was held.
    QByteArray held = std::exchange(m_pendingPostRoll, {});
    held += takePreRoll();
    return held;
}

QByteArray SilenceGate::flushPostRoll()
{
    return std::exchange(m_pendingPostRoll, {}).left(m_postRollBytes);
}

void SilenceGate::reset(bool keepPreRoll)
{
    if (!keepPreRoll) {
        m_preRoll.clear();
    }
    m_pendingPostRoll.clear();
    m_speaking = false;
    m_heardSpeech = false;
}

} // namespace speecher
