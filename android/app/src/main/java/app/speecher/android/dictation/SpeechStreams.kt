package app.speecher.android.dictation

import app.speecher.android.provider.SpeechProvider
import app.speecher.android.provider.transcribesAfterStop
import app.speecher.protocol.CATCH_UP_INTERVAL_MILLIS
import app.speecher.protocol.ProviderFailureKind
import app.speecher.protocol.SPEECH_CHUNK_BYTES
import app.speecher.protocol.SpeechClient
import app.speecher.protocol.SpeechEvent
import app.speecher.protocol.failureKind
import app.speecher.protocol.reconnectBackoffMillis
import java.util.concurrent.Executor

/** The microphone, as the person set it. */
internal enum class Mic {
    On,
    /** Off, with the stream finishing the words already spoken. */
    Paused,
    /** Off for good, with the stream finishing the last words. */
    Stopped,
}

/** How the streams left the words once the microphone [stopped][Mic.Stopped]. */
internal sealed interface StreamsEnd {
    /**
     * All of the audio was answered. [wordsMissing] is set where a stream that failed had words for
     * some of it and the one that heard it again had none.
     */
    data class Complete(val wordsMissing: Boolean) : StreamsEnd

    /** No service had the dictation at the end, so it is to be sent once more, all of it. */
    data object Unserved : StreamsEnd

    /** The service failed, so the words for the end of the audio are missing. */
    data class Failed(val reason: FailureReason, val detail: String) : StreamsEnd
}

/**
 * One dictation's streams to [provider], one after the other, and the words they heard.
 *
 * All of it is positions in the [recording]: a [Stream] hears it from one on, has been sent it up
 * to another and, once the microphone is off, ends at a third. [answered] says how far the finished
 * sentences reach. A stream that ends early, however it does, leaves the audio after that to the
 * next one, which hears it while the person goes on talking, and takes back the words it had for
 * it. That is the desktop's rule (ADR 0017).
 *
 * No stream's end stops the microphone. With no service left the dictation goes on [unserved].
 *
 * Everything here runs under [lock], the engine's own, which its callers hold; the streams' events
 * take it.
 */
internal class SpeechStreams(
    private val provider: SpeechProvider,
    private val connect: ((SpeechEvent) -> Unit) -> SpeechClient,
    /** Everything the microphone has heard. */
    private val recording: Recording,
    private val lock: Any,
    private val executor: Executor,
    /** Waits on the executor thread, before a reconnect and between chunks of older audio. */
    private val wait: (Long) -> Unit,
    /** The time in nanoseconds, from any start. */
    private val clock: () -> Long,
    /** The words or the state of the streams changed. */
    private val onChange: () -> Unit,
    /** The last words are in, or won't come. Nothing follows. */
    private val onEnd: (StreamsEnd) -> Unit,
) {
    /** A stream opening or open. It hears the recording from [from], and ends at [until]. */
    private class Stream(val from: Long, var until: Long?) {
        var client: SpeechClient? = null
        /** When it connected, if it has. */
        var liveAt: Long? = null
        /** It finished some words. */
        var hadWords = false
        /** How far into the recording it has been sent. */
        var sent = from
        /** Audio heard before is on its way to it, a chunk at a time. */
        var catchingUp = false
        /** It has all its audio, and was told so. */
        var finishing = false
    }

    /** Read off the lock by the capture loop, which stops once the microphone is no longer on. */
    @Volatile
    var mic = Mic.On
        private set

    private var stream: Stream? = null
    /** The audio before this has all its words, in [kept]. */
    private var answered = 0L
    private var kept = ""
    /** The current stream's words for what comes after, finished and still in progress. */
    private var finals = ""
    private var partial = ""
    /**
     * The most words there have been, with those of streams that ended early, until all the audio
     * they had, up to [takenBackTo], is answered. Those for the audio before [takenBackFrom] are
     * the ones [kept] had then.
     */
    private var takenBack = ""
    private var takenBackFrom = 0L
    private var takenBackTo = 0L
    private var wordsMissing = false

    /** Whether a stream was live, so one that can't open is worth another try. */
    private var streamed = false
    private var reconnectsLeft = reconnectBackoffMillis.size
    /** The furthest any failed stream was sent. One that got no further isn't worth more tries. */
    private var furthest = 0L

    /** Set while a dropped stream reopens, for the panel's hint. A session rollover shows none. */
    var reconnecting = false
        private set

    /** No service has the dictation: it is only recorded, until the stop tries again. */
    var unserved = false
        private set

    private val showsTakenBack
        get() = takenBack.length > join(kept, join(finals, partial)).length

    /** The words the streams are done with. */
    val finished: String
        get() = if (showsTakenBack) takenBack else join(kept, finals)

    /** The words in progress, which may still change. */
    val interim: String
        get() = if (showsTakenBack) "" else partial

    /** The most words any stream had. */
    val transcript: String
        get() = join(finished, interim)

    /** The microphone is off, and the service hears audio again that a stream before had. */
    val hearsAgain: Boolean
        get() = mic == Mic.Stopped && (reconnecting || answered < takenBackTo)

    /** Opens a stream for the audio not [answered] yet, after [backoffMillis]. */
    fun open(backoffMillis: Long = 0) {
        val next = Stream(answered, recording.bytes.takeIf { mic != Mic.On })
        stream = next
        run(next) {
            if (backoffMillis > 0) wait(backoffMillis)
            if (synchronized(lock) { next !== stream }) return@run
            val opened = connect { event -> onSpeech(next, event) }
            synchronized(lock) {
                if (next === stream) {
                    next.client = opened
                    send(next)
                } else opened.cancel()
            }
        }
    }

    /** Runs [task] of [of] on the executor; what it throws fails the stream. */
    private fun run(of: Stream, task: () -> Unit) = executor.execute {
        try {
            task()
        } catch (e: Exception) {
            synchronized(lock) { if (of === stream) couldNotOpen(of, e) }
        }
    }

    /** The recording has more. */
    fun hear() {
        stream?.let(::send)
    }

    /** Lets the stream finish the words already spoken; [resume] carries on in a new one. */
    fun pause() {
        mic = Mic.Paused
        onChange()
        endInput()
    }

    fun resume() {
        mic = Mic.On
        onChange()
        // One still finishing opens the next as it ends, or its last words would be lost.
        if (stream == null && !unserved) open()
    }

    /** Has the last words finished, for [onEnd] to say how that went. */
    fun finish() {
        mic = Mic.Stopped
        // Shown before the stream is told, as a stream can end, and the dictation move on, inside
        // its stop.
        onChange()
        if (unserved) onEnd(StreamsEnd.Unserved) else if (stream == null) carryOn() else endInput()
    }

    fun cancel() {
        stream?.client?.cancel()
        stream = null
    }

    /** The current stream, unless it has an end already, gets what was heard up to now. */
    private fun endInput() {
        val now = stream?.takeIf { it.until == null } ?: return
        now.until = recording.bytes
        send(now)
    }

    /**
     * Sends [to] what it hasn't got of its audio, then its end. More than 10 s goes a chunk at a
     * time, where the service listens live. A client can fail as it is sent audio, and is then no
     * longer the current stream's.
     */
    private fun send(to: Stream) {
        val client = to.client ?: return
        if (to.catchingUp) return
        if (to.waiting > MOST_AT_ONCE_BYTES && !provider.transcribesAfterStop) {
            to.catchingUp = true
            run(to) { catchUp(to) }
            return
        }
        while (to === stream && to.waiting > 0) sendChunk(to)
        if (to === stream && to.until != null && !to.finishing) {
            to.finishing = true
            client.stop()
        }
    }

    private fun catchUp(to: Stream) {
        while (true) {
            synchronized(lock) {
                if (to !== stream) return
                if (to.waiting == 0L) {
                    to.catchingUp = false
                    return send(to)
                }
                sendChunk(to)
            }
            wait(CATCH_UP_INTERVAL_MILLIS)
        }
    }

    private val Stream.waiting: Long
        get() = (until ?: recording.bytes) - sent

    private fun sendChunk(to: Stream) {
        val pcm = recording.read(to.sent, minOf(SPEECH_CHUNK_BYTES.toLong(), to.waiting).toInt())
        to.sent += pcm.size
        to.client?.sendAudio(pcm)
    }

    private fun onSpeech(from: Stream, event: SpeechEvent) =
        synchronized(lock) { if (from === stream) take(from, event) }

    private fun take(from: Stream, event: SpeechEvent) {
        when (event) {
            SpeechEvent.Connected -> {
                streamed = true
                from.liveAt = clock()
                reconnecting = false
                onChange()
            }
            is SpeechEvent.Partial -> {
                partial = event.text
                onChange()
            }
            is SpeechEvent.Final -> {
                finals = join(finals, event.text)
                partial = ""
                from.hadWords = true
                val upTo = minOf(from.from + (from.client?.answeredBytes ?: 0), from.sent)
                if (upTo > answered) keep(upTo)
                onChange()
            }
            SpeechEvent.Completed ->
                when {
                    from.finishing -> {
                        val hadWords = from.hadWords || partial.isNotEmpty()
                        if (!hadWords && takenBack.length > kept.length) {
                            // Nobody will do better than the words a stream before had, unless one
                            // since has heard part of that audio.
                            if (answered == takenBackFrom) kept = takenBack
                            wordsMissing = true
                        }
                        takenBackTo = 0
                        keep(from.sent)
                        cancel()
                        carryOn()
                    }
                    // The provider ended the session itself, as ChatGPT does at its session limit.
                    // That is routine for one that lasted, and else a refusal, which opening
                    // another at once would only repeat.
                    !from.catchingUp && from.lasted -> {
                        reconnectsLeft = reconnectBackoffMillis.size
                        letGo(from)
                        carryOn()
                    }
                    else ->
                        failed(
                            from,
                            FailureReason.Speech(provider, ProviderFailureKind.Network),
                            "The stream ended within seconds of starting",
                            retryable = true,
                        )
                }
            is SpeechEvent.Failed ->
                failed(
                    from,
                    FailureReason.Speech(provider, event.kind),
                    event.detail.ifEmpty { "Speech connection failed" },
                    event.retryable,
                )
        }
    }

    private val Stream.lasted: Boolean
        get() = liveAt?.let { clock() - it >= HEALTHY_NANOS } == true

    /** The words so far are all there are for the audio before [upTo]. */
    private fun keep(upTo: Long) {
        kept = join(kept, join(finals, partial))
        finals = ""
        partial = ""
        answered = upTo
        if (upTo >= takenBackTo) takenBack = ""
    }

    /** [ended] is over before its audio is: the next stream hears what it didn't answer. */
    private fun letGo(ended: Stream) {
        if (ended.sent > answered) {
            if (!showsTakenBack) {
                takenBack = transcript
                takenBackFrom = answered
            }
            takenBackTo = maxOf(takenBackTo, ended.sent)
            finals = ""
            partial = ""
        } else keep(answered)
        cancel()
    }

    private fun couldNotOpen(failed: Stream, error: Exception) {
        val kind = failureKind(error)
        val retryable = error !is CannotListen && !kind.needsSignIn
        if (mic == Mic.Paused && streamed && retryable) {
            // The audio it was for waits for the next resume or Insert.
            letGo(failed)
            reconnecting = false
            onChange()
        } else
            failed(
                failed,
                speechFailure(provider, error),
                if (error is CannotListen) error.message.orEmpty()
                else "Could not connect to the speech provider",
                retryable,
            )
    }

    /**
     * [ended] failed, or could not open. Another one takes over if that can help and tries are
     * left. An upload's failure is not one it helps.
     */
    private fun failed(ended: Stream, reason: FailureReason, detail: String, retryable: Boolean) {
        val gotFurther = ended.sent > furthest + MOST_AT_ONCE_BYTES
        furthest = maxOf(furthest, ended.sent)
        if (gotFurther && ended.lasted) reconnectsLeft = reconnectBackoffMillis.size
        letGo(ended)
        val another =
            retryable &&
                !provider.transcribesAfterStop &&
                reconnectsLeft > 0 &&
                (streamed || mic == Mic.Stopped)
        when {
            // It had answered all there was.
            retryable && mic != Mic.On && answered == recording.bytes -> carryOn()
            another -> {
                val tries = reconnectBackoffMillis
                reconnecting = true
                onChange()
                open(tries[tries.size - reconnectsLeft--])
            }
            mic != Mic.Stopped -> {
                reconnecting = false
                unserved = true
                onChange()
            }
            // The part of the dictation before a pause went well, so all of it is worth a try.
            provider.transcribesAfterStop && ended.from > 0 -> onEnd(StreamsEnd.Unserved)
            else -> onEnd(StreamsEnd.Failed(reason, detail))
        }
    }

    /** No stream is open: the next one hears what is left, if there is or may be any. */
    private fun carryOn() {
        reconnecting = false
        if (mic == Mic.Stopped && answered == recording.bytes)
            return onEnd(StreamsEnd.Complete(wordsMissing))
        onChange()
        if (mic == Mic.On || answered < recording.bytes) open()
    }
}

private fun join(before: String, after: String) =
    if (before.isEmpty()) after else if (after.isEmpty()) before else "$before $after"

/** 10 s of audio, the most a live stream gets at once. */
private const val MOST_AT_ONCE_BYTES = 10_000L * PCM_BYTES_PER_MILLI

/** How long a stream lasts before its end is routine, the desktop's 10 s. */
private const val HEALTHY_NANOS = 10_000_000_000L

/**
 * The speech stream can't open, as [reason] says: the provider can't listen for the saved spoken
 * language, or Android keeps Speecher from reaching the server. Retrying would not change that.
 */
class CannotListen(val reason: FailureReason) : Exception("$reason")

/** Why [provider] gave no words, as [error] has it. */
internal fun speechFailure(provider: SpeechProvider, error: Throwable): FailureReason =
    (error as? CannotListen)?.reason ?: FailureReason.Speech(provider, failureKind(error))
