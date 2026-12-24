#pragma once

// What History holds: one entry per dictation, selection edit, transcribed
// file or Recording, how much of it was kept, and the questions a search asks.

#include "core/DictationRecord.h"

#include <QDateTime>
#include <QJsonObject>
#include <QList>
#include <QMetaType>
#include <QString>

#include <optional>

namespace speecher {

enum class HistoryKind { Dictation, Edit, File, Recording };

// What Speecher Keeps, ordered: a lower level keeps less, so the strictest of
// several rules is their minimum.
enum class HistoryKeep { Nothing, Stats, Text, Audio };

// What became of an entry's words. A dictation is Delivered, Copied (the
// receipt said the words only reached the clipboard) or Undelivered; a file
// transcription is Done; a Recording is Complete, or Missed when its
// RecordingEnd says it missed speech. An Unfinished dictation has no words yet,
// only its audio, and while it still runs it has not finished either.
enum class HistoryOutcome { Delivered, Copied, Undelivered, Done, Complete, Missed, Unfinished };

// How a Recording ended and what it missed on the way, kept with its entry so
// a warning outlives the recording.
struct RecordingEnd {
    // Stopped by the person, after Stop after silence, or by Speecher
    // quitting while it ran.
    enum class Reason { Stopped, Silence, Interrupted };
    // A side that stopped for good before the end: who, when from the start,
    // and why.
    struct StreamStop {
        QString speaker;
        qint64 atMs = 0;
        QString problem;

        bool operator==(const StreamStop &other) const = default;
    };

    Reason reason = Reason::Stopped;
    // Utterances the speech service didn't transcribe, audio dropped while a
    // stream was down, and lines the file didn't take.
    int missedUtterances = 0;
    qint64 lostAudioMs = 0;
    int unwrittenLines = 0;
    QList<StreamStop> streamStops;
    // Why its audio, asked for, wasn't saved; empty when it was.
    QString audioError;

    bool missedSpeech() const
    {
        return missedUtterances > 0 || lostAudioMs > 0 || unwrittenLines > 0 || !streamStops.isEmpty();
    }
    bool operator==(const RecordingEnd &other) const = default;
};

// The second pass over a finished Recording, which replaces its words, and the
// cleanup that can follow.
struct HistorySecondPass {
    // None: there is nothing to do, or it is done. Failed: the words from the
    // call stay until the person tries again. Interrupted: Speecher closed
    // during the recording, and the person hasn't said whether it goes on.
    enum class State { None, Waiting, Failed, Interrupted };

    State state = State::None;
    // Why it failed.
    QString problem{};
    // It runs on this computer, whatever the settings say.
    bool onThisComputer = false;
    // The audio was only recorded for it, and goes once it is over.
    bool deletesAudio = false;
    // Its words are written, and what is left is to clean them up.
    bool cleaning = false;

    bool operator==(const HistorySecondPass &other) const = default;
};

struct HistoryEntry {
    qint64 id = 0;
    HistoryKind kind = HistoryKind::Dictation;
    // finishedAt, audioMs, words, app, profile and services. Its
    // applicationId is kept only with the text.
    DictationRecord stats;
    QDateTime startedAt;
    HistoryOutcome outcome = HistoryOutcome::Delivered;
    // A file entry's file name; a Recording's name, empty when it has none.
    QString title;
    // The Refined and Raw Transcripts; nullopt when they weren't kept or
    // their retention ended.
    std::optional<QString> text;
    std::optional<QString> rawText;
    // The audio file, relative to the store's audio folder; empty without one.
    QString audioPath;
    // A file entry's input.
    QString sourcePath;
    // A file entry's saved transcript; a Recording's file.
    QString transcriptPath;
    // What was allowed when it was written, lowered as retention removes parts.
    HistoryKeep kept = HistoryKeep::Stats;
    // A Recording one microphone heard everyone of: its side is the call's.
    bool room = false;
    // A Recording of the microphone alone, which it stays when it goes on.
    bool microphoneOnly = false;
    // A finished Recording's end.
    RecordingEnd end;
    HistorySecondPass secondPass;
    // Why an Unfinished dictation has no words; empty when Speecher closed
    // during it.
    QString problem;
};

// One page of History, newest first. Every field narrows; together they AND.
struct HistoryQuery {
    // Words that must all appear, in any order, as any part of the text, raw
    // text, app name or title, ignoring case. A part in double quotes must
    // appear as written.
    QString text{};
    // Empty: every kind.
    QList<HistoryKind> kinds{};
    // The app's name as entries record it; empty: any.
    QString app{};
    // A Writing Profile's id; empty: any.
    QString profile{};
    // Finished at or after from, and before to; invalid: open.
    QDateTime from{};
    QDateTime to{};
    // Leaves out dictations still without words.
    bool withText = false;
    int limit = 100;
    // The last entry of the previous page, for the next one; 0: the first page.
    qint64 beforeId = 0;

    bool operator==(const HistoryQuery &) const = default;
};

// One line of a Recording: when its text was finalised, from the start, or after
// the second pass when they began to say it, who
// said it (me, them) and what.
struct HistoryLine {
    qint64 atMs = 0;
    QString speaker;
    QString text;
    // When it was spoken; -1 for a line nobody spoke, which says what
    // happened, and for one read back from the file.
    qint64 startMs = -1;
    qint64 endMs = -1;
    // The words before they were cleaned up; empty where nothing changed.
    QString asSpoken{};

    bool operator==(const HistoryLine &other) const = default;
};

struct HistoryHit {
    HistoryEntry entry;
    // The entry's text with each match between \x02 and \x03.
    QString highlighted;
};

// "hh:mm:ss" since a recording started, for its lines and its duration.
QString recordingClock(qint64 elapsedMs);
// line as a Recording's plain text file has it, without the line break:
// "[00:00:04] me: Can you see my screen?". parseTranscriptLine reads one back,
// trimmed; none where it is anything else.
QString transcriptLineText(const HistoryLine &line);
std::optional<HistoryLine> parseTranscriptLine(const QString &line);
// A Recording's file with from's lines, or the one line only, given to to, and
// every other byte as it was.
QByteArray withSpeakerRenamed(const QByteArray &transcript, const QString &from, const QString &to,
                              const std::optional<HistoryLine> &only = {});
// A name as a line can hold it: on one line, with no colon, which ends it.
QString speakerNameFit(const QString &name);

QString historyKindName(HistoryKind kind);
std::optional<HistoryKind> historyKindFromName(const QString &name);
QString historyKeepName(HistoryKeep keep);
std::optional<HistoryKeep> historyKeepFromName(const QString &name);
QString historyOutcomeName(HistoryOutcome outcome);
std::optional<HistoryOutcome> historyOutcomeFromName(const QString &name);
// How the store and the UI carry a RecordingEnd: { reason (stopped, silence,
// interrupted), missedUtterances, lostAudioMs, unwrittenLines, streamStops:
// [{ speaker, atMs, problem }], audioError }, a count left out at 0.
QJsonObject recordingEndJson(const RecordingEnd &end);
RecordingEnd recordingEndFromJson(const QJsonObject &object);
// The same for a HistorySecondPass: { state (waiting, failed, interrupted), problem,
// onThisComputer, deletesAudio, cleaning }, empty for None.
QJsonObject secondPassJson(const HistorySecondPass &pass);
HistorySecondPass secondPassFromJson(const QJsonObject &object);

// The parts of a search a match needs, each folded to lower case: the quoted
// phrases as written, then the other words.
QStringList historySearchTerms(const QString &text);
// text with each case-insensitive occurrence of a term between \x02 and \x03;
// overlapping occurrences merge into one mark.
QString highlightHistoryMatches(const QString &text, const QStringList &terms);

} // namespace speecher

Q_DECLARE_METATYPE(speecher::HistoryEntry)
Q_DECLARE_METATYPE(speecher::HistoryLine)
Q_DECLARE_METATYPE(speecher::HistoryKind)
Q_DECLARE_METATYPE(speecher::HistoryKeep)
Q_DECLARE_METATYPE(speecher::HistoryOutcome)
