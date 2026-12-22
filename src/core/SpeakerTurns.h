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

} // namespace speecher
