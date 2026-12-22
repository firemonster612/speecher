#include "recording/RecordingTranscript.h"

#include "core/history/HistoryEntry.h"
#include "recording/RecordingPresentation.h"

#include <QDebug>
#include <QDir>
#include <QFileInfo>
#include <QStandardPaths>

namespace speecher {

QString recordingFolder(const RecordingSettings &settings)
{
    return settings.folder.isEmpty()
        ? QDir(QStandardPaths::writableLocation(QStandardPaths::DocumentsLocation)).filePath(QStringLiteral("Speecher"))
        : settings.folder;
}

// Letters and digits of any script stay, lowered; every run of anything else
// is one dash.
QString recordingPath(const QString &folder, const QString &title, RecordingFormat format, const QDateTime &startedAt)
{
    QString name;
    for (const QChar c : title.toLower()) {
        if (c.isLetterOrNumber()) {
            name += c;
        } else if (!name.isEmpty() && !name.endsWith(QLatin1Char('-'))) {
            name += QLatin1Char('-');
        }
    }
    if (!name.isEmpty() && !name.endsWith(QLatin1Char('-'))) {
        name += QLatin1Char('-');
    }
    name += startedAt.toString(QStringLiteral("yyyy-MM-dd-HHmm"));
    return QDir(folder).filePath(name + (format == RecordingFormat::PlainText ? QStringLiteral(".txt")
                                                                               : QStringLiteral(".md")));
}

// Opened NewOnly, so an existing file is never written to, and a name taken
// by the time it opens moves on to the next. Unbuffered, so a line that could
// not be written is not written after all with the next.
bool RecordingTranscript::create(const QString &path, QString *error)
{
    const QFileInfo requested(path);
    if (!QDir().mkpath(requested.absolutePath())) {
        *error = recordingFileError(requested.absolutePath(), QStringLiteral("the folder could not be created"));
        return false;
    }
    const QString stem = requested.completeBaseName();
    const QString suffix = requested.suffix().isEmpty() ? QString() : QLatin1Char('.') + requested.suffix();
    for (int copy = 1;; ++copy) {
        const QString name = copy == 1 ? requested.fileName() : QStringLiteral("%1-%2%3").arg(stem).arg(copy).arg(suffix);
        m_file.setFileName(requested.dir().filePath(name));
        if (m_file.open(QIODevice::WriteOnly | QIODevice::NewOnly | QIODevice::Unbuffered)) {
            return true;
        }
        if (!m_file.exists()) {
            *error = recordingFileError(m_file.fileName(), m_file.errorString());
            return false;
        }
    }
}

bool RecordingTranscript::goOn(const QString &path, QString *error)
{
    m_file.setFileName(path);
    if (!m_file.exists() || !m_file.open(QIODevice::ReadWrite | QIODevice::Unbuffered) || !m_file.seek(m_file.size())) {
        *error = recordingFileError(path, m_file.exists() ? m_file.errorString() : QStringLiteral("it is gone"));
        return false;
    }
    return true;
}

QString RecordingTranscript::path() const
{
    return m_file.fileName();
}

bool RecordingTranscript::append(qint64 elapsedMs, const QString &speaker, const QString &text, QString *error)
{
    if (!m_file.isOpen()) {
        *error = recordingFileError(m_file.fileName(), QStringLiteral("part of an earlier line could not be removed"));
        return false;
    }
    const QByteArray line = (transcriptLineText({elapsedMs, speaker, text.simplified()}) + QLatin1Char('\n')).toUtf8();
    const qint64 end = m_file.pos();
    if (m_file.write(line) != line.size() || !m_file.flush()) {
        *error = recordingFileError(m_file.fileName(), m_file.errorString());
        // What part of the line went in is cut off, so the next line does not
        // run on from it; a file that cannot be cut takes no more lines.
        if (!m_file.resize(end)) {
            m_file.close();
        }
        return false;
    }
    return true;
}

// Unbuffered and never shorter than what it replaces for longer than one
// write, so a reader following the file loses nothing.
void RecordingTranscript::renameSpeaker(const QString &from, const QString &to)
{
    QFile written(m_file.fileName());
    if (!m_file.isOpen() || !written.open(QIODevice::ReadOnly)) {
        return;
    }
    const QByteArray before = written.readAll();
    const QByteArray after = withSpeakerRenamed(before, from, to);
    if (!m_file.seek(0) || m_file.write(after) != after.size()) {
        m_file.seek(0);
        m_file.write(before);
    }
    m_file.resize(m_file.pos());
}

void RecordingTranscript::close()
{
    m_file.close();
}

} // namespace speecher
