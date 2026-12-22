#include "recording/SecondPass.h"

#include "core/TranscriptState.h"
#include "platform/audio/AudioPcmConverter.h"
#include "providers/ProviderRegistry.h"
#include "providers/SpeakerTracker.h"
#include "providers/SpeechAudio.h"
#include "providers/SpeechStream.h"
#include "recording/RecordingPresentation.h"
#include "recording/SpeechLevel.h"
#include "recording/StereoFile.h"

#include <QDebug>

#include <algorithm>
#include <map>
#include <set>
#include <utility>

namespace speecher {
namespace {

constexpr int kWindowMs = 30;
constexpr qsizetype kWindowBytes = qsizetype(kWindowMs) * kSpeechBytesPerSecond / 1000;
constexpr qsizetype kPauseWindows = kUtterancePauseMs / kWindowMs;
constexpr qsizetype kLongestWindows = kLongestUtteranceMs / kWindowMs;
// Long speech is cut in its last ten seconds.
constexpr qsizetype kCutWindows = 10000 / kWindowMs;
// Quiet speech lasts this long in all, or it is a click.
constexpr qsizetype kLeastQuietWindows = 150 / kWindowMs;
// The quiet that goes in with speech, on either side.
constexpr qint64 kMarginMs = 300;
// How much of the call the tracker is sent ahead of what it has settled.
// In the background it settles half a minute at a time.
constexpr qint64 kTrackAheadMs = 120000;
// Someone who goes on this soon goes on in the same line, up to half a minute.
constexpr qint64 kSameLineGapMs = 2000;
constexpr qint64 kLongestLineMs = 30000;
// How far around a word its speaker is looked for, until someone is found: the
// model's times are a little off. Measured on 35 minutes of seven AMI meetings,
// this gives 53 of the 71 quick replies Parakeet v3 writes to the right person,
// against 28 for an utterance cut where a turn of half a second begins, and
// 23.8% of all words are wrong or someone else's, against 26.5%.
constexpr std::array<qint64, 4> kAroundWordMs{100, 300, 500, 1000};
// Someone who speaks this long without a word written was skipped. Parakeet v3
// can stop where the speaker changes: 16 times in the same 35 minutes. Hearing
// those stretches again makes it 23.4% of all words.
constexpr qint64 kSkippedMs = 1000;
// How much of a part someone's line has to cover for it to be theirs.
constexpr double kLeastShare = 0.3;

qint64 overlapMs(const HistoryLine &line, const HeardPart &part)
{
    return std::max<qint64>(0, std::min(line.endMs, part.endMs) - std::max(line.startMs, part.startMs));
}

} // namespace

UtteranceCutter::UtteranceCutter(int thresholdPercent)
    : m_thresholdPercent(thresholdPercent)
{
}

void UtteranceCutter::add(const QByteArray &pcm)
{
    m_pending += pcm;
    qsizetype taken = 0;
    for (; m_pending.size() - taken >= kWindowBytes; taken += kWindowBytes) {
        m_levels.append(rmsForPcm16(m_pending.mid(taken, kWindowBytes)));
    }
    m_pending.remove(0, taken);
}

QList<HeardPart> UtteranceCutter::utterances(const QList<SpeakerTurn> &turns, const UtteranceCutter *call) const
{
    enum class Voice { None, Quiet, Sure };
    QList<Voice> voiced(m_levels.size());
    const float least = speechLevel(m_levels, m_thresholdPercent);
    for (qsizetype window = 0; window < voiced.size(); ++window) {
        const float level = m_levels.at(window);
        voiced[window] = isVoiced(level, m_thresholdPercent) ? Voice::Sure
            : level >= least && (!call || overEcho(level, call->m_levels.value(window))) ? Voice::Quiet
                                                                                         : Voice::None;
    }
    for (const SpeakerTurn &turn : turns) {
        const qsizetype end = std::min<qsizetype>(turn.endMs / kWindowMs, voiced.size());
        for (qsizetype window = turn.startMs / kWindowMs; window < end; ++window) {
            voiced[window] = Voice::Sure;
        }
    }
    QList<HeardPart> found;
    // The open utterance, up to its last voiced window; none while they meet.
    qsizetype start = 0;
    qsizetype end = 0;
    const auto cutAt = [&](qsizetype window) {
        const auto open = voiced.cbegin() + start;
        const auto close = voiced.cbegin() + std::max(start, std::min(end, window));
        if (std::find(open, close, Voice::Sure) != close
            || std::count(open, close, Voice::Quiet) >= kLeastQuietWindows) {
            found.append({.startMs = start * kWindowMs, .endMs = std::min(end, window) * kWindowMs});
        }
        start = window;
    };
    for (qsizetype window = 0; window < voiced.size(); ++window) {
        if (end <= start) {
            start = window;
        }
        if (voiced.at(window) != Voice::None) {
            end = window + 1;
        }
        if (end > start && window + 1 - end >= kPauseWindows) {
            cutAt(window + 1);
        } else if (end > start && window + 1 - start >= kLongestWindows) {
            const auto now = m_levels.cbegin() + window + 1;
            cutAt(std::min_element(now - kCutWindows, now) - m_levels.cbegin());
        }
    }
    cutAt(voiced.size());
    return found;
}

QList<HistoryLine> secondPassLines(const QList<HistoryLine> &live, QList<HeardPart> heard)
{
    // A word too short to tell whose it is can only be theirs.
    std::set<int> speakers;
    for (const HeardPart &part : std::as_const(heard)) {
        if (part.speaker) {
            speakers.insert(*part.speaker);
        }
    }
    for (HeardPart &part : heard) {
        if (!part.mine && speakers.size() == 1) {
            part.speaker = *speakers.begin();
        }
    }
    const QString me = recordingMicrophoneSpeaker();
    // Everyone else as one, whom nobody told apart.
    const QString room = recordingRoomSpeaker();
    const QString them = std::ranges::any_of(live, [&](const HistoryLine &line) { return line.speaker == room; })
        ? room : recordingSystemAudioSpeaker();
    const QString unsure = recordingUnsureSpeaker();
    // Talking over someone doesn't make them me, so what the microphone heard
    // names nobody else; other lines of mine are a voice the person said is them.
    const auto saidIntoMicrophone = [&](const HistoryLine &line) {
        qint64 ms = 0;
        for (const HeardPart &part : heard) {
            ms += part.mine ? overlapMs(line, part) : 0;
        }
        return line.speaker == me && ms * 2 >= line.endMs - line.startMs;
    };
    QList<HistoryLine> naming;
    std::ranges::copy_if(live, std::back_inserter(naming), [&](const HistoryLine &line) {
        return line.startMs >= 0 && line.speaker != them && line.speaker != unsure && !saidIntoMicrophone(line);
    });
    // Whose lines cover the most of part, if they cover enough of it. A quick
    // reply in someone's long line isn't theirs.
    const auto nameDuring = [&](const HeardPart &part) {
        std::map<QString, qint64> covered;
        for (const HistoryLine &line : std::as_const(naming)) {
            const qint64 ms = overlapMs(line, part);
            if (!part.speaker || double(ms) >= kLeastShare * double(line.endMs - line.startMs)) {
                covered[line.speaker] += ms;
            }
        }
        const auto most = std::ranges::max_element(covered, {}, [](const auto &name) { return name.second; });
        const double leastMs = kLeastShare * std::max<qint64>(1, part.endMs - part.startMs);
        return most != covered.end() && most->second >= leastMs ? most->first : QString();
    };
    QStringList names;
    // For each speaker the pass told apart, how long they spoke under each name.
    std::map<int, std::map<QString, qint64>> named;
    for (const HeardPart &part : heard) {
        names.append(part.mine ? me : nameDuring(part));
        if (!part.mine && part.speaker && !names.last().isEmpty()) {
            named[*part.speaker][names.last()] += part.endMs - part.startMs;
        }
    }
    int number = 0;
    const auto numberTaken = [&] {
        return std::ranges::any_of(live, [&](const HistoryLine &line) { return line.speaker == recordingSpeakerName(number); });
    };
    const auto nameOf = [&](int speaker) {
        std::map<QString, qint64> &under = named[speaker];
        if (under.empty()) {
            do {
                ++number;
            } while (numberTaken());
            under[recordingSpeakerName(number)] = 0;
        }
        return std::ranges::max_element(under, {}, [](const auto &name) { return name.second; })->first;
    };

    QList<HistoryLine> lines;
    std::ranges::copy_if(live, std::back_inserter(lines), [](const HistoryLine &line) { return line.startMs < 0; });
    const HeardPart *lastPart = nullptr;
    for (qsizetype i = 0; i < heard.size(); ++i) {
        const HeardPart &part = heard.at(i);
        if (part.text.isEmpty()) {
            continue;
        }
        const QString name = !names.at(i).isEmpty() ? names.at(i) : part.speaker ? nameOf(*part.speaker)
            : speakers.empty() ? them : unsure;
        HistoryLine *last = lastPart && lastPart->mine == part.mine ? &lines.last() : nullptr;
        lastPart = &part;
        if (last && last->speaker == name && part.startMs - last->endMs < kSameLineGapMs
            && part.endMs - last->startMs <= kLongestLineMs) {
            last->text += QLatin1Char(' ') + part.text;
            last->endMs = part.endMs;
        } else {
            lines.append({part.startMs, name, part.text, part.startMs, part.endMs});
        }
    }
    // What the pass heard nothing in stays as the call has it.
    for (HistoryLine line : live) {
        if (line.startMs < 0 || line.endMs - line.startMs < kSkippedMs) {
            continue;
        }
        const auto overlaps = [&](const HeardPart &part) { return overlapMs(line, part) > 0; };
        // A line of mine the microphone heard nothing of is a voice the person
        // said is them.
        const bool mine = line.speaker == me
            && std::ranges::any_of(heard, [&](const HeardPart &part) { return part.mine && overlaps(part); });
        if (std::ranges::any_of(heard, [&](const HeardPart &part) {
                return part.mine == mine && !part.text.isEmpty() && overlaps(part);
            })) {
            continue;
        }
        const bool nameless = line.speaker == them || line.speaker == unsure || recordingSpeakerNumber(line.speaker) > 0;
        if (nameless && speakers.size() == 1) {
            line.speaker = nameOf(*speakers.begin());
        } else if (line.speaker == them && !speakers.empty()) {
            line.speaker = unsure;
        }
        line.atMs = line.startMs;
        lines.append(line);
    }
    std::ranges::stable_sort(lines, {}, &HistoryLine::atMs);
    return lines;
}

QList<HeardPart> partsByWord(const HeardPart &utterance, const QString &text, const QList<TranscriptSegment> &words,
                             const QList<SpeakerTurn> &turns)
{
    const auto speakerOf = [&turns](const TranscriptSegment &word, std::optional<int> before) {
        for (const qint64 aroundMs : kAroundWordMs) {
            std::map<int, qint64> spoken;
            for (const SpeakerTurn &turn : turns) {
                const qint64 ms = std::min(turn.endMs, word.endMs + aroundMs) - std::max(turn.startMs, word.startMs - aroundMs);
                if (ms > 0) {
                    spoken[turn.speaker] += ms;
                }
            }
            const auto most = std::ranges::max_element(spoken, {}, [](const auto &one) { return one.second; });
            if (most != spoken.end()) {
                const auto same = before ? spoken.find(*before) : spoken.end();
                return std::optional(same != spoken.end() && same->second == most->second ? *before : most->first);
            }
        }
        return before;
    };
    // What was said from one time to another, if no word of it was written.
    const auto skipped = [&](qint64 startMs, qint64 endMs) {
        std::optional<HeardPart> part;
        for (const SpeakerTurn &turn : utterance.again ? QList<SpeakerTurn>() : turns) {
            const qint64 from = std::max(startMs, turn.startMs);
            const qint64 to = std::min(endMs, turn.endMs);
            if (to - from >= kSkippedMs) {
                part = part ? HeardPart{.startMs = std::min(part->startMs, from), .endMs = std::max(part->endMs, to), .again = true}
                            : HeardPart{.startMs = from, .endMs = to, .speaker = turn.speaker, .again = true};
            }
        }
        return part;
    };
    QList<HeardPart> parts;
    qsizetype from = 0;
    qsizetype at = 0;
    qint64 writtenMs = utterance.startMs;
    for (const TranscriptSegment &word : words) {
        const QString written = word.text.trimmed();
        const qsizetype found = text.indexOf(written, at);
        if (found < 0) {
            return {};
        }
        // What is around a stretch heard again is written already.
        const qint64 middleMs = (word.startMs + word.endMs) / 2;
        if (utterance.again && middleMs >= utterance.endMs) {
            break;
        }
        at = found + written.size();
        if (utterance.again && middleMs < utterance.startMs) {
            from = at;
            continue;
        }
        const std::optional<int> speaker = speakerOf(word, parts.isEmpty() ? utterance.speaker : parts.last().speaker);
        const std::optional<HeardPart> before = skipped(writtenMs, word.startMs);
        if (parts.isEmpty() || before || parts.last().speaker != speaker) {
            if (!parts.isEmpty()) {
                parts.last().text = text.sliced(from, found - from).trimmed();
                from = found;
            }
            if (before) {
                parts.append(*before);
            }
            parts.append({.startMs = word.startMs, .speaker = speaker});
        }
        parts.last().endMs = writtenMs = word.endMs;
    }
    if (parts.isEmpty()) {
        return {};
    }
    parts.last().text = (utterance.again ? text.sliced(from, at - from) : text.sliced(from)).trimmed();
    if (const std::optional<HeardPart> after = skipped(writtenMs, utterance.endMs)) {
        parts.append(*after);
    }
    parts.first().startMs = utterance.startMs;
    parts.last().endMs = utterance.endMs;
    return parts;
}

SecondPass::SecondPass(const QString &audioPath, bool room, const AppSettings &settings, ProviderRegistry *providers,
                       QObject *parent)
    : QObject(parent)
    , m_audioPath(audioPath)
    , m_room(room)
    , m_settings(settings)
    , m_providers(providers)
    , m_cutters{UtteranceCutter(settings.audio.vadThresholdPercent), UtteranceCutter(settings.audio.vadThresholdPercent)}
    , m_transcript(new TranscriptState(this))
    , m_stream(new SpeechStream(providers, m_transcript, {.timing = TranscriptTiming::Words, .background = true}, this))
{
    m_stream->attempts()->chain()->setOptions({.readyLater = true});
    // Queued, as the stream is still ending the part.
    connect(m_stream, &SpeechStream::finished, this, [this] { takeText(m_transcript->text().simplified()); },
            Qt::QueuedConnection);
    connect(m_stream, &SpeechStream::startedOver, this, [this] { m_words.clear(); });
    connect(m_stream->attempts(), &SpeechAttempts::segments, this, [this](const QList<TranscriptSegment> &words) {
        for (const TranscriptSegment &word : words) {
            m_words.append({m_writingFromMs + word.startMs, m_writingFromMs + word.endMs, word.text});
        }
    });
    connect(m_stream, &SpeechStream::failed, this, &SecondPass::fail, Qt::QueuedConnection);
}

void SecondPass::start()
{
    trackSpeakers();
    findParts();
}

void SecondPass::openFile(std::function<void(const QByteArray &mine, const QByteArray &call)> hear)
{
    if (m_file) {
        // It may be saying it has ended.
        m_file->disconnect(this);
        m_file->deleteLater();
    }
    m_fileEnded = false;
    m_file = new StereoFile(m_audioPath, this);
    connect(m_file, &StereoFile::failed, this, &SecondPass::fail);
    connect(m_file, &StereoFile::heard, this, [this, hear = std::move(hear)](const QByteArray &left, const QByteArray &right) {
        m_room ? hear(right, left) : hear(left, right);
    });
}

void SecondPass::trackSpeakers()
{
    m_tracker = m_providers->createSpeakerTracker(m_settings.recording.speakersRunsOn.value_or(m_settings.speech.local.runsOn),
                                                  SpeakerTracker::Mode::Background, this);
    if (!m_tracker) {
        return;
    }
    connect(m_tracker, &SpeakerTracker::turnsChanged, this, [this](const QList<SpeakerTurn> &turns, qint64 settledMs) {
        m_turns = turns;
        m_trackedMs = settledMs;
        m_file->setHeld(false);
    });
    const auto done = [this] {
        std::exchange(m_tracker, nullptr)->deleteLater();
        cutParts();
    };
    connect(m_tracker, &SpeakerTracker::finished, this, done);
    connect(m_tracker, &SpeakerTracker::failed, this, [done](const QString &message) {
        qWarning().noquote() << "second pass goes on without telling speakers apart: " + message;
        done();
    });
}

// Reads the whole file once for where people speak, and who on the call.
void SecondPass::findParts()
{
    openFile([this, sentMs = qint64(0)](const QByteArray &mine, const QByteArray &call) mutable {
        m_cutters[0].add(mine);
        m_cutters[1].add(call);
        sentMs += call.size() * 1000 / kSpeechBytesPerSecond;
        if (m_tracker) {
            m_tracker->sendAudio(call);
        }
        // It may have failed on it.
        m_file->setHeld(m_tracker && sentMs - m_trackedMs > kTrackAheadMs);
    });
    connect(m_file, &StereoFile::finished, this, [this] {
        m_fileEnded = true;
        if (m_tracker) {
            m_tracker->finishInput();
        }
        cutParts();
    });
    m_file->start();
}

// Once the file is read and its speakers settled.
void SecondPass::cutParts()
{
    if (!m_fileEnded || m_tracker) {
        m_file->setHeld(false);
        return;
    }
    m_parts = m_cutters[0].utterances({}, &m_cutters[1]);
    for (HeardPart &part : m_parts) {
        part.mine = true;
    }
    for (HeardPart &said : m_cutters[1].utterances(m_turns)) {
        const QList<SpokenPart> parts = speakerParts(said.startMs, said.endMs, m_turns);
        said.speaker = parts.size() == 1 ? parts.first().speaker : std::nullopt;
        m_parts.append(said);
    }
    std::ranges::stable_sort(m_parts, {}, &HeardPart::startMs);
    m_cut = true;
    writeParts();
}

QList<SpeakerTurn> SecondPass::turnsDuring(const HeardPart &part) const
{
    QList<SpeakerTurn> turns;
    std::ranges::copy_if(m_turns, std::back_inserter(turns), [&](const SpeakerTurn &turn) {
        return !part.mine && turn.startMs < part.endMs && turn.endMs > part.startMs;
    });
    return turns;
}

void SecondPass::splitNext(QList<HeardPart> parts)
{
    m_parts.removeAt(m_next);
    const auto unwritten = std::ranges::stable_partition(parts, [](const HeardPart &part) { return !part.text.isEmpty(); });
    m_parts = m_parts.first(m_next) + parts + m_parts.sliced(m_next);
    m_next += parts.size() - std::ranges::ssize(unwritten);
    // The audio before the part being written is gone.
    std::stable_sort(m_parts.begin() + m_next, m_parts.end(),
                     [](const HeardPart &left, const HeardPart &right) { return left.startMs < right.startMs; });
}

void SecondPass::takeText(const QString &text)
{
    m_writing = false;
    HeardPart &whole = m_parts[m_next];
    const QList<SpeakerTurn> turns = turnsDuring(whole);
    const QList<HeardPart> parts = turns.isEmpty() ? QList<HeardPart>() : partsByWord(whole, text, m_words, turns);
    if (m_timesWords && !whole.again && parts.isEmpty() && !text.isEmpty() && speakerParts(whole.startMs, whole.endMs, turns).size() > 1) {
        // Again, a speaker at a time.
        m_timesWords = false;
        writeNext();
        return;
    }
    if (parts.isEmpty()) {
        // Heard again, all of it was around the stretch.
        whole.text = whole.again ? QString() : text;
        ++m_next;
    } else {
        splitNext(parts);
    }
    emit progressChanged();
    writeNext();
}

// Reads the file again, only as far as the part being written.
void SecondPass::writeParts()
{
    openFile([this](const QByteArray &mine, const QByteArray &call) {
        m_audio[0] += mine;
        m_audio[1] += call;
        writeNext();
    });
    connect(m_file, &StereoFile::finished, this, [this] {
        m_fileEnded = true;
        writeNext();
    });
    m_file->start();
    writeNext();
}

void SecondPass::writeNext()
{
    if (m_writing || !m_cut) {
        return;
    }
    if (m_waiting && m_next < m_parts.size()) {
        m_file->setHeld(true);
        return;
    }
    if (m_next == m_parts.size()) {
        m_cut = false;
        m_file->disconnect(this);
        std::ranges::stable_sort(m_parts, {}, &HeardPart::startMs);
        emit finished(m_parts);
        return;
    }
    if (!m_timesWords && !m_parts.at(m_next).mine && !m_parts.at(m_next).speaker) {
        const HeardPart whole = m_parts.at(m_next);
        QList<HeardPart> parts;
        for (const SpokenPart &part : speakerParts(whole.startMs, whole.endMs, turnsDuring(whole))) {
            parts.append({.startMs = part.startMs, .endMs = part.endMs, .speaker = part.speaker});
        }
        splitNext(parts);
    }
    const HeardPart &part = m_parts.at(m_next);
    const qsizetype from = speechBytes(std::max<qint64>(0, part.startMs - kMarginMs));
    const qsizetype to = speechBytes(part.endMs + kMarginMs);
    const qsizetype passed = std::clamp<qsizetype>(from - m_bufferStart, 0, m_audio[0].size());
    for (QByteArray &side : m_audio) {
        side.remove(0, passed);
    }
    m_bufferStart += passed;
    const QByteArray &side = m_audio[part.mine ? 0 : 1];
    const bool read = m_bufferStart + side.size() >= to;
    m_file->setHeld(read);
    if (m_writing || (!read && !m_fileEnded)) {
        return;
    }
    m_writing = true;
    m_words.clear();
    m_writingFromMs = std::max(from, m_bufferStart) / (kSpeechBytesPerSecond / 1000);
    m_stream->release();
    m_stream->reset();
    m_stream->append(side.mid(std::max<qsizetype>(0, from - m_bufferStart), to - from));
    m_stream->endInput();
    m_stream->prepare(m_settings);
}

void SecondPass::setWaiting(bool waiting)
{
    if (m_waiting != waiting) {
        m_waiting = waiting;
        writeNext();
    }
}

double SecondPass::progress() const
{
    if (m_parts.isEmpty()) {
        return 0;
    }
    return m_next == m_parts.size() ? 1 : double(m_parts.at(m_next).startMs) / double(std::max<qint64>(1, m_parts.last().endMs));
}

void SecondPass::fail(const QString &message)
{
    m_file->disconnect(this);
    m_file->setHeld(true);
    m_stream->release();
    emit failed(message);
}

} // namespace speecher
