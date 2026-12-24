#pragma once

#include "core/history/HistoryEntry.h"
#include "dictation/DictationPlan.h"
#include "dictation/DictationPorts.h"

#include <QByteArray>
#include <QList>
#include <QObject>
#include <QPointer>
#include <QString>

#include <optional>

namespace speecher {

class HistoryAudioWriter;

// A History Entry for a dictation into target with this plan, before anything
// is known of its words.
HistoryEntry dictationEntry(const DictationPlan &plan, const Target &target);

// The safety copy of one Dictation Session: everything its microphone heard,
// written to disk as it is heard, until its words are out. It stays in memory
// too, with what the session ran with, so the session can transcribe it again.
// A password field gets none, and a follow-up to an edit adds nothing to the
// edit's.
class SessionRecording : public QObject {
    Q_OBJECT

public:
    explicit SessionRecording(QObject *parent = nullptr);
    ~SessionRecording() override;

    // Where the audio is written; empty writes none.
    void setFolder(const QString &folder);
    // A new session's recording. The last one's copy goes, unless it was saved.
    void begin(const DictationPlan &plan, const Target &target);
    // The microphone listens: History hears of the recording.
    void announce();
    void hear(const QByteArray &pcm);

    // Nothing once the words are out or the recording was dropped.
    bool exists() const { return m_session.has_value(); }
    const Target &target() const { return m_session->target; }
    const QList<QByteArray> &audio() const { return m_audio; }

    // History has it, to transcribe it later. Not where it couldn't be written.
    bool isSaved() const { return m_saved; }
    // All of it, so nothing is lost with this copy.
    bool isSafe() const { return m_saved && m_whole; }
    // Letting go of it would lose what was said.
    bool isOnlyCopy() const { return exists() && !isSafe(); }
    // History couldn't write its entry.
    void refuse();
    // Nor the words of a delivery that failed, which only this still has.
    void refuseWords() { m_wordsRefused = true; }
    bool wordsRefused() const { return m_wordsRefused; }

    // Ends the file, which stays until take(), save() or drop() says what
    // becomes of it: a cancel can still be undone.
    void close();
    // Ends the file for an entry that keeps it: its name, empty where nothing
    // was heard.
    QString finishFile();
    // The words are out, or History has them: the audio file's name for the
    // entry that keeps it, or the file goes.
    QString take(bool keepsAudio);
    // The words never came out, because of problem, or because Speecher quits
    // when it is empty. The session can still transcribe it again.
    void save(int audioMs, const QString &problem = {});
    // Nobody wants it: a cancel that stood, a start that failed, silence. What
    // was saved stays in History.
    void drop();

signals:
    // entry is Unfinished, with its audio file.
    void started(const speecher::HistoryEntry &entry);
    void saved(int audioMs, const QString &problem);
    // Its words need it no more.
    void taken();
    // This copy is gone, and nothing of it is saved.
    void dropped();

private:
    struct Session {
        DictationPlan plan;
        Target target;
    };

    void deleteFile();
    void forget();

    QString m_folder;
    std::optional<Session> m_session;
    QList<QByteArray> m_audio;
    // Until its file is whole; deletes itself after.
    QPointer<HistoryAudioWriter> m_writer;
    QString m_file;
    // History heard of it.
    bool m_announced = false;
    bool m_saved = false;
    // The file has everything that was heard, as far as anyone knows.
    bool m_whole = false;
    bool m_wordsRefused = false;
};

} // namespace speecher
