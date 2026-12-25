package app.speecher.android.dictation

import app.speecher.android.provider.SpeechProvider
import app.speecher.android.provider.hasBatchTranscription
import app.speecher.protocol.Cancellation
import app.speecher.protocol.preferredTranscript
import java.io.InputStream

/**
 * 80 s of audio. The batch endpoint transcribes only the first ~86 s of a recording and returns
 * that prefix as a success (docs/research/0004), so a longer dictation keeps its streamed
 * transcript rather than lose its tail; 80 s keeps a margin under the observed cutoff.
 */
private const val MAX_BYTES = 80_000L * PCM_BYTES_PER_MILLI

/**
 * ChatGPT's batch pass over the [bytes] of [audio] that [provider] streamed, or null when it is
 * off, as [transcribe] is then, or not for this one. It answers with the words of all of the audio,
 * or null when it fails or, to judge by the streamed words it is given, was cut short.
 */
internal fun secondPass(
    transcribe: ((ByteArray, Cancellation) -> String)?,
    provider: SpeechProvider,
    bytes: Long,
    audio: () -> InputStream,
): ((String, Cancellation) -> String?)? {
    if (transcribe == null || !provider.hasBatchTranscription || bytes !in 1..MAX_BYTES) return null
    return { streamed, cancellation ->
        val batch =
            try {
                transcribe(audio().use { it.readBytes() }, cancellation)
            } catch (_: Exception) {
                null
            }
        batch?.takeIf { preferredTranscript(it, streamed) == it }
    }
}
