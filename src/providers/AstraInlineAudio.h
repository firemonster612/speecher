#pragma once

#include "providers/PcmWav.h"
#include "providers/SpeechAudio.h"

#include <QLatin1StringView>
#include <QString>

namespace speecher {

// Speech audio sent inline to Astra: its per-request limits and its WAV data URL.

enum class AstraAudioLimit { None, Duration, InlineSize };

constexpr QLatin1StringView kAstraAudioUrlPrefix("data:audio/wav;base64,");

// Which Astra limit 16 kHz mono PCM of this size exceeds, so a caller can
// reject it before encoding anything.
constexpr AstraAudioLimit astraAudioLimit(qsizetype pcmBytes)
{
    constexpr qsizetype maxPcmBytes = 20 * 60 * kSpeechBytesPerSecond;
    constexpr qsizetype maxInlineBytes = 50 * 1024 * 1024;
    constexpr qsizetype wavHeaderBytes = 44;
    if (pcmBytes > maxPcmBytes) {
        return AstraAudioLimit::Duration;
    }
    // Padded Base64 uses four bytes for each group of up to three WAV bytes.
    const qsizetype base64Bytes = 4 * ((pcmBytes + wavHeaderBytes + 2) / 3);
    return kAstraAudioUrlPrefix.size() + base64Bytes > maxInlineBytes ? AstraAudioLimit::InlineSize
                                                                       : AstraAudioLimit::None;
}

inline QString astraAudioUrl(const QByteArray &pcm)
{
    return kAstraAudioUrlPrefix + QString::fromLatin1(wavFromPcm16Mono(pcm, kSpeechSampleRateHz).toBase64());
}

} // namespace speecher
