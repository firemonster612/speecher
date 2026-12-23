#pragma once

// The second pass over a call that has ended: its audio file is cut into what
// each person said, and a slower, better model writes each part again.

#include "core/AppSettings.h"
#include "core/SpeakerTurns.h"
#include "providers/SpeechTranscriber.h"
#include "core/history/HistoryEntry.h"

#include <QByteArray>
#include <QList>
#include <QObject>
#include <QString>

#include <array>
#include <functional>
#include <optional>

namespace speecher {

class ProviderRegistry;
class SpeakerTracker;
class SpeechStream;
class StereoFile;
class TranscriptState;

// Something said in a call, in milliseconds from its start.
struct HeardPart {
    // By the microphone's owner, rather than on the call.
    bool mine = false;
    qint64 startMs = 0;
    qint64 endMs = 0;
    // Who on the call, where the speakers were told apart.
    std::optional<int> speaker{};
    QString text{};
    // Heard by itself as the words around it skipped it, which it is once.
    bool again = false;
};

// Finds where speech begins and ends in audio, as a recording does while it
// runs, but long speech is cut at its quietest moment.
class UtteranceCutter {
public:
    // thresholdPercent: see speechLevel.
    explicit UtteranceCutter(int thresholdPercent);

    void add(const QByteArray &pcm);
    // No more comes. Returns every utterance, in order. What the turns say
    // someone spoke counts as speech, however quiet it is. call: the call's
    // side, whose echo this may hear.
    QList<HeardPart> utterances(const QList<SpeakerTurn> &turns = {}, const UtteranceCutter *call = nullptr) const;

private:
    int m_thresholdPercent;
    QByteArray m_pending;
    // How loud each stretch of kWindowMs is.
    QList<float> m_levels;
};

// An utterance of the call several people spoke, a part for each stretch of its
// text by one of them: every word is whoever's the turns say spoke most around
// it. A part without text is someone the words skip. words: the words of text,
// in order. None where they don't match it.
QList<HeardPart> partsByWord(const HeardPart &utterance, const QString &text, const QList<TranscriptSegment> &words,
                             const QList<SpeakerTurn> &turns);

// The lines the pass leaves: heard's words under the names the lines written
// during the call have, matched by when they were spoken. Someone the call's
// lines never told apart is "Speaker n", with a number not taken. Lines nobody
// spoke stay. Someone who only paused for a moment stays in one line.
QList<HistoryLine> secondPassLines(const QList<HistoryLine> &live, QList<HeardPart> heard);

// One pass over one file. Deleting it stops it.
class SecondPass : public QObject {
    Q_OBJECT

public:
    // Writes with settings' speech service, and tells speakers apart where
    // this computer can. room: one microphone heard everyone, so its side is
    // the call.
    SecondPass(const QString &audioPath, bool room, const AppSettings &settings, ProviderRegistry *providers,
               QObject *parent = nullptr);

    void start();
    // Whether it lets others go first: it starts nothing new meanwhile.
    void setWaiting(bool waiting);
    // How much of the call is written, 0 to 1.
    double progress() const;

signals:
    void progressChanged();
    // The last signal, one of these two.
    void finished(const QList<speecher::HeardPart> &heard);
    void failed(const QString &message);

private:
    // Opens the file and gives each buffer of it to hear, the microphone
    // owner's side first.
    void openFile(std::function<void(const QByteArray &mine, const QByteArray &call)> hear);
    void findParts();
    void trackSpeakers();
    void cutParts();
    void writeParts();
    void writeNext();
    // Takes the text of the part being written, and goes on.
    void takeText(const QString &text);
    // Puts parts in place of the next one. Those with text are written.
    void splitNext(QList<HeardPart> parts);
    QList<SpeakerTurn> turnsDuring(const HeardPart &part) const;
    void fail(const QString &message);

    const QString m_audioPath;
    const bool m_room;
    const AppSettings m_settings;
    ProviderRegistry *m_providers;
    StereoFile *m_file = nullptr;
    bool m_fileEnded = false;
    // Where the pass looks for speech, on each side.
    std::array<UtteranceCutter, 2> m_cutters;
    // Gone once it has finished or failed.
    SpeakerTracker *m_tracker = nullptr;
    QList<SpeakerTurn> m_turns;
    qint64 m_trackedMs = 0;
    // What it found, by when it began, and the part being written.
    QList<HeardPart> m_parts;
    qsizetype m_next = 0;
    // They are all found, and not all written.
    bool m_cut = false;
    // Each side's audio from m_bufferStart on, in bytes, as far as it is read.
    std::array<QByteArray, 2> m_audio;
    qsizetype m_bufferStart = 0;
    TranscriptState *m_transcript;
    SpeechStream *m_stream;
    bool m_writing = false;
    bool m_waiting = false;
    // When the words of the part being written were spoken, on the call's clock,
    // where the model says so. One that doesn't is given each speaker's part
    // of an utterance by itself.
    QList<TranscriptSegment> m_words;
    qint64 m_writingFromMs = 0;
    bool m_timesWords = true;
};

} // namespace speecher
