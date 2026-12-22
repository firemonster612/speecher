#pragma once

#include "core/AppSettings.h"

#include <QDateTime>
#include <QFile>
#include <QString>

namespace speecher {

// Where transcripts go: the folder chosen, or Documents/Speecher.
QString recordingFolder(const RecordingSettings &settings);
// A recording's file in folder when the command names none: its name made
// fit for a file name, then when it started ("weekly-sync-2026-11-08-1000.md"),
// or the time alone for one without a name.
QString recordingPath(const QString &folder, const QString &title, RecordingFormat format, const QDateTime &startedAt);

// A recording's transcript on disk: one "[hh:mm:ss] speaker: text" line per
// utterance, appended and flushed as it comes, so `tail -f` follows it.
class RecordingTranscript {
public:
    // Creates the file at path, or beside it as <name>-2.<suffix> and so on
    // rather than open one that exists. False with error set when it cannot.
    bool create(const QString &path, QString *error);
    // Goes on where the file at path ends.
    bool goOn(const QString &path, QString *error);
    QString path() const;
    bool append(qint64 elapsedMs, const QString &speaker, const QString &text, QString *error);
    // Gives from's lines to to, in the same file, so what follows it goes on.
    void renameSpeaker(const QString &from, const QString &to);
    void close();

private:
    QFile m_file;
};

} // namespace speecher
