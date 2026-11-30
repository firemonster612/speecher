#pragma once

#include <QByteArray>
#include <QList>

namespace speecher {

// Skip silence: quiet audio is held back and only speech is sent on, led in by
// up to the pre-roll of the quiet before it and trailed by up to the post-roll
// after it, so the edges of words survive. What counts as quiet follows the
// speaker's learned level, which outlives a capture. At stop, held quiet goes
// out too if there was speech. Sizes are in bytes of PCM.
class SilenceGate {
public:
    void setSizes(int preRollBytes, int postRollBytes);

    // Keeps pcm as the newest quiet audio, up to the pre-roll in all.
    void holdQuiet(const QByteArray &pcm);
    // Takes one chunk and returns the audio to send on, in order.
    QList<QByteArray> pass(const QByteArray &pcm, bool voiced);
    // Takes 16-bit PCM of any length and judges each window of windowBytes on
    // its own, so silence around speech can't average it away. A window is
    // speech at an eighth of the learned level, never needing more than
    // thresholdPercent, and only windows at thresholdPercent or above teach the
    // level. A tail shorter than a window joins the last one.
    QList<QByteArray> passWindows(const QByteArray &pcm, int windowBytes, int thresholdPercent);
    // Hands over the held quiet audio.
    QByteArray takePreRoll();
    // After speech, hands over pending post-roll and then held quiet at stop.
    QByteArray flushTail();
    // Hands over all held audio, oldest first, for a capture that stops gating
    // midway. Keeps the learned level and whether it heard speech.
    QByteArray takeHeld();
    // Starts a new capture. Keeps the learned level and, when asked, held quiet.
    void reset(bool keepPreRoll);

private:
    QByteArray flushPostRoll();

    int m_preRollBytes = 0;
    int m_postRollBytes = 0;
    // The newest quiet audio, to lead into the next speech.
    QByteArray m_preRoll;
    // Quiet audio since speech last stopped, sent on if speech resumes before
    // it fills the post-roll.
    QByteArray m_pendingPostRoll;
    // The level of windows at or above the threshold, 0 until one is heard.
    // Kept across captures.
    float m_speechLevel = 0.0f;
    bool m_speaking = false;
    bool m_heardSpeech = false;
};

} // namespace speecher
