#pragma once

#include "dictation/DictationPorts.h"

#include <QTimer>

#include <memory>

class QSocketNotifier;

namespace speecher {

// Muffles other apps through a PipeWire filter-chain sink that this process
// loads while you dictate: two low-pass biquads and less gain, so music
// sounds as if under water. Each playback stream that follows the default
// output is pointed at the filter, by its name, through the "target.object"
// metadata; unmuffle() deletes those entries and unloads the filter once
// WirePlumber has moved every stream off it.
// Streams a person sent somewhere on purpose, streams whose restore key has
// an output saved in WirePlumber, and this process's own sounds stay as they
// are. Capture streams are never touched, so the microphone hears exactly
// what it did.
//
// If Speecher quits mid-dictation the filter goes with the process and
// PipeWire sends its streams back to the default output.
class PipeWireAudioMuffler final : public AudioMuffler {
    Q_OBJECT

public:
    explicit PipeWireAudioMuffler(QObject *parent = nullptr);
    ~PipeWireAudioMuffler() override;

    void muffle() override;
    void unmuffle() override;

private:
    struct Connection;

    void dispatch();
    void disconnectPipeWire();

    // Moving Bluetooth output can take WirePlumber seconds.
    static constexpr int kUnloadBackstopMs = 10000;

    std::unique_ptr<Connection> m_pipewire;
    QSocketNotifier *m_notifier = nullptr;
    QTimer m_unloadBackstop;
};

} // namespace speecher
