#pragma once

#include <QtGlobal>

namespace speecher {

// The audio a speech provider takes, 16 kHz mono s16, and how fast a stream
// sends audio that is already recorded.

constexpr int kSpeechSampleRateHz = 16000;
constexpr int kSpeechBytesPerSecond = kSpeechSampleRateHz * 2;
// How much of it lasts ms, in whole samples, and how long bytes of it last.
constexpr qsizetype speechBytes(qint64 ms) { return qsizetype(ms * kSpeechBytesPerSecond / 1000) / 2 * 2; }
constexpr qint64 speechMs(qsizetype bytes) { return qint64(bytes) * 1000 / kSpeechBytesPerSecond; }
// 100 ms, the chunk size live capture sends.
constexpr qsizetype kSpeechChunkBytes = kSpeechBytesPerSecond / 10;
// One chunk every 12 ms, about 8.3 times real time, for a file or audio that
// waited for its stream. Faster-than-real-time streaming is unproven for
// Claude Voice, which also caps what it buffers before its socket connects at
// 4 MB; at this rate even its 10 s connection timeout queues only about 83 s
// of audio (2.7 MB), so the cap is never reached.
constexpr int kSpeechCatchUpIntervalMs = 12;
// How much of the quiet before an utterance goes in with it, 300 ms, so a
// first sound softer than what counts as voice is not cut.
constexpr qsizetype kUtteranceLeadInBytes = kSpeechBytesPerSecond * 3 / 10;

// A call's utterance ends at a pause this long, or once it runs this long, under
// Codex's 30 s max_utterance_duration_ms.
constexpr int kUtterancePauseMs = 800;
constexpr int kLongestUtteranceMs = 25000;

} // namespace speecher
