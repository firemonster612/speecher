#pragma once

// History on disk: every entry in one SQLite file, searched through an FTS5
// trigram index, with the dictations' audio in a folder beside it. It also
// keeps what each entry may hold: an entry never keeps more than its `kept`.

#include "core/history/HistoryEntry.h"
#include "core/history/HistoryPolicy.h"
#include "core/history/HistorySearchIndex.h"

#include <QList>
#include <QObject>
#include <QString>
#include <QStringList>
#include <QTimer>

#include <optional>

namespace speecher {

class HistoryStore : public QObject {
    Q_OBJECT

public:
    // Opens databasePath, creating it closed to other users, or ":memory:"
    // for a History that goes when the process does, as a seed's does.
    // audioFolder holds dictation audio; an entry's audioPath is relative to
    // it. Entries deleted and not restored before the last run are purged.
    HistoryStore(const QString &databasePath, const QString &audioFolder, QObject *parent = nullptr);
    ~HistoryStore() override;

    // False when the file couldn't be opened or created; every call then
    // keeps and finds nothing.
    bool isOpen() const;
    // Whether search goes through the trigram index. Without it (an SQLite
    // older than 3.34), and while the index starts over after many entries
    // were deleted at once, every search scans the entries with instr. That
    // finds the same but for a few rare capitals, as of the German sharp s.
    bool searchesByTrigram() const;
    // Where an entry's audio file is; empty when it has none.
    QString audioFile(const HistoryEntry &entry) const;

    // Adds an entry, dropping what its `kept` doesn't allow: text, raw text
    // and the app's id below Text, audio below Audio. Returns its id, or 0
    // when it couldn't be written.
    qint64 add(const HistoryEntry &entry);
    // Adds every entry or none, as add does each, oldest first.
    bool addAll(const QList<HistoryEntry> &entries);
    // As addAll, marking in the same transaction that source was imported;
    // false, adding nothing, once it was (imported).
    bool importAll(const QString &source, const QList<HistoryEntry> &entries);
    bool imported(const QString &source) const;

    // One page of the entries that still hold text, newest first: in the
    // order they came in, which is the order they finished in. (A page in
    // time order would make the index find every match before cutting it.)
    QList<HistoryHit> search(const HistoryQuery &query) const;
    // How many entries the query finds over every page.
    int count(const HistoryQuery &query) const;
    std::optional<HistoryEntry> entry(qint64 id) const;
    // The app names and profile ids among the entries that hold text, most
    // used first, for search's filters.
    QStringList appNames() const;
    QStringList profiles() const;

    // A Recording's lines, oldest first. appendLine adds one as its file gets
    // it; finishRecording ends the entry once the recording stops: when,
    // its length, how it ended (Missed where that missed speech, else
    // Complete) and its audio file (empty for none), with its text and word
    // count taken from its lines, which search then finds. Neither says
    // changed for a line, which comes many times a minute.
    bool appendLine(qint64 entryId, const HistoryLine &line);
    QList<HistoryLine> lines(qint64 entryId) const;
    bool finishRecording(qint64 id, const QDateTime &finishedAt, qint64 audioMs, const RecordingEnd &end,
                         const QString &audioPath);
    // Finishes the Recordings a crash left running, Interrupted, at their
    // file's last change, or their start where the file is gone, with the
    // audio they have. The newest asks whether it goes on, and does with
    // reopenRecording.
    void finishUnfinishedRecordings();
    bool reopenRecording(qint64 id);
    // Takes a finished Recording's lines, text and word count from its file
    // again once the file changed since, as an edit in Open file changes it,
    // so the reader, export and search say what the file says. False when
    // the file changed into something other than lines ("[00:00:04] me:
    // …"), which leaves History's lines as they were; true while they are
    // in step, or there is no file to be in step with.
    bool syncRecordingFile(qint64 id);
    // syncRecordingFile for every finished Recording whose file changed
    // since, checking each file's time in one pass, as a search does first.
    void syncRecordingFiles();
    // Sets a dictation's, edit's or file's Refined Transcript, keeping its raw
    // one, as Refine again's Keep this does. False for an entry without text.
    bool setText(qint64 id, const QString &text);
    // A dictation without words yet is added Unfinished, with its audio, as it
    // starts, and listed once finishUnfinished says it is over, and why it has
    // none. setProblem says why another try failed, and transcribed gives it
    // the words after all. False once it is gone.
    bool finishUnfinished(qint64 id, const QDateTime &finishedAt, qint64 audioMs, const QString &problem);
    bool setProblem(qint64 id, const QString &problem);
    bool transcribed(qint64 id, const HistoryEntry &words);
    // Finishes those a crash left running at their file's last change, and
    // deletes those that heard nothing.
    void recoverUnfinished();

    // Names a Recording, running or finished; its files keep the name they
    // started with. False for any other entry.
    bool setTitle(qint64 id, const QString &title);

    // Gives a Recording's lines by from to to, who may have lines already: the
    // two are then one. A finished one's file follows, unless it was changed
    // into something other than lines. False when the file refused it.
    // only: that line alone.
    bool renameSpeaker(qint64 id, const QString &from, const QString &to, const std::optional<HistoryLine> &only = {});
    // Where a finished Recording's second pass is. One that ends, None, takes
    // audio kept only for it along; an edit to the file ends it.
    bool setSecondPass(qint64 id, const HistorySecondPass &pass);
    // The Recordings whose second pass waits, the oldest first.
    QList<qint64> waitingSecondPasses() const;
    // Gives a finished Recording other lines, here and in its file, unless the
    // person edited the file. Failed: the file or History refused them.
    enum class Replaced { Done, Edited, Failed };
    Replaced replaceRecording(qint64 id, const QList<HistoryLine> &lines);

    // Deletes an entry and its lines at once, leaving its files, for a
    // Recording, whose transcript and audio the person chooses to keep or not.
    bool remove(qint64 id);
    // Deletes a Recording's transcript and audio files, returning those that
    // wouldn't go, so its entry can stay until they do.
    QStringList deleteRecordingFiles(const HistoryEntry &entry) const;
    // Hides an entry from every question until restore or purgeDeleted.
    bool markDeleted(qint64 id);
    bool restore(qint64 id);
    // Deletes hidden entries and their audio for good. One whose audio file
    // wouldn't go stays hidden, for the next purge to try again.
    void purgeDeleted();

    // How many dictations, edits and files finished in [from, to); an invalid
    // bound is open. Recordings never count.
    int countIn(const QDateTime &from, const QDateTime &to) const;
    // Deletes their text, raw text, app ids and audio, and with withStats the
    // entries themselves, overwriting what was deleted. An entry whose audio
    // file wouldn't go stays as it was. False when the file refused it or
    // such an entry stayed.
    bool clear(const QDateTime &from, const QDateTime &to, bool withStats);
    // Applies retention as of now: dictations and files older than textDays
    // keep only their stats, and their audio older than audioDays (never
    // longer than text) goes, except audio whose file wouldn't go, which the
    // next prune tries again. Dictations still without words go after
    // unfinishedDays, whatever the settings. Recordings keep their text and
    // audio until deleted.
    static constexpr int unfinishedDays = 7;
    void prune(const QDateTime &now, const HistorySettings &settings);

    // Home's stats: every delivered dictation and edit, oldest first.
    const QList<DictationRecord> &records() const;

signals:
    // Entry id is gone, and a later one may get its number.
    void removed(qint64 id);
    // Something a question would answer differently.
    void changed();

private:
    // False when the file is left without its schema.
    bool createSchema();
    // Deletes the audio files of the entries condition finds, returning the
    // ids of those whose file wouldn't go.
    QList<qint64> deleteAudioWhere(const QString &condition, const QVariantList &values);
    // Deletes the dictations without words that finished in [from, to), and
    // their audio. False when a file wouldn't go, whose entry stays.
    bool removeUnfinished(const QDateTime &from, const QDateTime &to);
    // After a permanent delete: takes what was deleted out of the search
    // index's segments and the write-ahead log, which keep copies of it
    // until merged and checkpointed.
    void eraseDeletedText();
    // Before the entries condition finds lose their words: starts the index
    // over where they are many, or long.
    void startIndexOverForMany(const QString &condition, const QVariantList &values);
    // One step of the index starting over.
    void indexStep();
    // True once file is gone, or never was.
    static bool deleteFile(const QString &file);
    void forgetRecords();
    // Sets a Recording's lines to lines, and its text and word count to
    // theirs. Inside the caller's transaction; false when a write failed.
    bool replaceLines(qint64 id, const QList<HistoryLine> &lines);
    // Keeps its file's last change as in step with the lines.
    bool keepFileTime(qint64 id, const QVariant &time);
    // addAll, and with a source importAll's mark.
    bool addAllMarking(const QList<HistoryEntry> &entries, const QString &source);

    QString m_connection;
    QString m_audioFolder;
    // Only once the file is open with its schema.
    std::optional<HistorySearchIndex> m_index;
    // Runs indexStep between the app's other events.
    QTimer m_indexing;
    mutable std::optional<QList<DictationRecord>> m_records;
};

} // namespace speecher
