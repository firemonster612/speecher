#pragma once

#include "providers/LocalSpeechEngine.h"
#include "providers/SpeakerTracker.h"

#include <memory>

namespace speecher {

class LocalSpeakerTrackerWork;
class LocalSpeechWorker;

// Tells speakers apart on this computer, up to eight, with the diarization
// model, on a thread the worker gives it.
class LocalSpeakerTracker final : public SpeakerTracker {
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
    ~LocalSpeakerTracker() override;

    void sendAudio(const QByteArray &pcm) override;
    void finishInput() override;

private:
    std::shared_ptr<LocalSpeechWorker> m_worker;
    // Lives on a thread of its own, which deletes it.
    LocalSpeakerTrackerWork *m_work;
};

} // namespace speecher
