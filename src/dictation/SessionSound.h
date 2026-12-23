#pragma once

#include "dictation/DictationPorts.h"

#include <QObject>
#include <QString>

namespace speecher {

// What a Dictation Session does with the computer's sound: its microphone,
// which starts and stops in the background, and other apps' audio, paused or
// muffled meanwhile. A Silent Dictation has the camera for a microphone. The
// microphone answers a stop by why it was asked for, and what an ended capture
// still says never reaches the session.
class SessionSound : public QObject {
    Q_OBJECT

public:
    SessionSound(AudioInput *audio, MediaController *media, QObject *parent);

    // For Silent Dictations; none where Speecher can't read lips.
    void setCamera(AudioInput *camera);
    bool hasCamera() const { return m_camera; }
    // Which of the two the calls below are about, while neither is open. The
    // camera, slow to come on, begins to.
    void useCamera(bool camera);
    bool usesCamera() const { return m_input != m_audio; }
    const AudioInput &input() const { return *m_input; }

    // Open from start until it has stopped, post-roll and all.
    bool microphoneOpen() const;
    // Stopping for a pause, which has not taken yet.
    bool microphonePausing() const;
    // Also takes back a pause that has not taken yet.
    void startMicrophone();
    // After a pause: what a warm microphone kept rolling during it stays out.
    void resumeMicrophone();
    // The post-roll still arrives, then microphonePaused().
    void pauseMicrophone();
    // The post-roll still arrives, then microphoneStopped(), at once when it
    // is off already. While a pause's microphone stops, that ends as a stop.
    void stopMicrophone();
    // Ends it now, with no answer.
    void abortMicrophone();

    // Where the platform can muffle other apps' audio; none leaves it alone.
    void setMuffler(AudioMuffler *muffler);
    bool canMuffle() const { return m_muffler; }
    // Neither does anything for a Silent Dictation, which what plays doesn't
    // disturb.
    void pauseMedia();
    void muffleOthers();
    // Plays what a pause stopped and lifts the muffle.
    void restoreOthers();

signals:
    void heard(const QByteArray &pcm);
    void levelChanged(float level);
    // microphoneOpen() changed; before the capture that changes it starts.
    void microphoneOpenChanged();
    void microphoneStarted();
    void microphonePaused();
    void microphoneStopped();
    // It could not start, when starting, or ended by itself.
    void microphoneFailed(const QString &message, bool starting);

private:
    enum class Microphone { Off, Starting, On, Pausing, Stopping };
    // Returns where it was.
    Microphone setMicrophone(Microphone microphone);
    void follow(AudioInput *input);
    void end(Microphone why);
    void answer(Microphone why);

    AudioInput *m_audio;
    AudioInput *m_camera = nullptr;
    AudioInput *m_input;
    MediaController *m_media;
    AudioMuffler *m_muffler = nullptr;
    Microphone m_microphone = Microphone::Off;
};

} // namespace speecher
