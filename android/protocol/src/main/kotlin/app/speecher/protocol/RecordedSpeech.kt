package app.speecher.protocol

import java.io.InputStream
import java.util.concurrent.LinkedBlockingQueue

/**
 * Transcribes a recording, the 16 kHz mono PCM16 [audio] opens, through the stream [connect] opens,
 * and returns its words, blank when the service heard none. Blocks until then.
 *
 * A live stream gets the audio at the desktop's pace, about eight times as fast as it was spoken; a
 * service that transcribes once the audio ends gets it [atOnce]. A stream that drops, or that the
 * service ends before it has it all, starts over from the beginning, since nobody can say which of
 * the audio it answered. Any other failure is thrown as its [ProviderFailure], as is the last drop.
 */
fun transcribeRecording(
    audio: () -> InputStream,
    atOnce: Boolean,
    cancellation: Cancellation,
    pause: (Long) -> Unit = Thread::sleep,
    connect: ((SpeechEvent) -> Unit) -> SpeechClient,
): String {
    for (backoff in RESTART_BACKOFF_MS) {
        try {
            return transcribeOnce(audio, atOnce, cancellation, pause, connect)
        } catch (_: DroppedStream) {
            pause(backoff)
        }
    }
    return transcribeOnce(audio, atOnce, cancellation, pause, connect)
}

private class DroppedStream(kind: ProviderFailureKind, detail: String) :
    ProviderFailure(kind, detail)

private fun transcribeOnce(
    audio: () -> InputStream,
    atOnce: Boolean,
    cancellation: Cancellation,
    pause: (Long) -> Unit,
    connect: ((SpeechEvent) -> Unit) -> SpeechClient,
): String {
    val events = LinkedBlockingQueue<SpeechEvent>()
    val finals = mutableListOf<String>()
    /** Takes in [event]; true once the stream has ended well. */
    fun ended(event: SpeechEvent): Boolean {
        when (event) {
            is SpeechEvent.Final -> finals += event.text
            is SpeechEvent.Failed ->
                throw if (event.retryable) DroppedStream(event.kind, event.detail)
                else ProviderFailure(event.kind, event.detail)
            else -> {}
        }
        return event == SpeechEvent.Completed
    }
    val client = connect(events::add)
    val abort = {
        client.cancel()
        // A cancelled client reports nothing, so this ends the wait for it.
        events.add(SpeechEvent.Failed(ProviderFailureKind.Cancelled))
        Unit
    }
    try {
        return cancellation.request(abort) {
            audio().use { input ->
                val chunk = ByteArray(CHUNK_BYTES)
                while (true) {
                    val count = input.read(chunk)
                    if (count < 0) break
                    client.sendAudio(chunk.copyOf(count))
                    if (!atOnce) pause(CHUNK_INTERVAL_MS)
                    while (true) {
                        if (ended(events.poll() ?: break))
                            throw DroppedStream(ProviderFailureKind.Network, "ended early")
                    }
                }
            }
            client.stop()
            var over = false
            while (!over) over = ended(events.take())
            finals.joinToString(" ")
        }
    } finally {
        client.cancel()
    }
}

/** 100 ms, what the microphone sends at a time, sent every 12 ms as the desktop does. */
private const val CHUNK_BYTES = 3_200
private const val CHUNK_INTERVAL_MS = 12L

/** The waits before a dropped stream starts over, those of a live dictation. */
private val RESTART_BACKOFF_MS = longArrayOf(1_000, 3_000)
