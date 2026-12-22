#include "recording/StereoFile.h"

#include <QAudioDecoder>
#include <QUrl>

#include <algorithm>
#include <utility>

namespace speecher {

StereoFile::StereoFile(const QString &path, QObject *parent)
    : QObject(parent)
    , m_decoder(new QAudioDecoder(this))
{
    m_decoder->setSource(QUrl::fromLocalFile(path));
    connect(m_decoder, &QAudioDecoder::bufferReady, this, &StereoFile::read);
    connect(m_decoder, &QAudioDecoder::finished, this, &StereoFile::finished);
    connect(m_decoder, qOverload<QAudioDecoder::Error>(&QAudioDecoder::error), this,
            [this] { emit failed(m_decoder->errorString()); });
}

void StereoFile::start()
{
    m_decoder->start();
}

void StereoFile::setHeld(bool held)
{
    if (std::exchange(m_held, held) && !held) {
        read();
    }
}

// The decoder holds its next buffer until it is read.
void StereoFile::read()
{
    while (!m_held && m_decoder->bufferAvailable()) {
        const QAudioBuffer buffer = m_decoder->read();
        const int channels = std::min(buffer.format().channelCount(), 2);
        if (buffer.format() != m_format) {
            m_format = buffer.format();
            QAudioFormat mono = m_format;
            mono.setChannelCount(1);
            for (AudioPcmConverter &converter : m_converters) {
                converter.reset(mono);
            }
        }
        const qsizetype sampleBytes = m_format.bytesPerSample();
        const qsizetype frameBytes = m_format.bytesPerFrame();
        std::array<QByteArray, 2> sides;
        for (int channel = 0; channel < channels; ++channel) {
            QByteArray side(buffer.frameCount() * sampleBytes, Qt::Uninitialized);
            const char *from = buffer.constData<char>() + channel * sampleBytes;
            for (qsizetype frame = 0; frame < buffer.frameCount(); ++frame) {
                std::copy_n(from + frame * frameBytes, sampleBytes, side.data() + frame * sampleBytes);
            }
            sides[channel] = m_converters[channel].convert(side).pcm16Mono16k;
        }
        emit heard(sides[0], sides[1]);
    }
}

} // namespace speecher
