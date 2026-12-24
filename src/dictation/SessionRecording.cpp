#include "dictation/SessionRecording.h"

#include "core/history/HistoryAudioWriter.h"
#include "dictation/PopupPresentation.h"

#include <QDir>
#include <QFile>

#include <utility>

namespace speecher {

HistoryEntry dictationEntry(const DictationPlan &plan, const Target &target)
{
    const QString &profile = plan.profile.profile;
    HistoryEntry entry;
    entry.kind = target.hasSelection() ? HistoryKind::Edit : HistoryKind::Dictation;
    entry.stats.appName = !target.applicationName.isEmpty() ? target.applicationName
        : !target.processName.isEmpty()                     ? target.processName
                                                            : QStringLiteral("Unknown app");
    entry.stats.applicationId = target.applicationId.trimmed();
    entry.stats.profile = profile;
    entry.stats.profileName = isBuiltInWritingProfile(profile)
        ? QString()
        : writingProfileLabel(profile, plan.settings.refinement.writingProfiles);
    return entry;
}

SessionRecording::SessionRecording(QObject *parent)
    : QObject(parent)
{
}

SessionRecording::~SessionRecording()
{
    close();
}

void SessionRecording::setFolder(const QString &folder)
{
    m_folder = folder;
}

void SessionRecording::begin(const DictationPlan &plan, const Target &target)
{
    drop();
    if (target.secure) {
        return;
    }
    m_session = Session{plan, target};
    if (!m_folder.isEmpty()) {
        // Parentless: its encoder, on a thread of its own, may outlast this.
        m_writer = new HistoryAudioWriter(m_folder);
        if (!m_writer->opened()) {
            std::exchange(m_writer, nullptr)->discard();
            return;
        }
        m_file = m_writer->fileName();
        m_whole = true;
        connect(m_writer, &HistoryAudioWriter::finished, this,
                [this, file = m_file](const QString &written, const QString &error) {
                    if (m_file == file) {
                        m_writer = nullptr;
                        m_file = written;
                        m_whole = m_whole && error.isEmpty();
                    }
                });
    }
}

void SessionRecording::announce()
{
    if (!m_session || m_file.isEmpty()) {
        return;
    }
    m_announced = true;
    HistoryEntry entry = dictationEntry(m_session->plan, m_session->target);
    // Whether the edit is to be made again is up to the session; what History
    // can transcribe is what was said.
    entry.kind = HistoryKind::Dictation;
    entry.outcome = HistoryOutcome::Unfinished;
    entry.startedAt = QDateTime::currentDateTime();
    entry.audioPath = m_file;
    entry.kept = HistoryKeep::Audio;
    emit started(entry);
}

void SessionRecording::hear(const QByteArray &pcm)
{
    if (!m_session) {
        return;
    }
    m_audio.append(pcm);
    if (m_writer) {
        m_writer->write(pcm);
    }
}

void SessionRecording::close()
{
    if (m_writer) {
        m_whole = m_whole && !m_writer->failed();
        m_writer->finish();
    }
}

QString SessionRecording::finishFile()
{
    close();
    return m_audio.isEmpty() ? QString() : m_file;
}

QString SessionRecording::take(bool keepsAudio)
{
    if (!keepsAudio) {
        deleteFile();
    }
    const QString file = finishFile();
    const bool existed = exists();
    forget();
    if (existed) {
        emit taken();
    }
    return file;
}

void SessionRecording::save(int audioMs, const QString &problem)
{
    close();
    m_saved = m_saved || (m_announced && !m_file.isEmpty());
    if (m_saved) {
        const QString cutShort = asSentence(problem) + QStringLiteral(" Only part of it could be written to disk.");
        emit saved(audioMs, m_whole ? problem : cutShort.trimmed());
    } else if (std::exchange(m_announced, false)) {
        emit dropped();
    }
}

void SessionRecording::refuse()
{
    m_announced = false;
    m_whole = false;
}

void SessionRecording::drop()
{
    const bool unwanted = m_session && !m_saved;
    if (!m_saved) {
        deleteFile();
    }
    forget();
    if (unwanted) {
        emit dropped();
    }
}

void SessionRecording::forget()
{
    // It finishes on its own.
    m_writer = nullptr;
    m_session.reset();
    m_audio.clear();
    m_file.clear();
    m_announced = false;
    m_saved = false;
    m_whole = false;
    m_wordsRefused = false;
}

// A writer still at it takes its file along.
void SessionRecording::deleteFile()
{
    if (m_writer) {
        std::exchange(m_writer, nullptr)->discard();
    } else if (!m_file.isEmpty()) {
        QFile::remove(QDir(m_folder).filePath(m_file));
    }
    m_file.clear();
}

} // namespace speecher
