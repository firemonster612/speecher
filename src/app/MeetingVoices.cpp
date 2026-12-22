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

// The meetings a person's voice is known from: the latest, as voices and
// microphones change.
constexpr qsizetype kMostMeetings = 10;

// Told apart, but by a number.
bool unnamed(const QString &speaker)
{
    return recordingSpeakerNumber(speaker) > 0;
}

// Notes that name is in the meeting; learned: because the person said so.
void note(VoiceMemory &memory, const QString &name, qint64 meeting, const QDateTime &at, bool learned)
{
    QList<HeardVoice> &heard = memory.people[name];
    const auto there = std::ranges::find(heard, meeting, &HeardVoice::meeting);
    if (there != heard.end()) {
        there->learned = there->learned || learned;
        return;
    }
    heard.append({meeting, at, learned, {}});
    if (heard.size() > kMostMeetings) {
        heard.removeFirst();
    }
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
    m_store.open();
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
    if (!m_keeper.renameSpeaker(meeting, from, to)) {
        return false;
    }
    if (on()) {
        const QDateTime at = m_history.entry(meeting).value_or(HistoryEntry{}).startedAt;
        m_store.edit([&](VoiceMemory &memory) {
            dropGuesses(memory, meeting, from);
            if (to == recordingMicrophoneSpeaker() || to == recordingSystemAudioSpeaker()) {
                return;
            }
            if (unnamed(to)) {
                memory.guesses.append({meeting, to, from, true});
            } else if (remember || memory.people.contains(to)) {
                note(memory, to, meeting, at, true);
            }
        });
    }
    linesChanged(meeting);
    return true;
}

void MeetingVoices::linesChanged(qint64 meeting)
{
    m_listened.remove(meeting);
    if (m_file && m_waiting.first().meeting == meeting) {
        std::exchange(m_file, nullptr)->deleteLater();
    }
    listen(meeting, this, [] {});
}

void MeetingVoices::decline(qint64 meeting, const QString &speaker)
{
    m_store.edit([&](VoiceMemory &memory) {
        for (VoiceGuess &guess : memory.guesses) {
            guess.declined = guess.declined || (guess.meeting == meeting && guess.speaker == speaker);
        }
    });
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
    m_file = new VoicesInFile(m_history.audioFile(*entry), entry->secondPass.room, lines, printer, this);
    // Queued, so the file can be let go of first: whoever waits may delete the
    // audio, and Windows won't while it is open.
    const auto heard = [this, meeting, file = m_file](const QMap<QString, VoicePrint> &voices) {
        if (m_file != file) {
            return;
        }
        delete std::exchange(m_file, nullptr);
        m_listened.insert(meeting);
        learn(meeting, voices);
        listenNext();
    };
    connect(m_file, &VoicesInFile::finished, this, heard, Qt::QueuedConnection);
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
        for (auto person = memory.people.begin(); person != memory.people.end(); ++person) {
            person->removeIf([&](const HeardVoice &heard) {
                return heard.meeting == meeting && !there.contains(person.key());
            });
            for (HeardVoice &heard : *person) {
                if (heard.meeting == meeting && heard.learned) {
                    heard.print = voices.value(person.key());
                }
            }
        }
        memory.people.removeIf([](const auto &person) { return person.value().isEmpty(); });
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
    QMap<QString, QList<VoicePrint>> known;
    for (auto person = memory().people.cbegin(); person != memory().people.cend(); ++person) {
        for (const HeardVoice &heard : person.value()) {
            known[person.key()].append(heard.print);
        }
    }
    const std::optional<VoiceMatch> match = matchVoice(print, known);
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
            note(memory, match->name, meeting, at, false);
        } else {
            memory.guesses.append({meeting, speaker, match->name, false});
        }
    });
}

} // namespace speecher
