#pragma once

#include "app/RefineAgain.h"
#include "app/TranscribeSaved.h"
#include "core/history/HistoryEntry.h"
#include "frontend/quick/host/HostSingleton.h"

#include <QAbstractListModel>
#include <QObject>
#include <QQmlEngine>
#include <QTimer>
#include <QVariant>

class QAudioOutput;
class QMediaPlayer;

namespace speecher {

class ApplicationController;

// History's results as a list model, so a list view builds only the rows it
// shows and a next page adds rows instead of replacing them all. Each row
// has entry, one result as QuickHistory's results describes it, and its
// day, for the view's sections.
class HistoryResults : public QAbstractListModel {
    Q_OBJECT
    QML_ANONYMOUS
    Q_PROPERTY(int count READ count NOTIFY countChanged)

public:
    enum Role { EntryRole = Qt::UserRole + 1, DayRole };
    using QAbstractListModel::QAbstractListModel;

    int count() const { return int(m_rows.size()); }
    const QVariantList &rows() const { return m_rows; }
    int rowCount(const QModelIndex &parent = {}) const override { return parent.isValid() ? 0 : count(); }
    QVariant data(const QModelIndex &index, int role) const override;
    QHash<int, QByteArray> roleNames() const override;
    // The row holding the entry id, or -1.
    Q_INVOKABLE int indexOf(qint64 id) const;
    void reset(QVariantList rows);
    void append(const QVariantList &rows);
    // Replaces the rows with rows the same query found again, after a new
    // entry or a delete: removes the rows gone, inserts the new ones and
    // updates the rest in place, so a view keeps its place and its rows.
    void update(QVariantList rows);

signals:
    void countChanged();

private:
    QVariantList m_rows;
};

// The UI's History singleton: what the History page lists and searches, an
// entry in full, and what the page does with one (copy, Paste Again, play,
// Refine again, delete with Undo, clear; for a Recording, read, open, export
// and delete with its files). Data only; pages/history/HistoryWords.js words
// it. Times reach QML as Dates; a profile is its id with its name.
class QuickHistory final : public QObject, public HostSingleton<QuickHistory> {
    Q_OBJECT
    QML_NAMED_ELEMENT(History)
    QML_SINGLETON
    // { text, kind (all, dictation, file, recording), app, profile, when (any, today,
    // yesterday, 7d, 30d, year) }; a part left out is any. Writing it
    // searches once typing pauses (searchDelayMs), first taking the lines of
    // each Recording whose file was edited from that file again.
    Q_PROPERTY(QVariantMap query READ query WRITE setQuery NOTIFY queryChanged)
    // The entries found, newest first, a page at a time, as a list model
    // (HistoryResults) whose rows have day and entry, which is { id, kind,
    // day ("yyyy-MM-dd", local), startedAt, finishedAt, text, html (the text,
    // HTML-escaped, each match in <b>), app, appId, profile, profileName,
    // durationMs, words, outcome (delivered, copied, undelivered, done,
    // complete, missed, unfinished), problem (why an unfinished one has no
    // words, empty when Speecher closed during it), transcribing (Try again
    // is at it), hasAudio, hasRaw, title, transcriptPath, fileMissing
    // (a Recording's or a file's saved transcript is gone), sourceMissing (a
    // file's audio is gone), live (a Recording still running, which has no
    // finishedAt), ending (a finished Recording's, as recordingEndJson),
    // secondPass (a finished Recording's, as secondPassJson),
    // lines (a Recording's lines that match the search, at most three: {
    // atMs, speaker, text }) }.
    Q_PROPERTY(speecher::HistoryResults *results READ resultsModel CONSTANT)
    // How many the query finds on every page.
    Q_PROPERTY(int matches READ matches NOTIFY matchesChanged)
    // A changed query waits to be searched.
    Q_PROPERTY(bool searching READ searching NOTIFY searchingChanged)
    // How many entries hold text at all, whatever the query, and how many of
    // them are dictations and files, which clearing and keeping less delete.
    Q_PROPERTY(int kept READ kept NOTIFY changed)
    Q_PROPERTY(int keptText READ keptText NOTIFY changed)
    // The filters' choices among the entries that hold text, most used
    // first: app names, and [{ id, name }] profiles.
    Q_PROPERTY(QStringList apps READ apps NOTIFY changed)
    Q_PROPERTY(QVariantList profiles READ profiles NOTIFY changed)
    // { id, positionMs, durationMs } of the entry playing, or empty.
    Q_PROPERTY(QVariantMap playing READ playing NOTIFY playingChanged)
    // { id, progress (0 to 1) } of the Recording whose second pass runs, id 0
    // for none.
    Q_PROPERTY(QVariantMap secondPass READ secondPass NOTIFY secondPassChanged)

public:
    explicit QuickHistory(ApplicationController *controller, QObject *parent = nullptr);
    ~QuickHistory() override;

    static constexpr int searchDelayMs = 120;
    static constexpr int pageSize = 100;
    // How long a deleted entry waits for its Undo before it goes for good.
    static constexpr int undoMs = 30000;

    QVariantMap query() const { return m_query; }
    void setQuery(const QVariantMap &query);
    const QVariantList &results() const { return m_results.rows(); }
    HistoryResults *resultsModel() { return &m_results; }
    int matches() const { return m_matches; }
    // Whether the query finds more than results holds yet.
    bool hasMore() const { return m_results.count() < m_matches; }
    bool searching() const { return m_searchDelay.isActive(); }
    int kept() const { return m_kept; }
    int keptText() const { return m_keptText; }
    QStringList apps() const { return m_apps; }
    QVariantList profiles() const { return m_profiles; }
    QVariantMap playing() const;
    QVariantMap secondPass() const;

    // The next page of the query's entries.
    Q_INVOKABLE void fetchMore();
    // The newest entries of a kind (dictation, file, recording) that hold
    // every word of text, or all of them for none, as results
    // hold them, whatever the query: Meetings' list. Ask
    // again on changed.
    Q_INVOKABLE QVariantList recent(const QString &kind, int limit, const QString &text = {}) const;
    // One entry in full: what a result holds, with raw (the Raw
    // Transcript), speech and refinement (the services that ran, by id),
    // sourcePath and sourceUrl, and a Recording's lines ([{ atMs, speaker,
    // text, startMs, endMs }]), inRecordingsFolder (its file is in the folder Meetings
    // saves to) and fileDiverges (its file was changed into something
    // History can't read as lines). A Recording's lines are first taken
    // again from its file where that was edited. Empty for one that's gone.
    Q_INVOKABLE QVariantMap entry(qint64 id) const;
    // The parts of a search as History matches them, quoted phrases whole,
    // for a reader to find the same.
    Q_INVOKABLE QStringList searchTerms(const QString &text) const;
    // The entry's Refined Transcript, or with raw its Raw Transcript, on the
    // clipboard, or pasted into the app in front. A Recording copies its
    // lines as its plain text export has them.
    Q_INVOKABLE void copy(qint64 id, bool raw);
    Q_INVOKABLE void pasteAgain(qint64 id, bool raw);
    // Names a Recording, running or finished; empty takes its name away.
    Q_INVOKABLE void rename(qint64 id, const QString &title);
    // Gives a Recording's lines by from, running or finished, to name, who may
    // have lines already: the two are then one. With remember, later meetings
    // know their voice. False when its file refused it.
    Q_INVOKABLE bool renameSpeaker(qint64 id, const QString &from, const QString &name, bool remember);
    // Gives one line { atMs, speaker, text } of a finished meeting to name.
    Q_INVOKABLE bool giveLine(qint64 id, const QVariantMap &line, const QString &name);
    // A few names people say in the meeting which none of its speakers has.
    Q_INVOKABLE QStringList namesSaid(qint64 id) const;
    // Ends a Recording's second pass, waiting, running or failed, with the
    // words from the call; or tries a failed one again, with the model set for
    // it or the one this computer would use.
    Q_INVOKABLE void keepWords(qint64 id);
    Q_INVOKABLE void goOverAgain(qint64 id, bool onThisComputer);
    // Cleans up a finished Recording's words, as Clean up the transcript does
    // after each one.
    Q_INVOKABLE void cleanUp(qint64 id);
    // The path of an entry's transcript file on the clipboard, for a script or
    // an agent to read, while a Recording runs too.
    Q_INVOKABLE void copyPath(qint64 id) const;
    // Hides the entry at once; undo(token) brings it back until undoMs
    // passes. Returns the token, or -1 when nothing went.
    Q_INVOKABLE int remove(qint64 id);
    Q_INVOKABLE bool undo(int token);
    // Deletes a Recording at once, with withFiles its transcript and audio
    // files first. Returns the files that wouldn't go, whose entry then
    // stays, so trying again or deleting without them can follow.
    Q_INVOKABLE QStringList removeRecording(qint64 id, bool withFiles);
    // Plays the entry's audio from atMs, stopping any other.
    Q_INVOKABLE void play(qint64 id, qint64 atMs = 0);
    Q_INVOKABLE void stopPlaying();
    // A Recording's file, or a file entry's saved transcript, in the
    // desktop's editor, or its folder; a file entry with no saved
    // transcript shows its audio's folder.
    Q_INVOKABLE void openFile(qint64 id) const;
    Q_INVOKABLE void showInFolder(qint64 id) const;
    // Where Export offers to save a Recording as md, txt or json: beside its
    // transcript, named after it.
    Q_INVOKABLE QUrl exportFile(qint64 id, const QString &format) const;
    // Saves a Recording's lines to file, taken again from its file where
    // that was edited: md and txt as its file has them, json as [{ atMs,
    // speaker, text }]. False when the file can't be written.
    Q_INVOKABLE bool exportEntry(qint64 id, const QString &format, const QUrl &file) const;
    // Refines the entry's Raw Transcript again with a Writing Profile, as a
    // dictation into no app would; refined(id, text) or refineFailed(id,
    // message) answers. keepRefined makes text the entry's Refined
    // Transcript.
    Q_INVOKABLE void refineAgain(qint64 id, const QString &profile);
    // Transcribes an unfinished dictation's audio; its entry then has the
    // words, or the problem this time.
    Q_INVOKABLE void tryAgain(qint64 id);
    Q_INVOKABLE bool keepRefined(qint64 id, const QString &text);
    // hour, today, 7d or all: how many dictations and files finished then,
    // and deleting their words (and with withStats, the entries). clear
    // answers { succeeded, cleared, left, files }: whether it all went, how
    // many that held text were cleared, how many still hold it, and the audio
    // files that wouldn't go and kept theirs. A clear can fail with left 0,
    // on stats alone.
    Q_INVOKABLE int countIn(const QString &range) const;
    Q_INVOKABLE QVariantMap clear(const QString &range, bool withStats);

signals:
    void queryChanged();
    void matchesChanged();
    void searchingChanged();
    void changed();
    void playingChanged();
    void secondPassChanged();
    void refined(qint64 id, const QString &text);
    void refineFailed(qint64 id, const QString &message);

private:
    HistoryQuery currentQuery() const;
    // The query's first limit results, as rows; sets matches.
    QVariantList search(int limit);
    // The entries query finds, as rows.
    QVariantList resultPage(const HistoryQuery &query) const;
    // The stored entry, as entry reads it: a Recording's lines first taken
    // from its file where it changed.
    std::optional<HistoryEntry> syncedEntry(qint64 id) const;
    // terms: the search's, which pick a Recording's matching lines.
    QVariantMap resultOf(const HistoryHit &hit, const QList<WritingProfileSettings> &profiles,
                         const QStringList &terms = {}) const;
    // Reads what kept, keptText, apps and profiles say, once a change
    // rather than once for each binding that reads them.
    void readKept();

    ApplicationController *m_controller;
    QVariantMap m_query;
    HistoryResults m_results;
    int m_matches = 0;
    int m_kept = 0;
    int m_keptText = 0;
    QStringList m_apps;
    QVariantList m_profiles;
    QTimer m_searchDelay;
    QTimer m_purge;
    QMediaPlayer *m_player = nullptr;
    QAudioOutput *m_output = nullptr;
    qint64 m_playingId = 0;
    RefineAgain m_refineAgain;
    TranscribeSaved m_transcribeSaved;
};

} // namespace speecher
