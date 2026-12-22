#include "recording/SpeakerAudio.h"

#include "providers/SpeakerTracker.h"
#include "providers/SpeechAudio.h"

#include <QDebug>

#include <algorithm>
#include <utility>

namespace speecher {
namespace {

// speakerParts() takes a change of speaker for one once the new one has spoken
// for half a second, so audio waits that long past being settled, and a chunk.
constexpr qint64 kLookAheadMs = 600;
// The most audio held for a tracker that falls behind.
constexpr qsizetype kMostHeldBytes = qsizetype(6) * kSpeechBytesPerSecond;
// One this far behind, longer than any model takes to load, won't catch up.
constexpr qsizetype kTooFarBehindBytes = qsizetype(30) * kSpeechBytesPerSecond;
// How long the end of the audio waits for the tracker.
constexpr int kEndWaitMs = 3000;

qsizetype bytesOf(qint64 ms)
{
    // Whole samples.
    return qsizetype(ms * kSpeechBytesPerSecond / 1000) / 2 * 2;
}

} // namespace

SpeakerAudio::SpeakerAudio(AudioInput *input, SpeakerTracker *tracker, QObject *parent)
    : AudioInput(parent)
    , m_input(input)
    , m_tracker(tracker)
{
    m_tracker->setParent(this);
    connect(m_tracker, &SpeakerTracker::turnsChanged, this,
            [this](const QList<SpeakerTurn> &turns, qint64 settledMs) {
                m_turns = turns;
                m_settledMs = settledMs;
                emit turnsChanged();
                deliverUpTo(bytesOf(std::max<qint64>(0, settledMs - kLookAheadMs)));
            });
    const auto trackerDone = [this] {
        m_trackerDone = true;
        if (m_end) {
            reportEnd();
        } else {
            deliverUpTo(m_delivered + m_held.size());
        }
    };
    connect(m_tracker, &SpeakerTracker::finished, this, trackerDone);
    connect(m_tracker, &SpeakerTracker::failed, this, [trackerDone](const QString &message) {
        qWarning().noquote() << "recording goes on without telling speakers apart: " + message;
        trackerDone();
    });
    connect(m_input, &AudioInput::audioChunk, this, [this](const QByteArray &pcm) {
        m_held += pcm;
        if (!m_trackerDone) {
            m_tracker->sendAudio(pcm);
            if (m_delivered + m_held.size() - bytesOf(m_settledMs) > kTooFarBehindBytes) {
                qInfo() << "recording stopped telling speakers apart, as this computer can't keep up";
                m_trackerDone = true;
                delete std::exchange(m_tracker, nullptr);
                m_turns.clear();
                emit turnsChanged();
            }
        }
        deliverUpTo(m_delivered + (m_trackerDone ? m_held.size() : m_held.size() - kMostHeldBytes));
    });
    connect(m_input, &AudioInput::started, this, &AudioInput::started);
    connect(m_input, &AudioInput::stopped, this, [this] { endOnceSettled([this] { emit stopped(); }); });
    connect(m_input, &AudioInput::failed, this,
            [this](const QString &message) { endOnceSettled([this, message] { emit failed(message); }); });
    m_endDeadline.setSingleShot(true);
    m_endDeadline.setInterval(kEndWaitMs);
    connect(&m_endDeadline, &QTimer::timeout, this, &SpeakerAudio::reportEnd);
}

void SpeakerAudio::start()
{
    m_input->start();
}

void SpeakerAudio::stop()
{
    m_input->stop();
}

void SpeakerAudio::abort()
{
    m_endDeadline.stop();
    m_end = {};
    m_held.clear();
    m_input->abort();
}

bool SpeakerAudio::isActive() const
{
    return m_end || m_input->isActive();
}

qint64 SpeakerAudio::deliveredMs() const
{
    return m_delivered * 1000 / kSpeechBytesPerSecond;
}

bool SpeakerAudio::speakerChangedSince(qint64 startMs) const
{
    const QList<SpokenPart> parts = partsBetween(startMs, m_settledMs);
    return parts.size() > 1 && parts.first().endMs <= deliveredMs();
}

bool SpeakerAudio::spokenBetween(qint64 startMs, qint64 endMs) const
{
    return std::ranges::any_of(m_turns, [&](const SpeakerTurn &turn) {
        return turn.startMs < endMs && turn.endMs > startMs;
    });
}

std::optional<int> SpeakerAudio::aloneBetween(qint64 startMs, qint64 endMs) const
{
    std::optional<int> alone;
    for (const SpeakerTurn &turn : m_turns) {
        if (turn.startMs >= endMs || turn.endMs <= startMs) {
            continue;
        }
        if (alone || turn.startMs > startMs || turn.endMs < endMs) {
            return std::nullopt;
        }
        alone = turn.speaker;
    }
    return alone;
}

std::optional<int> SpeakerAudio::speakerBetween(qint64 startMs, qint64 endMs) const
{
    const QList<SpokenPart> parts = partsBetween(startMs, std::min(endMs, m_settledMs));
    const auto longest = std::ranges::max_element(
        parts, {}, [](const SpokenPart &part) { return part.speaker ? part.endMs - part.startMs : 0; });
    return longest == parts.end() ? std::nullopt : longest->speaker;
}

std::optional<int> SpeakerAudio::onlySpeaker() const
{
    const bool one = !m_turns.isEmpty() && std::ranges::all_of(m_turns, [this](const SpeakerTurn &turn) {
        return turn.speaker == m_turns.first().speaker;
    });
    return one ? std::optional(m_turns.first().speaker) : std::nullopt;
}

// Hours of turns come before the few that count.
QList<SpokenPart> SpeakerAudio::partsBetween(qint64 startMs, qint64 endMs) const
{
    if (endMs <= startMs) {
        return {};
    }
    QList<SpeakerTurn> turns;
    std::ranges::copy_if(m_turns, std::back_inserter(turns), [&](const SpeakerTurn &turn) {
        return turn.endMs > startMs && turn.startMs < endMs;
    });
    return speakerParts(startMs, endMs, turns);
}

// In chunks as short as an input's own, so an utterance is cut close to where
// the speaker changes. A handler may abort, which leaves nothing held.
void SpeakerAudio::deliverUpTo(qsizetype position)
{
    while (m_delivered < position && !m_held.isEmpty()) {
        const qsizetype size = std::min({position - m_delivered, m_held.size(), qsizetype(kSpeechChunkBytes)});
        const QByteArray chunk = m_held.first(size);
        m_held.remove(0, size);
        m_delivered += size;
        emit audioChunk(chunk);
    }
}

void SpeakerAudio::endOnceSettled(std::function<void()> report)
{
    m_end = std::move(report);
    if (m_trackerDone) {
        reportEnd();
        return;
    }
    m_endDeadline.start();
    m_tracker->finishInput();
}

void SpeakerAudio::reportEnd()
{
    m_endDeadline.stop();
    m_trackerDone = true;
    deliverUpTo(m_delivered + m_held.size());
    // Aborted by a handler of the audio.
    if (const auto report = std::exchange(m_end, {})) {
        report();
    }
}

} // namespace speecher
