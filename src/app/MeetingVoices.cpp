#include "app/MeetingVoices.h"

#include "app/HistoryKeeper.h"
#include "core/SettingsStore.h"
#include "core/history/HistoryStore.h"
#include "providers/ProviderRegistry.h"
#include "recording/RecordingPresentation.h"
#include "recording/RecordingSession.h"
#include "recording/VoicesInFile.h"

#include <algorithm>
#include <utility>

namespace speecher {
namespace {

// The meetings a person's voice is known from, of those the person said and as
// many of the others: the latest, as voices and microphones change.
constexpr qsizetype kMostMeetings = 10;

// Told apart, but by a number.
bool unnamed(const QString &speaker)
{
    return recordingSpeakerNumber(speaker) > 0;
}

// Notes that name is in the meeting; voice.learned: because the person said so.
void note(VoiceMemory &memory, const QString &name, const HeardVoice &voice)
{
    QList<HeardVoice> &heard = memory.people[name];
    const auto there = std::ranges::find(heard, voice.meeting, &HeardVoice::meeting);
    if (there == heard.end()) {
        heard.append(voice);
    } else {
        there->learned = there->learned || voice.learned;
    }
    if (std::ranges::count(heard, voice.learned, &HeardVoice::learned) > kMostMeetings) {
        heard.erase(std::ranges::find(heard, voice.learned, &HeardVoice::learned));
    }
}

// name isn't in the meeting after all. Returns their voice in it. Nobody stays
// whom the person never named.
VoicePrint leave(VoiceMemory &memory, const QString &name, qint64 meeting)
{
    VoicePrint print;
    const auto person = memory.people.find(name);
    if (person == memory.people.end()) {
        return print;
    }
    if (const auto there = std::ranges::find(*person, meeting, &HeardVoice::meeting); there != person->end()) {
        print = there->print;
        person->erase(there);
    }
    if (std::ranges::none_of(*person, &HeardVoice::learned)) {
        memory.people.erase(person);
    }
    return print;
}

// Everyone's voice, from the meetings the person said they are in and those
// they plainly sound the same in. Asked anew each time, so one that rests on a
// name taken back no longer counts.
QMap<QString, QList<VoicePrint>> knownVoices(const VoiceMemory &memory)
{
    QMap<QString, QList<VoicePrint>> said;
    for (auto person = memory.people.cbegin(); person != memory.people.cend(); ++person) {
        for (const HeardVoice &heard : person.value()) {
            if (heard.learned) {
                said[person.key()].append(heard.print);
            }
        }
    }
    QMap<QString, QList<VoicePrint>> known = said;
    for (auto person = memory.people.cbegin(); person != memory.people.cend(); ++person) {
        for (const HeardVoice &heard : person.value()) {
            const std::optional<VoiceMatch> match = heard.learned ? std::nullopt : matchVoice(heard.print, said);
            if (match && match->certain && match->name == person.key()) {
                known[person.key()].append(heard.print);
            }
        }
    }
    return known;
}

void dropGuesses(VoiceMemory &memory, qint64 meeting, const QString &speaker)
{
    memory.guesses.removeIf([&](const VoiceGuess &guess) {
        return guess.meeting == meeting && guess.speaker == speaker && !guess.declined;
    });
}

} // namespace

MeetingVoices::MeetingVoices(HistoryStore &history, HistoryKeeper &keeper, SettingsStore &settings,
                             ProviderRegistry &providers, RecordingSession &recording, const QString &file,
                             QObject *parent)
    : QObject(parent)
    , m_history(history)
    , m_keeper(keeper)
    , m_settings(settings)
    , m_providers(providers)
    , m_store(file, settings.secrets())
{
    connect(&m_store, &VoiceStore::changed, this, &MeetingVoices::changed);
    connect(&settings, &SettingsStore::snapshotApplied, this, [this](const AppSettings &previous) {
        if (on() != (available() && previous.recording.rememberVoices)) {
            emit changed();
        }
    });
    connect(&recording, &RecordingSession::voiceHeard, this, [this](const QString &speaker, const VoicePrint &print) {
        recognize(m_keeper.recordingHistoryId(), speaker, print);
    });
    connect(&history, &HistoryStore::removed, this, &MeetingVoices::outlive);
    m_store.open();
}

void MeetingVoices::outlive(qint64 meeting)
{
    m_store.edit([&](VoiceMemory &memory) {
        for (QList<HeardVoice> &heard : memory.people) {
            for (HeardVoice &voice : heard) {
                voice.meeting = voice.meeting == meeting ? 0 : voice.meeting;
            }
        }
        memory.guesses.removeIf([&](const VoiceGuess &guess) { return guess.meeting == meeting; });
    });
    stopListeningTo(meeting);
    listenNext();
}

bool MeetingVoices::available() const
{
    return m_providers.printsVoices();
}

bool MeetingVoices::on() const
{
    return available() && m_settings.dictationSnapshot().recording.rememberVoices;
}

const VoiceMemory &MeetingVoices::memory() const
{
    return m_store.memory();
}

bool MeetingVoices::nameSpeaker(qint64 meeting, const QString &from, const QString &to, bool remember)
{
    if (from != to && !m_keeper.renameSpeaker(meeting, from, to)) {
        return false;
    }
    if (on()) {
        const QDateTime at = m_history.entry(meeting).value_or(HistoryEntry{}).startedAt;
        m_store.edit([&](VoiceMemory &memory) {
            dropGuesses(memory, meeting, from);
            const VoicePrint print = from == to ? VoicePrint{} : leave(memory, from, meeting);
            if (to == recordingMicrophoneSpeaker() || to == recordingSystemAudioSpeaker()) {
                return;
            }
            if (unnamed(to)) {
                memory.guesses.append({meeting, to, from, true});
            } else if (remember || memory.people.contains(to)) {
                note(memory, to, {meeting, at, true, print});
            }
        });
    }
    linesChanged(meeting);
    return true;
}

void MeetingVoices::linesChanged(qint64 meeting)
{
    stopListeningTo(meeting);
    listen(meeting, this, [] {});
}

void MeetingVoices::stopListeningTo(qint64 meeting)
{
    m_listened.remove(meeting);
    if (m_file && m_waiting.first().meeting == meeting) {
        std::exchange(m_file, nullptr)->deleteLater();
    }
}

QString MeetingVoices::decline(qint64 meeting, const QString &speaker)
{
    if (memory().people.contains(speaker)) {
        QSet<QString> there;
        for (const HistoryLine &line : m_history.lines(meeting)) {
            there.insert(line.speaker);
        }
        int number = 1;
        while (there.contains(recordingSpeakerName(number))) {
            ++number;
        }
        return nameSpeaker(meeting, speaker, recordingSpeakerName(number), false) ? recordingSpeakerName(number) : speaker;
    }
    m_store.edit([&](VoiceMemory &memory) {
        for (VoiceGuess &guess : memory.guesses) {
            guess.declined = guess.declined || (guess.meeting == meeting && guess.speaker == speaker);
        }
    });
    return speaker;
}

void MeetingVoices::forget(const QString &name)
{
    m_store.edit([&](VoiceMemory &memory) {
        memory.people.remove(name);
        memory.guesses.removeIf([&](const VoiceGuess &guess) { return guess.name == name; });
    });
}

void MeetingVoices::listen(qint64 meeting, const QObject *context, std::function<void()> done)
{
    m_waiting.append({meeting, context, std::move(done)});
    listenNext();
}

void MeetingVoices::listenNext()
{
    while (!m_file && !m_waiting.isEmpty()) {
        const qint64 meeting = m_waiting.first().meeting;
        if (!m_listened.contains(meeting) && start(meeting)) {
            return;
        }
        const Waiting next = m_waiting.takeFirst();
        if (next.context) {
            next.done();
        }
    }
}

bool MeetingVoices::start(qint64 meeting)
{
    const std::optional<HistoryEntry> entry = m_history.entry(meeting);
    if (!on() || !m_store.open() || memory().people.isEmpty() || !entry || !entry->stats.finishedAt.isValid()
        || entry->audioPath.isEmpty()) {
        return false;
    }
    QList<HistoryLine> lines = m_history.lines(meeting);
    lines.removeIf([this](const HistoryLine &line) {
        return line.startMs < 0 || (!unnamed(line.speaker) && !memory().people.contains(line.speaker));
    });
    VoicePrinter *printer = lines.isEmpty() ? nullptr : m_providers.createVoicePrinter(this);
    if (!printer) {
        return false;
    }
    m_file = new VoicesInFile(m_history.audioFile(*entry), entry->room, lines, printer, this);
    // Queued, so the file can be let go of first: whoever waits may delete the
    // audio, and Windows won't while it is open.
    const auto heard = [this, meeting, file = m_file](const std::optional<QMap<QString, VoicePrint>> &voices) {
        if (m_file != file) {
            return;
        }
        delete std::exchange(m_file, nullptr);
        m_listened.insert(meeting);
        if (voices) {
            learn(meeting, *voices);
        }
        listenNext();
    };
    connect(m_file, &VoicesInFile::finished, this, heard, Qt::QueuedConnection);
    // Its audio is gone, so what it taught before stays.
    connect(m_file, &VoicesInFile::failed, this, [heard] { heard(std::nullopt); }, Qt::QueuedConnection);
    m_file->start();
    return true;
}

void MeetingVoices::learn(qint64 meeting, const QMap<QString, VoicePrint> &voices)
{
    QSet<QString> there;
    for (const HistoryLine &line : m_history.lines(meeting)) {
        there.insert(line.speaker);
    }
    m_store.edit([&](VoiceMemory &memory) {
        for (const QString &name : memory.people.keys()) {
            if (!there.contains(name)) {
                leave(memory, name, meeting);
                continue;
            }
            for (HeardVoice &heard : memory.people[name]) {
                if (heard.meeting == meeting) {
                    heard.print = voices.value(name);
                }
            }
        }
    });
    for (auto voice = voices.cbegin(); voice != voices.cend(); ++voice) {
        recognize(meeting, voice.key(), voice.value());
    }
}

void MeetingVoices::recognize(qint64 meeting, const QString &speaker, const VoicePrint &print)
{
    if (!on() || !unnamed(speaker) || !m_store.open()) {
        return;
    }
    const std::optional<VoiceMatch> match = matchVoice(print, knownVoices(memory()));
    if (!match) {
        m_store.edit([&](VoiceMemory &memory) { dropGuesses(memory, meeting, speaker); });
        return;
    }
    if (memory().guesses.contains(VoiceGuess{meeting, speaker, match->name, true})) {
        return;
    }
    const bool named = match->sure && m_keeper.renameSpeaker(meeting, speaker, match->name);
    const QDateTime at = m_history.entry(meeting).value_or(HistoryEntry{}).startedAt;
    m_store.edit([&](VoiceMemory &memory) {
        dropGuesses(memory, meeting, speaker);
        if (named) {
            note(memory, match->name, {meeting, at, false, print});
        } else {
            memory.guesses.append({meeting, speaker, match->name, false});
        }
    });
}

} // namespace speecher
