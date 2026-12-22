#pragma once

#include "platform/audio/AudioPcmConverter.h"

#include <QAudioFormat>
#include <QObject>
#include <QString>

#include <array>

class QAudioDecoder;

namespace speecher {

// A recording's audio file read back a buffer at a time, each side as 16 kHz
// mono 16-bit PCM of the same length. A file with one channel has no right.
class StereoFile : public QObject {
    Q_OBJECT

public:
    StereoFile(const QString &path, QObject *parent);

    void start();
    // Holds the reading, so a long file is never decoded faster than it is
    // used.
    void setHeld(bool held);

signals:
    void heard(const QByteArray &left, const QByteArray &right);
    void finished();
    void failed(const QString &message);

private:
    void read();

    QAudioDecoder *m_decoder;
    std::array<AudioPcmConverter, 2> m_converters;
    QAudioFormat m_format;
    bool m_held = false;
};

} // namespace speecher
