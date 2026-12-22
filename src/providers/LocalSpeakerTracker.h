#pragma once

#include "providers/LocalSpeechEngine.h"

#include <QObject>

#include <memory>

namespace speecher {

class LocalSpeakerTrackerWork;
class LocalSpeechWorker;

// Tells the speakers in one run of audio apart on this computer, up to eight,
// with the diarization model. Every call only queues work on a thread the
// worker gives it, and turns come back as signals on the caller's thread.
// Times count from the first audio sent, so audio left out has to be sent as
// quiet. A failure ends the tracking and nothing else.
class LocalSpeakerTracker final : public QObject {
    Q_OBJECT

public:
    enum class Mode {
        // For a call as it runs: turns settle about a second behind it.
        Live,
        // For a call that has ended: a little more accurate, and it gives way
        // to any dictation or recording.
        Background,
    };

    // modelPath is diarizationModel()'s file.
    LocalSpeakerTracker(std::shared_ptr<LocalSpeechWorker> worker, const QString &modelPath, const LocalRunsOn &runsOn,
                        Mode mode, QObject *parent = nullptr);
    // Stops at once, without waiting for the model.
    ~LocalSpeakerTracker() override;

    // The next audio, 16 kHz mono signed 16-bit PCM.
    void sendAudio(const QByteArray &pcm);
    // No more audio comes; finished() follows once all of it is settled.
    void finishInput();

signals:
    // Every turn so far, and how far into the audio they are certain; speakers
    // keep their numbers. An open turn ends there and may go on.
    void turnsChanged(const QList<speecher::SpeakerTurn> &turns, qint64 settledMs);
    // The tracker's last signal: after the turns of all the audio, or in place
    // of what is missing, message saying why.
    void finished();
    void failed(const QString &message);

private:
    std::shared_ptr<LocalSpeechWorker> m_worker;
    // Lives on a thread of its own, which deletes it.
    LocalSpeakerTrackerWork *m_work;
};

} // namespace speecher
