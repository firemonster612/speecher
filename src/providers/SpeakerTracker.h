#pragma once

#include "core/SpeakerTurns.h"

#include <QByteArray>
#include <QList>
#include <QObject>

namespace speecher {

// Tells the speakers in one run of audio apart. Every call returns at once,
// and turns come back as signals. Times count from the first audio sent, so
// audio left out has to be sent as quiet. A failure ends the tracking and
// nothing else. Deleting it stops it, without waiting.
class SpeakerTracker : public QObject {
    Q_OBJECT

public:
    enum class Mode {
        // For a call as it runs: turns settle about a second behind it.
        Live,
        // For a call that has ended: a little more accurate, and it gives way
        // to any dictation or recording.
        Background,
    };

    using QObject::QObject;

    // The next audio, 16 kHz mono signed 16-bit PCM.
    virtual void sendAudio(const QByteArray &pcm) = 0;
    // No more audio comes; finished() follows once all of it is settled.
    virtual void finishInput() = 0;

signals:
    // Every turn so far, and how far into the audio they are certain; speakers
    // keep their numbers. An open turn ends there and may go on.
    void turnsChanged(const QList<speecher::SpeakerTurn> &turns, qint64 settledMs);
    // The tracker's last signal: after the turns of all the audio, or in place
    // of what is missing, message saying why.
    void finished();
    void failed(const QString &message);
};

} // namespace speecher
