package app.speecher.protocol

import kotlin.math.sqrt

// 16 kHz mono PCM16.
private const val BYTES_PER_SECOND = 32_000
private const val SHORTEST_BYTES = 20 * BYTES_PER_SECOND
private const val LONGEST_BYTES = 40 * BYTES_PER_SECOND

/** 300 ms. A shorter quiet is often a dip inside a phrase, and a cut there repeats a word. */
private const val PAUSE_BYTES = BYTES_PER_SECOND * 3 / 10

/** 20 dB under the utterance's loudest chunk, as RMS. */
private const val QUIET_SHARE_OF_LOUDEST = 0.1

/**
 * Where a long dictation is cut into the utterances ChatGPT reads one by one: it drops all of an
 * utterance's text once it lags too far behind its end (docs/research/0004). One ends at the first
 * pause past 20 s, or at 40 s if none comes. The desktop's AudioPieces. An upload that takes only
 * so much audio is cut at these ends too.
 */
internal class UtteranceCuts {
    private var bytes = 0
    /** How much of the utterance's end is quiet. */
    private var quietBytes = 0
    private var loudest = 0.0

    /** Whether the utterance ends after [chunk], the next 100 ms or less of its audio. */
    fun endsAfter(chunk: ByteArray): Boolean {
        val level = rms(chunk)
        loudest = maxOf(loudest, level)
        bytes += chunk.size
        quietBytes = if (level <= loudest * QUIET_SHARE_OF_LOUDEST) quietBytes + chunk.size else 0
        val ends = bytes >= LONGEST_BYTES || (bytes >= SHORTEST_BYTES && quietBytes >= PAUSE_BYTES)
        if (ends) {
            bytes = 0
            quietBytes = 0
            loudest = 0.0
        }
        return ends
    }
}

private fun rms(pcm: ByteArray): Double {
    val samples = pcm.size / 2
    if (samples == 0) return 0.0
    val squares =
        (0 until samples).sumOf {
            val sample = (pcm[2 * it].toInt() and 255) or (pcm[2 * it + 1].toInt() shl 8)
            sample.toDouble() * sample
        }
    return sqrt(squares / samples)
}
