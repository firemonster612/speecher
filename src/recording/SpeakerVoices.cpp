#include "recording/SpeakerVoices.h"

#include "providers/SpeechAudio.h"
#include "providers/VoicePrinter.h"
#include "recording/SpeakerAudio.h"

namespace speecher {
namespace {

constexpr qsizetype kEnoughBytes = qsizetype(kLeastVoiceMs) * kSpeechBytesPerSecond / 1000;
constexpr qsizetype kPlentyBytes = 8 * kEnoughBytes;

} // namespace

SpeakerVoices::SpeakerVoices(SpeakerAudio *audio, VoicePrinter *printer)
    : QObject(audio)
    , m_printer(printer)
{
    m_printer->setParent(this);
    connect(audio, &SpeakerAudio::audioChunk, this, [this, audio](const QByteArray &pcm) {
        const qint64 endMs = audio->deliveredMs();
        if (const std::optional<int> speaker = audio->aloneBetween(endMs - pcm.size() * 1000 / kSpeechBytesPerSecond, endMs)) {
            hear(*speaker, pcm);
        }
    });
}

void SpeakerVoices::hear(int speaker, const QByteArray &pcm)
{
    QByteArray &said = m_said[speaker];
    const qsizetype before = said.size();
    if (before >= kPlentyBytes) {
        return;
    }
    said += pcm;
    for (qsizetype mark = kEnoughBytes; mark <= kPlentyBytes; mark *= 2) {
        if (before < mark && said.size() >= mark) {
            m_printer->print(said, [this, speaker](const std::optional<VoicePrint> &print) {
                if (print) {
                    emit heard(speaker, *print);
                }
            });
        }
    }
}

} // namespace speecher
