#pragma once

#include <QByteArray>
#include <QList>

#include <algorithm>
#include <utility>

namespace speecher {

// Where a Dictation Session's speech stands between its attempts, and the
// audio that waits for the next one.
struct BetweenAttempts {
    // The current attempt is finishing because of a pause. Its end is not a
    // rollover, and the next attempt may only open once it has come.
    bool finishingPausedAttempt = false;
    // The last attempt ended while the microphone was stopping; the post-roll
    // since is held for the stop to return.
    bool endedDuringStop = false;
    // No provider is ready for the next attempt: the session is starting, or
    // the next provider prepares after one failed.
    bool awaitingProvider = false;
    // The current attempt was told its input ended: no audio may follow.
    bool inputEnded = false;
    // It is to be told so once it has all that is held.
    bool endOwed = false;

    // No open attempt can take audio now, or older audio still waits for
    // one: it is held, so the provider hears it all in order.
    bool holdsAudio() const
    {
        return finishingPausedAttempt || endedDuringStop || awaitingProvider || inputEnded || hasHeldAudio();
    }

    // Audio no open attempt can take yet: heard after a resume while the
    // paused attempt still finishes, while the next provider prepares, after
    // the last attempt ended during the stop, after the attempt was told its
    // input ended, or behind older audio still held. The next attempt that
    // can take it gets it, oldest first.
    void hold(const QByteArray &pcm)
    {
        m_heldAudio.append(pcm);
        m_heldBytes += pcm.size();
    }
    // Goes to the current attempt.
    QByteArray sendOldestHeld()
    {
        const QByteArray pcm = m_heldAudio.takeFirst();
        m_heldBytes -= pcm.size();
        noteSent(pcm);
        return pcm;
    }
    // The current attempt has heard pcm. Until it ends well, another may need
    // all it has heard.
    void noteSent(const QByteArray &pcm)
    {
        m_sent.append(pcm);
        m_sentBytes += pcm.size();
    }
    qsizetype sentBytes() const { return m_sentBytes; }
    void attemptEndedWell()
    {
        m_sent.clear();
        m_sentBytes = 0;
        m_answeredBytes = 0;
        m_againBytes = 0;
    }
    void holdSentAgain()
    {
        const qsizetype again = std::max(m_againBytes, m_sentBytes);
        m_heldBytes += m_sentBytes;
        m_heldAudio = std::exchange(m_sent, {}) + m_heldAudio;
        attemptEndedWell();
        m_againBytes = again;
    }
    // The service has answered this much of what it was sent. False where that
    // is nothing new.
    bool noteAnswered(qsizetype bytes)
    {
        const qsizetype before = std::exchange(m_answeredBytes, std::clamp(bytes, m_answeredBytes, m_sentBytes));
        return m_answeredBytes > before;
    }
    // That covers all an earlier attempt had been sent too.
    bool answeredWhatIsHeardAgain() const { return m_answeredBytes >= m_againBytes; }
    bool hasUnanswered() const { return m_answeredBytes < m_sentBytes; }
    void holdUnansweredAgain()
    {
        m_againBytes -= m_answeredBytes;
        for (qsizetype answered = m_answeredBytes; answered > 0; ) {
            const qsizetype size = std::min(answered, m_sent.first().size());
            m_sent.first().remove(0, size);
            if (m_sent.first().isEmpty()) {
                m_sent.removeFirst();
            }
            m_sentBytes -= size;
            answered -= size;
        }
        holdSentAgain();
    }
    bool hasHeldAudio() const { return !m_heldAudio.isEmpty(); }
    qsizetype heldBytes() const { return m_heldBytes; }

private:
    QList<QByteArray> m_heldAudio;
    QList<QByteArray> m_sent;
    qsizetype m_sentBytes = 0;
    // How much of that the service has answered.
    qsizetype m_answeredBytes = 0;
    // How much, from the start of what the current attempt gets, one before it
    // had been sent.
    qsizetype m_againBytes = 0;
    qsizetype m_heldBytes = 0;
};

} // namespace speecher
