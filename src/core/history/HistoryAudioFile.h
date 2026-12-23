#pragma once

#include <QString>

namespace speecher {

// A Recording's audio, which can be read while HistoryAudioWriter still writes
// it and after a crash.

// The one named stem in folder; empty without one.
QString readableAudioFile(const QString &folder, const QString &stem);

// How much of file is whole: its samples a channel, 16 kHz, and the bytes they
// take, headers included.
struct ReadableAudio {
    qint64 samples = 0;
    qint64 bytes = 0;
    qint64 durationMs() const { return samples / 16; }
};
ReadableAudio readableAudio(const QString &file);

} // namespace speecher
