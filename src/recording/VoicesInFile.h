#pragma once

#include "core/VoicePrint.h"
#include "core/history/HistoryEntry.h"

#include <QByteArray>
#include <QMap>
#include <QObject>

namespace speecher {

class StereoFile;
class VoicePrinter;

// How the speakers of a finished call sound, from its audio file: each from
// their longest lines, up to a minute of them.
class VoicesInFile final : public QObject {
    Q_OBJECT

public:
    // Takes printer. lines: those of whoever to print. room: one microphone
    // heard everyone.
    VoicesInFile(const QString &path, bool room, const QList<HistoryLine> &lines, VoicePrinter *printer,
                 QObject *parent = nullptr);

    void start();

signals:
    // The last signal, by name: whoever said enough, or nobody where the file
    // can't be read.
    void finished(const QMap<QString, speecher::VoicePrint> &voices);

private:
    void hear(const QByteArray &pcm);
    void printNext();

    const bool m_room;
    VoicePrinter *m_printer;
    StereoFile *m_file;
    // What to hear, by when it was said, and how far into the file it is.
    QList<HistoryLine> m_lines;
    qsizetype m_heardBytes = 0;
    QMap<QString, QByteArray> m_said;
    QMap<QString, VoicePrint> m_voices;
};

} // namespace speecher
