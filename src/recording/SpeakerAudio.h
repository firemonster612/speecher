#pragma once

#include "core/SpeakerTurns.h"
#include "dictation/DictationPorts.h"

#include <QTimer>

#include <optional>

namespace speecher {

class SpeakerTracker;

// An input's audio with who speaks in it. It is held back, about two seconds,
// until the tracker is certain of it, so an utterance can be cut where the
// speaker changes before a speech service has heard past it. A tracker that
// falls behind or fails holds nothing up: the audio goes on without speakers.
// Times count the audio delivered, from its start.
class SpeakerAudio final : public AudioInput {
    Q_OBJECT

public:
    // Takes tracker; input stays its owner's.
    SpeakerAudio(AudioInput *input, SpeakerTracker *tracker, QObject *parent);

    void start() override;
    void stop() override;
    void abort() override;
    bool isActive() const override;

    // The end of the last audioChunk, itself included from its handlers.
    qint64 deliveredMs() const;
    // Whether someone else took over in the audio delivered since startMs.
    bool speakerChangedSince(qint64 startMs) const;
    // Whether anyone spoke between, however quietly.
    bool spokenBetween(qint64 startMs, qint64 endMs) const;
    // Who spoke all of what lies between, with nobody else in it.
    std::optional<int> aloneBetween(qint64 startMs, qint64 endMs) const;
    // Who spoke most of what lies between, while anyone is known to have.
    std::optional<int> speakerBetween(qint64 startMs, qint64 endMs) const;
    // The one person heard so far, if it is only one.
    std::optional<int> onlySpeaker() const;

    // Every turn so far, on the clock of the audio heard, which is ahead of the
    // audio delivered.
    const QList<SpeakerTurn> &turns() const { return m_turns; }
    // Up to when they are certain.
    qint64 settledMs() const { return m_settledMs; }

signals:
    void turnsChanged();

private:
    QList<SpokenPart> partsBetween(qint64 startMs, qint64 endMs) const;
    void deliverUpTo(qsizetype position);
    void endOnceSettled(std::function<void()> report);
    void reportEnd();

    AudioInput *m_input;
    SpeakerTracker *m_tracker;
    // The tracker ended, so nothing waits for it.
    bool m_trackerDone = false;
    QList<SpeakerTurn> m_turns;
    qint64 m_settledMs = 0;
    QByteArray m_held;
    // Bytes delivered.
    qsizetype m_delivered = 0;
    // The input ended: what to say once the audio held is out.
    std::function<void()> m_end;
    QTimer m_endDeadline;
};

} // namespace speecher
