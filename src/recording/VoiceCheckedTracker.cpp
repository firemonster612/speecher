#include "recording/VoiceCheckedTracker.h"

#include "platform/audio/AudioPcmConverter.h"
#include "providers/SpeechAudio.h"
#include "providers/VoicePrinter.h"

#include <algorithm>
#include <iterator>

namespace speecher {
namespace {

// Quieter than this counts as a pause, see isVoiced, once it lasts.
constexpr int kVoicedPercent = 1;
constexpr qint64 kPauseMs = 300;
// More of a piece than this doesn't make its print better.
constexpr qint64 kMostPrintedMs = 10000;

qsizetype bytesOf(qint64 ms)
{
    return qsizetype(ms * kSpeechBytesPerSecond / 1000) / 2 * 2;
}

qint64 msOf(qsizetype bytes)
{
    return bytes * 1000 / kSpeechBytesPerSecond;
}

} // namespace

VoiceCheckedTracker::VoiceCheckedTracker(SpeakerTracker *tracker, int labels, VoicePrinter *printer, QObject *parent)
    : SpeakerTracker(parent)
    , m_tracker(tracker)
    , m_labels(labels)
    , m_printer(printer)
{
    m_tracker->setParent(this);
    m_printer->setParent(this);
    connect(m_tracker, &SpeakerTracker::turnsChanged, this, [this](const QList<SpeakerTurn> &turns, qint64 settledMs) {
        m_turns = turns;
        std::ranges::stable_sort(m_turns, {}, &SpeakerTurn::startMs);
        m_settledMs = settledMs;
        m_full = m_full
            || std::ranges::any_of(m_turns, [this](const SpeakerTurn &turn) { return turn.speaker >= m_labels - 1; });
        check();
        report();
    });
    const auto endWith = [this](std::function<void()> end) {
        m_ended = true;
        m_end = std::move(end);
        check();
        report();
        if (m_printing.isEmpty()) {
            m_end();
        }
    };
    connect(m_tracker, &SpeakerTracker::finished, this, [this, endWith] { endWith([this] { emit finished(); }); });
    connect(m_tracker, &SpeakerTracker::failed, this,
            [this, endWith](const QString &message) { endWith([this, message] { emit failed(message); }); });
}

void VoiceCheckedTracker::sendAudio(const QByteArray &pcm)
{
    m_audio += pcm;
    hearPauses();
    m_tracker->sendAudio(pcm);
}

void VoiceCheckedTracker::finishInput()
{
    m_tracker->finishInput();
}

void VoiceCheckedTracker::hearPauses()
{
    for (; m_searched + kSpeechChunkBytes <= m_audioStart + m_audio.size(); m_searched += kSpeechChunkBytes) {
        const qint64 fromMs = msOf(m_searched);
        const qint64 toMs = msOf(m_searched + kSpeechChunkBytes);
        const bool speaking = !m_speech.isEmpty() && m_speech.last().open;
        if (isVoiced(rmsForPcm16(m_audio.mid(m_searched - m_audioStart, kSpeechChunkBytes)), kVoicedPercent)) {
            if (speaking) {
                m_speech.last().endMs = toMs;
            } else {
                m_speech.append({fromMs, toMs});
            }
        } else if (speaking && toMs - m_speech.last().endMs >= kPauseMs) {
            m_speech.last().open = false;
        }
    }
}

void VoiceCheckedTracker::check()
{
    while (!m_speech.isEmpty()) {
        const Speech speech = m_speech.first();
        const bool settled = m_ended || (!speech.open && speech.endMs <= m_settledMs);
        check(speech.startMs, settled ? speech.endMs : std::min(speech.endMs, m_settledMs), !settled);
        if (!settled) {
            break;
        }
        m_speech.removeFirst();
    }
    const qint64 neededMs = m_speech.isEmpty() ? m_settledMs : std::min(m_settledMs, m_speech.first().startMs);
    const qsizetype passed = std::clamp<qsizetype>(bytesOf(neededMs) - m_audioStart, 0,
                                                   std::min(m_searched - m_audioStart, m_audio.size()));
    m_audio.remove(0, passed);
    m_audioStart += passed;
}

void VoiceCheckedTracker::check(qint64 startMs, qint64 endMs, bool open)
{
    if (endMs <= startMs) {
        return;
    }
    const QList<SpokenPart> parts = speakerParts(startMs, endMs, m_turns);
    // While it goes on, where one person ends and the next begins may move.
    if (open && (parts.size() > 1 || endMs - startMs < kLeastNewVoiceMs)) {
        return;
    }
    for (const SpokenPart &part : parts) {
        if (const auto checked = m_pieces.find(part.startMs); checked != m_pieces.end()) {
            checked->endMs = part.endMs;
            continue;
        }
        const Piece piece{.endMs = part.endMs, .label = part.speaker.value_or(0)};
        if (piece.label == 0 && !m_full) {
            continue;
        }
        m_pieces.insert(part.startMs, piece);
        print(part.startMs, piece);
    }
    nameHeard();
}

void VoiceCheckedTracker::print(qint64 startMs, const Piece &piece)
{
    const qint64 speechMs = piece.endMs - startMs;
    const bool tells = speechMs >= kLeastKnownVoiceMs;
    m_printing.append(Printing{startMs, !tells});
    if (!tells) {
        return;
    }
    const qsizetype from = std::max<qsizetype>(0, bytesOf(startMs) - m_audioStart);
    m_printer->print(m_audio.mid(from, bytesOf(std::min(speechMs, kMostPrintedMs))),
                     [this, startMs](const std::optional<VoicePrint> &print) {
                         const auto printing = std::ranges::find(m_printing, startMs, &Printing::startMs);
                         printing->print = print;
                         printing->done = true;
                         if (nameHeard()) {
                             report();
                         }
                         if (m_printing.isEmpty() && m_end) {
                             m_end();
                         }
                     });
}

bool VoiceCheckedTracker::nameHeard()
{
    if (m_printing.isEmpty() || !m_printing.first().done) {
        return false;
    }
    while (!m_printing.isEmpty() && m_printing.first().done) {
        const Printing printed = m_printing.takeFirst();
        Piece &piece = m_pieces[printed.startMs];
        const qint64 speechMs = piece.endMs - printed.startMs;
        if (!printed.print) {
            if (piece.label) {
                piece.speaker = m_voices.speakerOf(piece.label);
            }
        } else if (!piece.label) {
            piece.speaker = m_voices.speakerOf(*printed.print, speechMs);
        } else if (m_full) {
            piece.speaker = m_voices.speakerOf(piece.label, *printed.print, speechMs);
        } else {
            piece.speaker = m_voices.speakerByLabel(piece.label, *printed.print);
        }
    }
    return true;
}

// The tracker's turns, but for the pieces that turned out to be someone else's.
void VoiceCheckedTracker::report()
{
    QList<SpeakerTurn> turns;
    for (SpeakerTurn turn : std::as_const(m_turns)) {
        const auto after = m_pieces.upperBound((turn.startMs + turn.endMs) / 2);
        const auto piece = after == m_pieces.cbegin() ? m_pieces.cend() : std::prev(after);
        const bool within = piece != m_pieces.cend() && turn.startMs < piece->endMs && piece->speaker;
        // The piece itself stands for them below.
        if (within && m_full) {
            continue;
        }
        turn.speaker = within && piece->label == turn.speaker ? *piece->speaker : m_voices.speakerOf(turn.speaker);
        turns.append(turn);
    }
    if (m_full) {
        for (auto piece = m_pieces.cbegin(); piece != m_pieces.cend(); ++piece) {
            if (piece->speaker) {
                turns.append({piece.key(), piece->endMs, *piece->speaker});
            }
        }
        std::ranges::stable_sort(turns, {}, &SpeakerTurn::startMs);
    }
    emit turnsChanged(turns, m_settledMs);
}

} // namespace speecher
