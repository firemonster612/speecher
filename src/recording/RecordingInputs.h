#pragma once

// A recording's two inputs as its streams hear them.

#include "core/EchoCanceller.h"
#include "dictation/DictationPorts.h"
#include "platform/audio/AudioPcmConverter.h"

#include <memory>
#include <utility>

namespace speecher {

// The microphone as the recording's stream hears it: without what the
// speakers play when there is an echo canceller, and silent while a dictation
// has the microphone. The canceller takes the microphone whole, as Skip
// silence would throw its alignment off. It holds audio back, so it is given
// silence for the dictation rather than nothing: it stays lined up with
// system audio, what it held from before the dictation still comes out, and
// what it holds at the dictation's end is silence.
class RecordingMicrophone final : public AudioInput {
public:
    RecordingMicrophone(AudioInput *microphone,
                        AudioInput *systemAudio,
                        std::unique_ptr<EchoCanceller> canceller,
                        QObject *parent)
        : AudioInput(parent)
        , m_microphone(microphone)
        , m_canceller(std::move(canceller))
    {
        m_microphone->setParent(this);
        if (m_canceller) {
            m_microphone->keepSilence();
        }
        connect(m_microphone, &AudioInput::audioChunk, this, [this](const QByteArray &pcm) {
            const QByteArray heard = m_silenced ? QByteArray(pcm.size(), '\0') : pcm;
            deliver(m_canceller ? m_canceller->process(heard) : heard);
        });
        connect(m_microphone, &AudioInput::levelChanged, this, &AudioInput::levelChanged);
        connect(m_microphone, &AudioInput::started, this, &AudioInput::started);
        connect(m_microphone, &AudioInput::stopped, this, [this] {
            stopCancelling();
            emit stopped();
        });
        // What the canceller held goes first, while the stream still takes it.
        connect(m_microphone, &AudioInput::failed, this, [this](const QString &message) {
            stopCancelling();
            emit failed(message);
        });
        if (m_canceller && systemAudio) {
            connect(systemAudio, &AudioInput::audioChunk, this, [this](const QByteArray &pcm) {
                if (m_canceller) {
                    m_canceller->addReference(pcm);
                }
            });
        }
    }

    void start() override { m_microphone->start(); }

    void stop() override { m_microphone->stop(); }

    // What the canceller held goes too.
    void abort() override
    {
        m_microphone->abort();
        m_canceller.reset();
    }

    bool isActive() const override { return m_microphone->isActive(); }

    QString echoCancellationWarning() const override { return m_microphone->echoCancellationWarning(); }

    void setSilenced(bool silenced) { m_silenced = silenced; }

    bool cancelsEcho() const { return m_canceller != nullptr; }

    // The canceller gives back what it held, once, as nothing may go in
    // after; the microphone's audio then passes as it comes.
    void stopCancelling()
    {
        if (m_canceller) {
            deliver(std::exchange(m_canceller, nullptr)->flush());
        }
    }

private:
    void deliver(const QByteArray &pcm)
    {
        if (!pcm.isEmpty()) {
            emit audioChunk(pcm);
        }
    }

    AudioInput *m_microphone;
    std::unique_ptr<EchoCanceller> m_canceller;
    bool m_silenced = false;
};

// System audio as the recording's "them" stream hears it. The recording, not
// the stream, stops system audio, as it is also the echo canceller's
// reference: a stream that ends on its own, as when its provider refuses a
// second session, leaves the canceller cancelling.
class RecordingSystemAudio final : public AudioInput {
public:
    RecordingSystemAudio(AudioInput *systemAudio, QObject *parent)
        : AudioInput(parent)
        , m_systemAudio(systemAudio)
    {
        m_systemAudio->setParent(this);
        connect(m_systemAudio, &AudioInput::audioChunk, this, [this](const QByteArray &pcm) {
            emit audioChunk(m_silenced ? QByteArray(pcm.size(), '\0') : pcm);
        });
        connect(m_systemAudio, &AudioInput::levelChanged, this, &AudioInput::levelChanged);
        connect(m_systemAudio, &AudioInput::started, this, &AudioInput::started);
        connect(m_systemAudio, &AudioInput::stopped, this, &AudioInput::stopped);
        connect(m_systemAudio, &AudioInput::failed, this, [this](const QString &message) {
            m_capturing = false;
            emit failed(message);
        });
    }

    void start() override
    {
        m_capturing = true;
        m_systemAudio->start();
    }

    // The recording stops system audio once the microphone has, and its
    // stream takes what it delivers as it stops.
    void stop() override
    {
        if (std::exchange(m_capturing, false)) {
            m_systemAudio->stop();
        } else {
            reportLater([this] { emit stopped(); });
        }
    }

    void setSilenced(bool silenced) { m_silenced = silenced; }

    // The stream is done with system audio; stopCapture() stops it.
    void abort() override { dropReports(); }

    // From start() until system audio fails or is stopped.
    bool isActive() const override { return m_capturing; }

    // Stops it at once, with nothing more for its stream, a stop under way
    // too.
    void stopCapture()
    {
        m_capturing = false;
        m_systemAudio->abort();
    }

private:
    AudioInput *m_systemAudio;
    bool m_capturing = false;
    bool m_silenced = false;
};

} // namespace speecher
