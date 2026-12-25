package app.speecher.android.dictation

import app.speecher.android.provider.SpeechProvider
import app.speecher.android.provider.transcribesAfterStop
import app.speecher.protocol.SpeechClient
import app.speecher.protocol.SpeechEvent
import app.speecher.protocol.failureKind
import java.util.concurrent.Executor

/** The microphone, as the person set it. */
internal enum class Mic {
    On,
    /** Off, with the stream finishing the words already spoken. */
    Paused,
    /** Off for an Insert, which waits for the last words. */
    Stopped,
}

/** How the streams left the words once the microphone [stopped][Mic.Stopped]. */
internal sealed interface StreamsEnd {
    /** All of them are in the transcript. */
    data object Complete : StreamsEnd

    /** Some are only in the recording, for the service to hear again. */
    data object Owed : StreamsEnd

    /** The service failed, in a way that sending it the recording again would not change. */
    data class Failed(val reason: FailureReason, val detail: String) : StreamsEnd
}

/**
 * One dictation's streams to [provider], one after the other, and the words they heard. A stream
 * that ends or fails never stops the microphone: another takes over, or none does and the dictation
 * goes on [unserved], as on the desktop. What that costs is known at the [end][StreamsEnd].
 *
 * Everything here runs under [lock], the engine's own, which its callers hold; the streams' events
 * take it.
 */
internal class SpeechStreams(
    private val provider: SpeechProvider,
    private val connect: ((SpeechEvent) -> Unit) -> SpeechClient,
    private val lock: Any,
    private val executor: Executor,
    /** Waits out a reconnect's backoff on the executor thread. */
    private val wait: (Long) -> Unit,
    /** The words or the state of the streams changed. */
    private val onChange: () -> Unit,
    /** The last words are in, or won't come. Nothing follows. */
    private val onEnd: (StreamsEnd) -> Unit,
) {
    /** Read off the lock by the capture loop, which stops once the microphone is no longer on. */
    @Volatile
    var mic = Mic.On
        private set

    /** The words the streams are done with. */
    var finished = ""
        private set

    /** The words in progress, which may still change. */
    var interim = ""
        private set

    val transcript: String
        get() = join(finished, interim)

    /** Set while a dropped stream reopens, for the panel's hint. A session rollover shows none. */
    var reconnecting = false
        private set

    /** No service has the dictation: it is only recorded, until the stop tries again. */
    var unserved = false
        private set

    private var client: SpeechClient? = null
    /** Identifies the current stream, so a replaced one's events are dropped. */
    private var attempt = 0
    /** Audio captured while no client is open, handed to the next one [connect] returns. */
    private val unsent = mutableListOf<ByteArray>()
    /**
     * The stream a pause stopped has not ended. Audio heard after a resume waits for it in
     * [heardAfterResume], since opening the next stream any sooner would drop its final words.
     */
    private var finishingPause = false
    private val heardAfterResume = mutableListOf<ByteArray>()
    /**
     * Whether a stream was live, so losing one, or failing to reopen it, is a mid-dictation drop
     * worth reconnecting rather than a failure to connect at all.
     */
    private var streamed = false
    private var reconnectsLeft = RECONNECT_BACKOFF_MS.size
    /** A stream ended with words it may not have answered, which only the recording has. */
    private var owes = false

    /** Opens the next stream after [delayMillis]. The microphone fills [unsent] meanwhile. */
    fun open(delayMillis: Long = 0) {
        val opening = ++attempt
        executor.execute {
            if (delayMillis > 0) wait(delayMillis)
            if (synchronized(lock) { opening != attempt }) return@execute
            try {
                val opened = connect { event -> onSpeech(opening, event) }
                synchronized(lock) {
                    if (opening != attempt) {
                        opened.cancel()
                        return@execute
                    }
                    client = opened
                    // One at a time: a client can fail as it is sent audio, and what is left is
                    // then not its to send.
                    while (opening == attempt && unsent.isNotEmpty()) {
                        opened.sendAudio(unsent.removeAt(0))
                    }
                    // Paused while it connected, or opened only for what a resume heard: it ends
                    // as it opens, whether or not the microphone is back on.
                    if (opening == attempt && (mic != Mic.On || finishingPause)) opened.stop()
                }
            } catch (e: Exception) {
                synchronized(lock) { if (opening == attempt) couldNotOpen(e) }
            }
        }
    }

    fun hear(audio: ByteArray) {
        if (finishingPause) heardAfterResume.add(audio)
        else if (!unserved) client?.sendAudio(audio) ?: unsent.add(audio)
    }

    /** Lets the stream finish the words already spoken; [resume] carries on in a new one. */
    fun pause() {
        mic = Mic.Paused
        onChange()
        // Paused again before the last pause's stream ended, that one is still finishing.
        if (finishingPause || unserved) return
        finishingPause = true
        client?.stop()
    }

    fun resume() {
        mic = Mic.On
        onChange()
        if (!finishingPause && !unserved) open()
    }

    /** Has the last words finished, for [onEnd] to say how that went. */
    fun finish() {
        val wasOn = mic == Mic.On
        mic = Mic.Stopped
        // Shown before the stream is told, as a stream can end, and the dictation move on, inside
        // its stop.
        onChange()
        when {
            // Its end sees to what came after it.
            finishingPause -> {}
            unserved -> end()
            wasOn -> client?.stop()
            // Words a resume heard, left when no stream for them could open, still reach one.
            unsent.isNotEmpty() -> {
                finishingPause = true
                open()
            }
            else -> end()
        }
    }

    fun cancel() {
        attempt++
        client?.cancel()
        client = null
    }

    private fun onSpeech(opening: Int, event: SpeechEvent) =
        synchronized(lock) { if (opening == attempt) take(event) }

    private fun take(event: SpeechEvent) {
        when (event) {
            SpeechEvent.Connected -> {
                streamed = true
                reconnecting = false
                onChange()
            }
            is SpeechEvent.Partial -> {
                interim = event.text
                onChange()
            }
            is SpeechEvent.Final -> {
                finished = join(finished, event.text)
                interim = ""
                onChange()
            }
            SpeechEvent.Completed ->
                when {
                    finishingPause -> pauseFinished()
                    mic == Mic.Stopped -> end()
                    else -> {
                        // The provider ended the session itself, as ChatGPT does at its session
                        // limit. That is not an error, but it answers nothing it still had.
                        owes = true
                        reopen()
                    }
                }
            is SpeechEvent.Failed ->
                failed(
                    FailureReason.Speech(provider, event.kind),
                    event.detail.ifEmpty { "Speech connection failed" },
                    event.retryable,
                )
        }
    }

    private fun couldNotOpen(error: Exception) {
        val kind = failureKind(error)
        val retryable = error !is CannotListen && !kind.needsSignIn
        if (mic == Mic.Paused && streamed && retryable) {
            // What it was for waits in [unsent], for the next resume or Insert.
            finishingPause = false
            onChange()
        } else
            failed(
                (error as? CannotListen)?.reason ?: FailureReason.Speech(provider, kind),
                if (error is CannotListen) error.message.orEmpty()
                else "Could not connect to the speech provider",
                retryable,
            )
    }

    /**
     * A stream failed, or could not open. While the person talks or pauses, another one takes over
     * if that can help. An upload's failure is not one it helps: its words come after the stop, and
     * the Insert sends all of them.
     */
    private fun failed(reason: FailureReason, detail: String, retryable: Boolean) {
        val another = retryable && !provider.transcribesAfterStop
        when {
            mic == Mic.Stopped -> {
                owes = owes || another || finishingPause
                end(if (owes) StreamsEnd.Owed else StreamsEnd.Failed(reason, detail))
            }
            !another -> goUnserved()
            // Closed during a long pause, say, it has still ended.
            finishingPause && streamed -> {
                owes = true
                pauseFinished()
            }
            streamed && reconnectsLeft > 0 -> {
                val backoff = RECONNECT_BACKOFF_MS[RECONNECT_BACKOFF_MS.size - reconnectsLeft--]
                reconnecting = true
                owes = true
                reopen(backoff)
            }
            else -> goUnserved()
        }
    }

    private fun goUnserved() {
        endStream()
        finishingPause = false
        unsent.clear()
        heardAfterResume.clear()
        reconnecting = false
        owes = true
        unserved = true
        onChange()
    }

    /**
     * The stream a pause stopped ended. What was heard after a resume goes to the next one: one
     * that keeps listening, or, with the microphone off again, one that ends as it opens and is
     * waited on like the paused one.
     */
    private fun pauseFinished() {
        unsent.addAll(heardAfterResume)
        heardAfterResume.clear()
        finishingPause = mic != Mic.On && unsent.isNotEmpty()
        when {
            finishingPause || mic == Mic.On -> reopen()
            mic == Mic.Stopped -> end()
            else -> {
                endStream()
                onChange()
            }
        }
    }

    /** Replaces the ended stream with a new one after [delayMillis]. */
    private fun reopen(delayMillis: Long = 0) {
        endStream()
        onChange()
        open(delayMillis)
    }

    /** Lets go of the stream, keeping the words in progress: it will never finish them. */
    private fun endStream() {
        if (interim.isNotEmpty()) owes = true
        finished = transcript
        interim = ""
        cancel()
    }

    private fun end(how: StreamsEnd = if (owes) StreamsEnd.Owed else StreamsEnd.Complete) {
        attempt++
        onEnd(how)
    }
}

private fun join(before: String, after: String) =
    if (before.isEmpty()) after else if (after.isEmpty()) before else "$before $after"

/**
 * The wait before each reconnect after a dropped stream, so a Wi-Fi to mobile handoff can settle.
 * Its length is the desktop's budget of reconnects per dictation; session rollovers cost none.
 */
private val RECONNECT_BACKOFF_MS = longArrayOf(1_000, 3_000)

/**
 * The speech stream can't open, as [reason] says: the provider can't listen for the saved spoken
 * language, or Android keeps Speecher from reaching the server. Retrying would not change that.
 */
class CannotListen(val reason: FailureReason) : Exception("$reason")
