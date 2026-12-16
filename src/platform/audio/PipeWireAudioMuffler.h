#pragma once

#include "dictation/DictationPorts.h"

#include <memory>

class QSocketNotifier;

namespace speecher {

// Muffles other apps through a PipeWire filter-chain sink that this process
// loads while you dictate: two low-pass biquads at kMuffleCutoffHz and a gain
// of kMuffleGain, so music sounds as if under water. Each playback stream
// that follows the default output is pointed at the filter, by its name,
// through the "target.object" metadata, which WirePlumber follows without remembering it
// for the app; unmuffle() deletes those entries and unloads the filter.
// Streams a person sent somewhere on purpose, and this process's own sounds,
// stay as they are. Capture streams are never touched, so the microphone
// hears exactly what it did.
//
// If Speecher quits mid-dictation the filter goes with the process and
// PipeWire sends its streams back to the default output.
class PipeWireAudioMuffler final : public AudioMuffler {
    Q_OBJECT

public:
    static constexpr double kMuffleCutoffHz = 500.0;
    static constexpr double kMuffleGain = 0.5;
    // How the filter's sink is named: "speecher_muffle.<pid>.<n>", n
    // counting the filters this process loaded.
    static constexpr const char *kSinkName = "speecher_muffle";

    explicit PipeWireAudioMuffler(QObject *parent = nullptr);
    ~PipeWireAudioMuffler() override;

    void muffle() override;
    void unmuffle() override;

private:
    struct Connection;

    void dispatch();
    void disconnectPipeWire();

    std::unique_ptr<Connection> m_pipewire;
    QSocketNotifier *m_notifier = nullptr;
};

} // namespace speecher
