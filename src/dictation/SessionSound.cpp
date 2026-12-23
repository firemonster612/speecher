#include "dictation/SessionSound.h"

#include <utility>

namespace speecher {

SessionSound::SessionSound(AudioInput *audio, MediaController *media, QObject *parent)
    : QObject(parent)
    , m_audio(audio)
    , m_input(audio)
    , m_media(media)
{
    follow(audio);
}

void SessionSound::setCamera(AudioInput *camera)
{
    m_camera = camera;
    if (camera) {
        follow(camera);
    }
}

void SessionSound::useCamera(bool camera)
{
    m_input = camera ? m_camera : m_audio;
    if (camera) {
        m_camera->warmUp();
    }
}

// Only the input in use is ever open, so the other says nothing.
void SessionSound::follow(AudioInput *input)
{
    connect(input, &AudioInput::audioChunk, this, &SessionSound::heard);
    connect(input, &AudioInput::levelChanged, this, &SessionSound::levelChanged);
    connect(input, &AudioInput::started, this, [this] {
        if (m_microphone == Microphone::Starting) {
            setMicrophone(Microphone::On);
            emit microphoneStarted();
        }
    });
    connect(input, &AudioInput::stopped, this, [this] { answer(setMicrophone(Microphone::Off)); });
    connect(input, &AudioInput::failed, this, [this](const QString &message) {
        const Microphone was = setMicrophone(Microphone::Off);
        if (was != Microphone::Off) {
            emit microphoneFailed(message, was == Microphone::Starting);
        }
    });
}

bool SessionSound::microphoneOpen() const
{
    return m_microphone != Microphone::Off;
}

bool SessionSound::microphonePausing() const
{
    return m_microphone == Microphone::Pausing;
}

void SessionSound::startMicrophone()
{
    setMicrophone(Microphone::Starting);
    m_input->start();
}

void SessionSound::resumeMicrophone()
{
    m_input->clearPreRoll();
    startMicrophone();
}

void SessionSound::pauseMicrophone()
{
    end(Microphone::Pausing);
}

void SessionSound::stopMicrophone()
{
    end(Microphone::Stopping);
}

void SessionSound::end(Microphone why)
{
    if (m_microphone == Microphone::Off) {
        answer(why);
        return;
    }
    const Microphone was = setMicrophone(why);
    if (was == Microphone::Starting || was == Microphone::On) {
        m_input->stop();
    }
}

void SessionSound::abortMicrophone()
{
    // The camera may be on before its start.
    if (microphoneOpen() || usesCamera()) {
        m_input->abort();
        setMicrophone(Microphone::Off);
    }
}

void SessionSound::answer(Microphone why)
{
    if (why == Microphone::Pausing) {
        emit microphonePaused();
    } else if (why == Microphone::Stopping) {
        emit microphoneStopped();
    }
}

SessionSound::Microphone SessionSound::setMicrophone(Microphone microphone)
{
    const bool open = microphoneOpen();
    const Microphone was = std::exchange(m_microphone, microphone);
    if (microphoneOpen() != open) {
        emit microphoneOpenChanged();
    }
    return was;
}

void SessionSound::setMuffler(AudioMuffler *muffler)
{
    m_muffler = muffler;
}

void SessionSound::pauseMedia()
{
    if (!usesCamera()) {
        m_media->pausePlaying();
    }
}

void SessionSound::muffleOthers()
{
    if (m_muffler && !usesCamera()) {
        m_muffler->muffle();
    }
}

void SessionSound::restoreOthers()
{
    m_media->resumePaused();
    if (m_muffler) {
        m_muffler->unmuffle();
    }
}

} // namespace speecher
