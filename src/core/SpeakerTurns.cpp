#include "core/SpeakerTurns.h"

#include <algorithm>
#include <map>
#include <set>
#include <utility>

namespace speecher {
namespace {

// A shorter part is a "mhm" more often than a turn, and too little for a
// speech model to hear well alone.
constexpr qint64 kShortestPartMs = 500;

// The tracker calls someone speaking above kSure. Below that it leans to a
// speaker from kLean, if at least kLeanTimes as much as to any other. Measured
// on seven AMI meetings: 42 of 63 such stretches were a word of theirs, 4 a
// laugh or cough, none someone else's.
constexpr float kSure = 0.5f;
constexpr float kLean = 0.1f;
constexpr float kLeanTimes = 2;
// Closer to someone sure than this, it is them starting or ending. Leans this
// close together are one.
constexpr double kApartMs = 300;
// Longer is no short word, and holding back the audio for it would show.
constexpr double kLongestLeanMs = 2000;

// Audio one speaker has, and how much of it is their speech.
struct Run {
    qint64 startMs = 0;
    qint64 endMs = 0;
    qint64 speechMs = 0;
    int speaker = 0;
};

// How long each speaker spoke between startMs and endMs.
std::map<int, qint64> speechBySpeaker(qint64 startMs, qint64 endMs, const QList<SpeakerTurn> &turns)
{
    std::map<int, qint64> speech;
    for (const SpeakerTurn &turn : turns) {
        const qint64 ms = std::min(turn.endMs, endMs) - std::max(turn.startMs, startMs);
        if (ms > 0) {
            speech[turn.speaker] += ms;
        }
    }
    return speech;
}

// The one who spoke most, the first heard of equals.
int mostSpoken(const std::map<int, qint64> &speech)
{
    return std::max_element(speech.cbegin(), speech.cend(),
                            [](const auto &left, const auto &right) { return left.second < right.second; })
        ->first;
}

// The speech between startMs and endMs in order, with one speaker at a time.
QList<Run> speechRuns(qint64 startMs, qint64 endMs, const QList<SpeakerTurn> &turns,
                      const std::map<int, qint64> &speech)
{
    std::set<qint64> edges;
    for (const SpeakerTurn &turn : turns) {
        edges.insert(std::clamp(turn.startMs, startMs, endMs));
        edges.insert(std::clamp(turn.endMs, startMs, endMs));
    }
    QList<Run> runs;
    for (auto edge = edges.cbegin(); edge != edges.cend() && std::next(edge) != edges.cend(); ++edge) {
        const qint64 from = *edge;
        const qint64 to = *std::next(edge);
        std::map<int, qint64> speaking;
        for (const SpeakerTurn &turn : turns) {
            if (turn.startMs <= from && turn.endMs >= to) {
                speaking[turn.speaker] = speech.at(turn.speaker);
            }
        }
        if (speaking.empty()) {
            continue;
        }
        const int speaker = mostSpoken(speaking);
        if (runs.isEmpty() || runs.last().speaker != speaker) {
            runs.append({from, from, 0, speaker});
        }
        runs.last().endMs = to;
        runs.last().speechMs += to - from;
    }
    return runs;
}

// Gives the run at index to the one beside it, across the shorter quiet, and
// joins the runs either side when they are one speaker's.
void giveAway(QList<Run> &runs, qsizetype index)
{
    const Run run = runs.takeAt(index);
    const bool hasBefore = index > 0;
    const bool hasAfter = index < runs.size();
    if (hasBefore && hasAfter && runs[index - 1].speaker == runs[index].speaker) {
        const Run after = runs.takeAt(index);
        runs[index - 1].endMs = after.endMs;
        runs[index - 1].speechMs += after.speechMs;
    } else if (hasBefore
               && (!hasAfter || run.startMs - runs[index - 1].endMs <= runs[index].startMs - run.endMs)) {
        runs[index - 1].endMs = run.endMs;
    } else {
        runs[index].startMs = run.startMs;
    }
}

} // namespace

QList<SpokenPart> speakerParts(qint64 startMs, qint64 endMs, const QList<SpeakerTurn> &turns)
{
    const std::map<int, qint64> speech = speechBySpeaker(startMs, endMs, turns);
    if (speech.empty()) {
        return {{startMs, endMs, std::nullopt}};
    }
    QList<Run> runs = speechRuns(startMs, endMs, turns, speech);
    while (runs.size() > 1) {
        const auto shortest = std::min_element(runs.cbegin(), runs.cend(), [](const Run &left, const Run &right) {
            return left.speechMs < right.speechMs;
        });
        if (shortest->speechMs >= kShortestPartMs) {
            break;
        }
        giveAway(runs, shortest - runs.cbegin());
    }
    QList<SpokenPart> parts;
    for (qsizetype index = 0; index < runs.size(); ++index) {
        const qint64 from = index == 0 ? startMs : parts.last().endMs;
        const qint64 to = index + 1 == runs.size() ? endMs : (runs[index].endMs + runs[index + 1].startMs) / 2;
        parts.append({from, to, runs[index].speaker});
    }
    // Short runs given away can leave the one left with less than another
    // speaker had in all.
    if (parts.size() == 1) {
        parts.first().speaker = mostSpoken(speech);
    }
    return parts;
}

void FaintTurns::add(const float *likely, int frames, int speakers, double frameMs)
{
    if (frames == 0) {
        return;
    }
    m_frameMs = frameMs;
    for (int index = 0; index < frames; ++index, ++m_frames) {
        const float *row = likely + qsizetype(index) * speakers;
        const float most = *std::max_element(row, row + speakers);
        if (m_lean && double(m_frames - m_lean->end) * frameMs > kApartMs) {
            close();
        }
        if (most > kSure) {
            m_lastSure = m_frames;
            m_lean.reset();
        } else if (most >= kLean) {
            if (!m_lean) {
                if (m_lastSure >= 0 && double(m_frames - m_lastSure) * frameMs <= kApartMs) {
                    m_lastSure = m_frames;
                    continue;
                }
                m_lean = Lean{m_frames, m_frames, QList<float>(speakers)};
            }
            m_lean->end = m_frames + 1;
            std::transform(row, row + speakers, m_lean->best.cbegin(), m_lean->best.begin(),
                           [](float now, float before) { return std::max(now, before); });
            if (double(m_lean->end - m_lean->start) * frameMs > kLongestLeanMs) {
                m_lastSure = m_frames;
                m_lean.reset();
            }
        }
    }
}

void FaintTurns::finish()
{
    if (m_lean) {
        close();
    }
}

qint64 FaintTurns::settledMs() const
{
    return qint64(double(m_lean ? m_lean->start : m_frames) * m_frameMs);
}

void FaintTurns::close()
{
    const Lean lean = *std::exchange(m_lean, std::nullopt);
    const auto theirs = std::ranges::max_element(lean.best);
    const bool clear = std::ranges::all_of(lean.best, [&](const float &other) {
        return &other == &*theirs || *theirs >= kLeanTimes * other;
    });
    if (clear) {
        m_turns.append({qint64(double(lean.start) * m_frameMs), qint64(double(lean.end) * m_frameMs),
                        int(theirs - lean.best.cbegin()) + 1});
    }
}

} // namespace speecher
