#include "dictation/SessionSound.h"

#include <utility>

namespace speecher {

SessionSound::SessionSound(AudioInput *audio, MediaController *media, QObject *parent)
    : QObject(parent)
    , m_audio(audio)
    , m_media(media)
{
    connect(m_audio, &AudioInput::started, this, [this] {
        if (m_microphone == Microphone::Starting) {
            setMicrophone(Microphone::On);
            emit microphoneStarted();
        }
    });
    connect(m_audio, &AudioInput::stopped, this, [this] { answer(setMicrophone(Microphone::Off)); });
    connect(m_audio, &AudioInput::failed, this, [this](const QString &message) {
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
    m_audio->start();
}

void SessionSound::resumeMicrophone()
{
    m_audio->clearPreRoll();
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
        m_audio->stop();
    }
}

void SessionSound::abortMicrophone()
{
    if (microphoneOpen()) {
        m_audio->abort();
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
    m_media->pausePlaying();
}

void SessionSound::muffleOthers()
{
    if (m_muffler) {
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
