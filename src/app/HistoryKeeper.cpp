#include "app/HistoryKeeper.h"

#include "core/SeenApps.h"
#include "core/SettingsStore.h"
#include "core/history/HistoryStore.h"
#include "dictation/DictationSession.h"
#include "dictation/SessionRecording.h"
#include "recording/RecordingPresentation.h"
#include "recording/RecordingSession.h"
#include "recording/RecordingStatus.h"
#include "transcribe/FileTranscriptionSession.h"
#include "transcribe/TranscribeQueue.h"

#include <QFileInfo>
#include <QTimer>

#include <algorithm>
#include <limits>
#include <utility>

namespace speecher {

std::optional<RecordingRequest> goOnRequest(const HistoryStore &history, qint64 id)
{
    const std::optional<HistoryEntry> found = history.entry(id);
    if (!found || found->secondPass.state != HistorySecondPass::State::Interrupted) {
        return std::nullopt;
    }
    int speakers = 0;
    for (const HistoryLine &line : history.lines(id)) {
        speakers = std::max(speakers, recordingSpeakerNumber(line.speaker));
    }
    return RecordingRequest{.path = found->transcriptPath,
                            .title = found->title,
                            .microphoneOnly = found->microphoneOnly,
                            .room = found->room,
                            .goesOn = RecordingRequest::GoesOn{id, found->stats.audioMs, speakers}};
}

HistoryKeeper::HistoryKeeper(HistoryStore &history, SeenApps &seenApps, SettingsStore &settings,
                             DictationSession &session, FileTranscriptionSession &files, RecordingSession &recording,
                             bool seeded, QObject *parent)
    : QObject(parent)
    , m_history(history)
    , m_seenApps(seenApps)
    , m_settings(settings)
    , m_session(session)
    , m_files(files)
    , m_recording(recording)
    , m_seeded(seeded)
{
    connect(&session, &DictationSession::dictationFinished, this, &HistoryKeeper::keepDictation);
    // The record describes the transcript Home shows, so it goes whenever
    // that transcript does: a new session starting (which drops the last
    // transcript, delivered or not) and a delivery. The session reports a
    // delivery first, then (while History keeps it) its entry.
    connect(&session, &DictationSession::stateChanged, this, [this] {
        if (m_session.state() == DictationState::Starting) {
            forgetLastRecord();
            // An edit's follow-up is still of the edit's recording.
            if (!m_session.reviewUp()) {
                m_unfinished = 0;
            }
        }
    });
    connect(&session, &DictationSession::transcriptDelivered, this, &HistoryKeeper::forgetLastRecord);
    connect(&files, &FileTranscriptionSession::fileFinished, this,
            [this](int, const TranscribeFileResult &result) { keepFile(result); });
    keepUnfinished();
    keepRecordings();
    // Retention runs at start, hourly, after each entry and as it changes.
    prune();
    auto *hourly = new QTimer(this);
    hourly->start(60 * 60 * 1000);
    connect(hourly, &QTimer::timeout, this, &HistoryKeeper::prune);
    connect(&settings, &SettingsStore::snapshotApplied, this, [this](const AppSettings &previous) {
        if (m_settings.dictationSnapshot().history != previous.history) {
            prune();
        }
    });
}

void HistoryKeeper::setTranscribeQueue(const TranscribeQueue *queue)
{
    m_transcribeQueue = queue;
}

qint64 HistoryKeeper::recordingHistoryId() const
{
    return m_recordingEntry;
}

bool HistoryKeeper::renameSpeaker(qint64 id, const QString &from, const QString &to)
{
    if (id == m_recordingEntry && m_recording.isRecording()) {
        // It says so, and History follows.
        m_recording.renameSpeaker(from, to);
        return true;
    }
    return m_history.renameSpeaker(id, from, to);
}

void HistoryKeeper::keepUnfinished()
{
    if (!m_seeded) {
        m_history.recoverUnfinished();
    }
    SessionRecording *recording = m_session.recording();
    connect(recording, &SessionRecording::started, this, [this, recording](const HistoryEntry &entry) {
        m_unfinished = m_history.add(entry);
        if (m_unfinished == 0) {
            recording->refuse();
        }
    });
    connect(recording, &SessionRecording::saved, this, [this, recording](int audioMs, const QString &problem) {
        if (!m_history.finishUnfinished(m_unfinished, QDateTime::currentDateTime(), audioMs, problem)) {
            recording->refuse();
        }
    });
    connect(recording, &SessionRecording::taken, this, &HistoryKeeper::dropUnfinished);
    connect(recording, &SessionRecording::dropped, this, &HistoryKeeper::dropUnfinished);
}

// Deleted meanwhile, its number may be another entry's.
void HistoryKeeper::dropUnfinished()
{
    const qint64 id = std::exchange(m_unfinished, 0);
    const std::optional<HistoryEntry> found = m_history.entry(id);
    if (found && found->outcome == HistoryOutcome::Unfinished) {
        m_history.remove(id);
    }
}

void HistoryKeeper::keepRecordings()
{
    if (!m_seeded) {
        m_history.finishUnfinishedRecordings();
    }
    connect(&m_recording, &RecordingSession::started, this, [this](const QString &path, const QString &title) {
        // Before it stops, as a crash needs to know.
        const HistorySecondPass pass{.state = HistorySecondPass::State::Waiting,
                                     .deletesAudio = !m_settings.dictationSnapshot().recording.keepAudio};
        if (m_recording.goesOn()) {
            m_recordingEntry = m_recording.goesOn()->historyId;
            m_history.reopenRecording(m_recordingEntry);
            m_history.setSecondPass(m_recordingEntry, pass);
            keepStartingLines();
            return;
        }
        endInterrupted();
        HistoryEntry entry;
        entry.kind = HistoryKind::Recording;
        entry.startedAt = QDateTime::currentDateTime();
        entry.outcome = HistoryOutcome::Complete;
        entry.title = title;
        entry.transcriptPath = path;
        entry.kept = HistoryKeep::Text;
        entry.room = m_recording.inRoom();
        entry.microphoneOnly = m_recording.microphoneOnly();
        m_recordingEntry = m_history.add(entry);
        m_history.setSecondPass(m_recordingEntry, pass);
        keepStartingLines();
    });
    connect(&m_recording, &RecordingSession::lineWritten, this,
            [this](const HistoryLine &line) {
                if (m_recording.phase() == RecordingSession::Phase::Starting) {
                    m_startingRecordingLines.append(line);
                    return;
                }
                m_history.appendLine(m_recordingEntry, line);
            });
    connect(&m_recording, &RecordingSession::speakerRenamed, this, [this](const QString &from, const QString &to) {
        for (HistoryLine &line : m_startingRecordingLines) {
            line.speaker = line.speaker == from ? to : line.speaker;
        }
        m_history.renameSpeaker(m_recordingEntry, from, to);
    });
    connect(&m_recording, &RecordingSession::phaseChanged, this, [this] {
        if (m_recording.phase() == RecordingSession::Phase::Off) {
            m_startingRecordingLines.clear();
        }
    });
    connect(&m_recording, &RecordingSession::stopped, this, [this](const RecordingStatus &status) {
        // Audio the person doesn't keep is only there for the second pass, and
        // is no loss to them.
        const bool keepsAudio = m_settings.dictationSnapshot().recording.keepAudio;
        RecordingEnd end = recordingEnd(status);
        if (!keepsAudio) {
            end.audioError.clear();
        }
        // One that went on without any still has the audio from before.
        const QString audioPath = status.audioPath.isEmpty() && m_recording.goesOn()
            ? m_history.entry(m_recordingEntry).value_or(HistoryEntry{}).audioPath
            : status.audioPath;
        m_history.finishRecording(m_recordingEntry, QDateTime::currentDateTime(), status.durationMs, end, audioPath);
        // Without audio, only cleaning up the words can be left.
        const bool cleaning = audioPath.isEmpty();
        m_history.setSecondPass(m_recordingEntry, cleaning && !m_settings.dictationSnapshot().recording.cleanUp
                                                      ? HistorySecondPass{}
                                                      : HistorySecondPass{.state = HistorySecondPass::State::Waiting,
                                                                          .deletesAudio = !keepsAudio,
                                                                          .cleaning = cleaning});
    });
}

void HistoryKeeper::keepStartingLines()
{
    for (const HistoryLine &line : std::exchange(m_startingRecordingLines, {})) {
        m_history.appendLine(m_recordingEntry, line);
    }
}

// Another recording starts, so the one Speecher closed during is over.
void HistoryKeeper::endInterrupted()
{
    HistoryQuery newest;
    newest.kinds = {HistoryKind::Recording};
    newest.limit = 1;
    for (const HistoryHit &hit : m_history.search(newest)) {
        HistorySecondPass pass = hit.entry.secondPass;
        if (pass.state == HistorySecondPass::State::Interrupted) {
            pass.state = HistorySecondPass::State::Waiting;
            m_history.setSecondPass(hit.entry.id, pass);
        }
    }
}

void HistoryKeeper::keepDictation(const HistoryEntry &entry, bool intoPasswordField)
{
    m_pasteAgainText = intoPasswordField ? QString() : m_session.lastTranscript();
    if (entry.kept == HistoryKeep::Nothing) {
        return;
    }
    if (m_history.add(entry) == 0) {
        m_session.recording()->refuseWords();
    }
    prune();
    if (entry.outcome == HistoryOutcome::Undelivered) {
        return;
    }
    m_seenApps.record(entry.stats);
    m_lastRecord = entry.stats;
    emit lastRecordChanged();
}

const std::optional<DictationRecord> &HistoryKeeper::lastRecord() const
{
    return m_lastRecord;
}

void HistoryKeeper::forgetLastRecord()
{
    if (m_lastRecord) {
        m_lastRecord.reset();
        emit lastRecordChanged();
    }
}

// Its text while History keeps text, never its audio, which stays in the
// file.
void HistoryKeeper::keepFile(const TranscribeFileResult &result)
{
    const HistoryKeep keeps = std::min(m_settings.dictationSnapshot().history.keeps, HistoryKeep::Text);
    if (result.failed() || keeps == HistoryKeep::Nothing) {
        return;
    }
    HistoryEntry entry;
    entry.kind = HistoryKind::File;
    entry.outcome = HistoryOutcome::Done;
    entry.kept = keeps;
    entry.title = QFileInfo(result.path).fileName();
    entry.sourcePath = result.path;
    entry.transcriptPath = result.savedPath;
    entry.text = result.refined;
    if (!result.raw.isEmpty()) {
        entry.rawText = result.raw;
    }
    entry.stats.finishedAt = QDateTime::currentDateTime();
    entry.stats.words = countWords(result.refined);
    entry.stats.profile = m_files.plan().profile.profile;
    if (m_transcribeQueue) {
        const qint64 durationMs = m_transcribeQueue->listedFile(result.path).durationMs;
        entry.stats.audioMs = int(std::clamp<qint64>(durationMs, 0, std::numeric_limits<int>::max()));
    }
    m_history.add(entry);
    prune();
}

QString HistoryKeeper::pasteAgainText() const
{
    if (m_pasteAgainText) {
        return *m_pasteAgainText;
    }
    if (m_settings.dictationSnapshot().history.keeps < HistoryKeep::Text) {
        return {};
    }
    HistoryQuery newest;
    newest.kinds = {HistoryKind::Dictation, HistoryKind::Edit};
    newest.withText = true;
    newest.limit = 1;
    const QList<HistoryHit> hits = m_history.search(newest);
    return hits.isEmpty() ? QString() : hits.first().entry.text.value_or(QString());
}

bool HistoryKeeper::clear(const QDateTime &from, const QDateTime &to, bool withStats)
{
    // The apps first: a file that won't go leaves History as it was.
    const bool everything = withStats && !from.isValid() && !to.isValid();
    if ((everything && !m_seenApps.clear()) || !m_history.clear(from, to, withStats)) {
        return false;
    }
    if (everything) {
        forgetLastRecord();
        m_pasteAgainText.reset();
    }
    return true;
}

void HistoryKeeper::prune()
{
    // A seed's entries keep their words.
    if (m_seeded) {
        return;
    }
    m_history.prune(QDateTime::currentDateTime(), m_settings.dictationSnapshot().history);
}

} // namespace speecher
