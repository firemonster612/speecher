#pragma once

#include <QList>

#include <optional>

namespace speecher {

// A stretch one person spoke, in milliseconds from the start of the audio.
// Turns of different people may overlap.
struct SpeakerTurn {
    qint64 startMs = 0;
    qint64 endMs = 0;
    // From 1, in the order people were first heard.
    int speaker = 0;
    // Still speaking at the end of what is settled, so endMs may yet grow.
    bool open = false;

    bool operator==(const SpeakerTurn &) const = default;
};

// A part of an utterance and who spoke it, nobody when the turns don't say.
struct SpokenPart {
    qint64 startMs = 0;
    qint64 endMs = 0;
    std::optional<int> speaker;

    bool operator==(const SpokenPart &) const = default;
};

// Who spoke the utterance from startMs to endMs, on the turns' clock: one
// part, or several that cover it end to end where the speaker changes, each
// cut in the middle of the quiet between them. Where people talk over each
// other, whoever spoke most of the utterance has it, and a word or two from
// someone else is not cut out. The turns may be in any order and must be
// settled up to endMs.
QList<SpokenPart> speakerParts(qint64 startMs, qint64 endMs, const QList<SpeakerTurn> &turns);

// Words too short for a tracker to be sure of, from how likely it finds each
// speaker: a turn where it leans to one of them, with nobody sure nearby.
class FaintTurns {
public:
    // likely: a row of speakers per frame of frameMs, which go on from the last.
    void add(const float *likely, int frames, int speakers, double frameMs);
    // The audio ended.
    void finish();

    const QList<SpeakerTurn> &turns() const { return m_turns; }
    // Up to when nothing can still become a turn.
    qint64 settledMs() const;

private:
    // A stretch where someone may be speaking, by frame.
    struct Lean {
        qint64 start = 0;
        qint64 end = 0;
        // How likely each speaker is at best.
        QList<float> best;
    };
    void close();

    QList<SpeakerTurn> m_turns;
    std::optional<Lean> m_lean;
    // Where someone sure was heard last, or a lean went on for too long.
    qint64 m_lastSure = -1;
    qint64 m_frames = 0;
    double m_frameMs = 0;
};

} // namespace speecher
