#pragma once

#include "core/VoicePrint.h"

#include <QByteArray>
#include <QMap>
#include <QObject>

namespace speecher {

class SpeakerAudio;
class VoicePrinter;

// How each speaker of a running call sounds, from what they say while nobody
// else talks: once there is enough of it for a print, and again each time there
// is twice as much, until there is plenty.
class SpeakerVoices final : public QObject {
    Q_OBJECT

public:
    // Takes printer; audio is what both belong to.
    SpeakerVoices(SpeakerAudio *audio, VoicePrinter *printer);

signals:
    void heard(int speaker, const speecher::VoicePrint &print);

private:
    void hear(int speaker, const QByteArray &pcm);

    VoicePrinter *m_printer;
    // What each has said, until there is plenty.
    QMap<int, QByteArray> m_said;
};

} // namespace speecher
