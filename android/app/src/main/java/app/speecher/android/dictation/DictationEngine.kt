package app.speecher.android.dictation

import app.speecher.android.provider.CleanupProvider
import app.speecher.android.provider.SpeechProvider
import app.speecher.android.provider.cleanup
import app.speecher.android.provider.hasBatchTranscription
import app.speecher.android.provider.providerOrder
import app.speecher.android.provider.speech
import app.speecher.android.provider.transcribesAfterStop
import app.speecher.protocol.Cancellation
import app.speecher.protocol.ProviderFailure
import app.speecher.protocol.ProviderFailureKind
import app.speecher.protocol.ReplacedTranscript
import app.speecher.protocol.Replacement
import app.speecher.protocol.SpeechClient
import app.speecher.protocol.SpeechEvent
import app.speecher.protocol.failureKind
import app.speecher.protocol.preferredTranscript
import app.speecher.protocol.refineTranscript
import app.speecher.protocol.replaceSpoken
import java.util.concurrent.Executor

/**
 * A commit that went through: the text, how long the microphone listened, the provider that
 * transcribed it and the cleanup providers this dictation called, in order, including any that
 * failed before the transcript went in as heard. [dictated] is what was said: the text, except for
 * a selection edit, whose words were the instructions the desktop counts. [heard] is the words as
 * the speech service had them. [wordsMissing] is set when the service never answered for all of the
 * recording, and the person took what there was.
 */
data class Inserted(
    val text: String,
    val audioMillis: Long,
    val speech: SpeechProvider,
    val cleanups: List<CleanupProvider>,
    val dictated: String = text,
    val heard: String = text,
    val edit: Boolean = false,
    val wordsMissing: Boolean = false,
)

/**
 * Where a dictation is. Each phase holds only what is true in it, so a pending Insert, a running
 * request and a failure's retry can never be set together.
 */
private sealed interface Phase {
    /** Not dictating: before the start, once the words went in, or after Cancel. */
    data object Idle : Phase

    /**
     * A speech stream is open or opening. [finishingPause] is set while the stream a pause stopped
     * has not ended: audio heard after a resume waits for it, since opening the next stream any
     * sooner would drop its final words.
     */
    data class Listening(val mic: Mic, val finishingPause: Boolean = false) : Phase

    /**
     * ChatGPT's batch pass, while [cleanup] is null, or the [cleanup] runs as [request], which
     * Cancel and Insert abort. [transcript] is the words it works on, as heard.
     */
    data class Refining(
        val request: Cancellation,
        val cleanup: CleanupProvider?,
        val transcript: String,
    ) : Phase

    /**
     * The speech service has the recording again, as [request], after the stream lost some of it.
     * [transcript] is what was heard before.
     */
    data class Transcribing(val request: Cancellation, val transcript: String) : Phase

    /** [transcript] is what was heard before the failure, which Insert and Retry carry on from. */
    data class Failed(val retry: Retry, val transcript: String) : Phase
}

/** The microphone while listening. */
private sealed interface Mic {
    data object On : Mic

    /** Paused by the person: off, with the stream finishing the words already spoken. */
    data object Paused : Mic

    /**
     * Insert was tapped: off, with the stream finishing the last words, which [cleanup], if any,
     * then tidies.
     */
    data class Stopped(val cleanup: CleanupProvider?) : Mic
}

/** What Retry repeats after a failure. */
private sealed interface Retry {
    /** Commits [text] again: the field turned it down, or the selection it edits changed. */
    data class Commit(val text: String) : Retry

    /** Runs [cleanup] again on the words as heard. */
    data class Refine(val cleanup: CleanupProvider) : Retry

    /** Sends the recording to the speech service again, then does what [Insert] was tapped. */
    data object Transcribe : Retry

    /** Listens again, carrying on from the words heard so far: nothing was recorded. */
    data object Restart : Retry
}

/** The Insert the person tapped, which [cleanup], if any, tidies. */
private data class Insert(val cleanup: CleanupProvider?)

class DictationEngine(
    private val capture: (() -> Boolean, (ByteArray, Float) -> Unit) -> Unit,
    private val stopCapture: () -> Unit,
    private val connect: (SpeechProvider, (SpeechEvent) -> Unit) -> SpeechClient,
    /**
     * Refines the raw transcript, reporting the refined text so far as it streams in, until the
     * [Cancellation] aborts it. Null when the profile does no cleanup, so the transcript goes in as
     * heard.
     */
    private val refine: (CleanupProvider, String, Cancellation, (String) -> Unit) -> String?,
    /**
     * ChatGPT's batch re-transcription of the session's PCM16 audio, until the [Cancellation]
     * aborts it; null skips that pass.
     */
    private val transcribe: ((ByteArray, Cancellation) -> String)?,
    /** Transcribes the whole recording again, blocking until then; throws what kept it from it. */
    private val transcribeAgain: (SpeechProvider, Recording, Cancellation) -> String = { _, _, _ ->
        error("No recording")
    },
    /**
     * The safety copy of a dictation that starts, or null in a password field, which is never
     * recorded.
     */
    private val record: () -> Recording? = { null },
    /** Puts non-blank text into the field; false when it could not. */
    private val commit: (String) -> Boolean,
    /**
     * Binds the words to the field focused now, the only one [commit] may put them into. Called by
     * each tap that acts: an Insert that stops the listening or commits, and a Retry.
     */
    private val bindField: () -> Unit,
    private val executor: Executor,
    private val onState: (DictationState) -> Unit,
    /** Waits out a reconnect's backoff on the executor thread. */
    private val pause: (Long) -> Unit = Thread::sleep,
    /**
     * Pauses other apps' media from the tap until Insert, Cancel or a failure stops the microphone,
     * when [resumeMedia] lets it play again. A pause keeps it paused: the person is still
     * mid-dictation.
     */
    private val pauseMedia: () -> Unit = {},
    private val resumeMedia: () -> Unit = {},
    /** The replacements an Insert applies to the words as heard, read once per dictation. */
    private val replacements: () -> List<Replacement> = { emptyList() },
    /** The dictation is done: its words went in, or there were none to put in. */
    private val onCommitted: (Inserted) -> Unit = {},
    /** The field turned the words down. They may still go in later, for [onCommitted] to hear. */
    private val onRefused: (Inserted, FailureReason) -> Unit = { _, _ -> },
    /**
     * The field's selected text, null when nothing is selected or the field is a password field.
     * Read when Insert refined is tapped, and again before the edit replaces it.
     */
    private val selection: () -> String? = { null },
    /**
     * Revises the selected text (the second argument) as the spoken instructions (the third) say,
     * until the [Cancellation] aborts it. Null when the profile does no cleanup.
     */
    private val editSelection: (CleanupProvider, String, String, Cancellation) -> String? =
        { _, _, _, _ ->
            null
        },
) : AutoCloseable {
    @Volatile
    var state: DictationState = DictationState.Listening()
        private set

    /** Read off the lock by the capture loop, which stops once the microphone is no longer on. */
    @Volatile private var phase: Phase = Phase.Idle

    private var client: SpeechClient? = null
    /**
     * Audio captured while no client is open, at the tap or during a reconnect, handed to the next
     * client [connect] returns.
     */
    private val unsent = mutableListOf<ByteArray>()
    /**
     * Identifies the current stream within the session, so a replaced stream's events are dropped.
     */
    private var attempt = 0
    /**
     * Whether this dictation has had a live stream, so losing one, or failing to reopen it, is a
     * mid-dictation drop worth reconnecting rather than a failure to connect at all.
     */
    private var streamed = false
    /** Set while a dropped stream reopens, for the panel's hint. A session rollover shows none. */
    private var reconnecting = false
    private var reconnectsLeft = 0
    private val finalText = StringBuilder()
    private var interim = ""
    /** Audio heard after a resume while the paused stream finishes; see [Phase.Listening]. */
    private val heardAfterResume = mutableListOf<ByteArray>()
    /**
     * The [attempt] of the stream opened, with the microphone off, only for audio a resume heard.
     * Those words reach no other stream, so its failure fails the dictation.
     */
    private var heldAudioStream = 0
    /** This dictation's replacement step, once an Insert ran it; see [replaced]. */
    private var prepared: ReplacedTranscript? = null
    /**
     * The selection Insert refined found, which this dictation edits instead of inserting its
     * words, as the desktop does with a selection. Nothing goes in unless the edit succeeds. It
     * outlives the phases from the Insert on, through a failure and its retry.
     */
    private var selected: String? = null
    /** The provider streaming this dictation. */
    var sourceProvider = providerOrder.first().speech
        private set

    /** Null in a password field, and once the words are out. */
    private var recording: Recording? = null
    /** The microphone or the speech service heard something, so there are words to lose. */
    private var heardSpeech = false
    /** No service has the dictation: it is only recorded, until the stop tries again. */
    private var onlyRecording = false
    /**
     * A stream ended still owing words, which only the recording has: the Insert sends it again
     * rather than put the rest in without them.
     */
    private var owesWords = false
    /** The Insert tapped, once one was; it holds through a failure and its retry. */
    private var tapped: Insert? = null
    /** The person inserts what was heard, though the recording holds more. */
    private var wordsMissing = false
    /** How long the microphone has sent nothing that counts as sound. */
    private var silentMillis = 0L
    private var microphoneCutOut = false
    /** All the audio this dictation heard, retries included, pauses not. */
    private var heardBytes = 0L
    /** The cleanup providers this dictation called, retries included, each once. */
    private val cleanupsCalled = linkedSetOf<CleanupProvider>()
    @Volatile private var session = 0

    @Synchronized
    fun start(provider: SpeechProvider) {
        heardBytes = 0
        cleanupsCalled.clear()
        heardSpeech = false
        startSession(provider, "")
    }

    private fun startSession(provider: SpeechProvider, priorTranscript: String) {
        cancelSession()
        val current = ++session
        finalText.clear()
        finalText.append(priorTranscript)
        interim = ""
        prepared = null
        selected = null
        tapped = null
        wordsMissing = false
        onlyRecording = false
        owesWords = false
        microphoneCutOut = false
        recording = record()
        sourceProvider = provider
        streamed = false
        reconnecting = false
        reconnectsLeft = RECONNECT_BACKOFF_MS.size
        phase = Phase.Listening(Mic.On)
        pauseMedia()
        // Listening from the tap: the microphone starts now and the clients hold audio until their
        // socket is up, so words spoken while it connects are sent, not lost.
        publish(listening(0f))
        executor.execute { captureAudio(current) }
        openStream(current)
    }

    private fun openStream(current: Int, delayMillis: Long = 0) {
        val opening = ++attempt
        val provider = sourceProvider
        executor.execute {
            if (delayMillis > 0) pause(delayMillis)
            if (synchronized(this) { listeningTo(current, opening) == null }) return@execute
            try {
                val opened = connect(provider) { event -> onSpeech(current, opening, event) }
                synchronized(this) {
                    val now = listeningTo(current, opening)
                    if (now != null) {
                        client = opened
                        // One at a time: a client can fail as it is sent audio, replacing itself or
                        // ending the dictation, and what is left is not its to send.
                        while (client === opened && unsent.isNotEmpty()) {
                            opened.sendAudio(unsent.removeAt(0))
                        }
                        // Paused while it connected, or opened only for what a resume heard: it
                        // ends as it opens, whether or not the microphone is back on.
                        if (client === opened && (now.mic != Mic.On || now.finishingPause))
                            opened.stop()
                    } else opened.cancel()
                }
            } catch (e: CannotListen) {
                fail(current, e.reason, e.message.orEmpty())
            } catch (e: Exception) {
                synchronized(this) {
                    val now = listeningTo(current, opening) ?: return@synchronized
                    val kind = failureKind(e)
                    // A stream opened while a pause finishes, after this dictation has streamed:
                    // a blip ends it like a paused stream that failed, and the words stay.
                    if (now.finishingPause && streamed && !kind.needsSignIn)
                        pausedStreamEnded(current, now.mic, openFailure = kind)
                    else
                        streamFailed(
                            current,
                            now.mic,
                            retryable = !kind.needsSignIn,
                            kind,
                            "Could not connect to the speech provider",
                        )
                }
            }
        }
    }

    /** The listening phase while [opening] is still the stream this dictation waits on. */
    private fun listeningTo(current: Int, opening: Int): Phase.Listening? =
        (phase as? Phase.Listening)?.takeIf { current == session && opening == attempt }

    /** The listening an Insert can still stop: running or paused, not stopped already. */
    private val stoppable: Phase.Listening?
        get() = (phase as? Phase.Listening)?.takeIf { it.mic !is Mic.Stopped }

    /** Whether the microphone is on: listening, neither paused nor stopped for an Insert. */
    private val micOn: Boolean
        get() = (phase as? Phase.Listening)?.mic == Mic.On

    /**
     * Ends the listening, running or paused, for an Insert that [cleanup], if any, tidies; false
     * when there was none to end.
     */
    private fun stop(cleanup: CleanupProvider?): Boolean {
        val now = stoppable ?: return false
        bindField()
        tapped = Insert(cleanup)
        if (onlyRecording) {
            stopCapture()
            resumeMedia()
            transcribeRecording(transcript())
            return true
        }
        phase = now.copy(mic = Mic.Stopped(cleanup))
        if (now.mic == Mic.Paused) {
            resumeMedia()
            // An Insert while paused takes what was heard once the paused stream has ended, and
            // once words a resume heard, left when no stream for them could open, reach one.
            when {
                now.finishingPause -> publish(listening(0f))
                unsent.isNotEmpty() -> {
                    phase = Phase.Listening(Mic.Stopped(cleanup), finishingPause = true)
                    sendHeldAudio(session)
                }
                else -> insertBest(cleanup)
            }
            return true
        }
        stopCapture()
        resumeMedia()
        // Shown before the stream is told, as a stream can end, and the dictation move on, inside
        // its stop.
        publish(listening(0f))
        // A stream finishing a pause was already told; its end opens the one for what came after.
        if (!now.finishingPause) client?.stop()
        return true
    }

    /**
     * Turns the microphone off and lets the stream finish the words already spoken; they stay in
     * the transcript. Resume carries on in a new stream.
     */
    @Synchronized
    fun pause() {
        val now = phase as? Phase.Listening ?: return
        if (now.mic != Mic.On) return
        // A stream still connecting is stopped as it opens, and ends like any other. Paused again
        // before the last pause's stream ended, that stream is still finishing.
        phase = Phase.Listening(Mic.Paused, finishingPause = !onlyRecording)
        microphoneCutOut = false
        stopCapture()
        if (!now.finishingPause) client?.stop()
        publish(listening(0f))
    }

    @Synchronized
    fun resume() {
        val now = phase as? Phase.Listening ?: return
        if (now.mic != Mic.Paused) return
        phase = now.copy(mic = Mic.On)
        val current = session
        silentMillis = 0
        publish(listening(0f))
        executor.execute { captureAudio(current) }
        if (!now.finishingPause && !onlyRecording) reopen(current)
    }

    /**
     * Stops the dictation. What was said so far is saved, with [problem] as the reason it has no
     * words; a dictation that failed already is, with its own.
     */
    @Synchronized
    fun cancel(problem: String? = null) {
        val underWay = phase != Phase.Idle && phase !is Phase.Failed
        ++session
        cancelSession()
        resumeMedia()
        if (!underWay) return
        if (heardSpeech) recording?.save(problem) else recording?.drop()
    }

    /** The dictation goes into a password field after all: nothing of it stays recorded. */
    @Synchronized
    fun forgetRecording() {
        recording?.erase()
        recording = null
    }

    /**
     * Inserts what was heard once the stream has finished it. True when this stopped the listening,
     * the moment the desktop plays its stop sound; a repeated tap or a failure's Insert stops
     * nothing.
     */
    @Synchronized
    fun insert(): Boolean {
        when (val now = phase) {
            is Phase.Listening -> return stop(null)
            // During the cleanup, Insert stops it and takes the words as heard, as the desktop's
            // Cancel refinement does. Not during the batch pass, and an edit's words are
            // instructions, so it takes nothing there.
            is Phase.Refining -> {
                val cleanup = now.cleanup ?: return false
                if (selected != null) return false
                bindField()
                cancelSession()
                // The stopped cleanup was still called, as the desktop's record counts it.
                cleanupsCalled += cleanup
                commitHeard(now.transcript)
            }
            is Phase.Failed -> {
                if (selected != null) return false
                bindField()
                val retry = now.retry
                if (retry == Retry.Transcribe) wordsMissing = true
                if (retry is Retry.Commit) commitTranscript(retry.text, now.transcript)
                else commitHeard(now.transcript)
            }
            is Phase.Transcribing,
            Phase.Idle -> {}
        }
        return false
    }

    /** [insert] with [cleanup], if any, tidying the text first. */
    @Synchronized
    fun insertRefined(cleanup: CleanupProvider?): Boolean {
        if (stoppable == null) return false
        if (cleanup != null) selected = selection()
        return stop(cleanup)
    }

    /**
     * Repeats what failed. Words the speech service still owes go in once it has them, as the
     * Insert tapped before the failure would have; [cleanup] is what the panel's main one uses, for
     * a dictation that failed before any was. True when this starts listening again, the moment the
     * desktop plays its start sound; nothing else listens.
     */
    @Synchronized
    fun retry(cleanup: CleanupProvider? = null): Boolean {
        val failed = phase as? Phase.Failed ?: return false
        bindField()
        when (val retry = failed.retry) {
            is Retry.Commit -> commitTranscript(retry.text, failed.transcript)
            is Retry.Refine -> refineTranscript(retry.cleanup, failed.transcript)
            Retry.Transcribe -> {
                if (tapped == null) {
                    tapped = Insert(cleanup)
                    if (cleanup != null) selected = selection()
                }
                transcribeRecording(failed.transcript)
            }
            Retry.Restart -> {
                startSession(sourceProvider, failed.transcript)
                return true
            }
        }
        return false
    }

    /**
     * Hears the microphone until it is off. One that cuts out is opened again, once the system has
     * noticed it went, a few times in a row; one that never worked fails the dictation at once.
     */
    private fun captureAudio(current: Int) {
        var restarts = 0
        while (true) {
            try {
                capture({ current == session && micOn }) { audio, level ->
                    if (hear(current, audio, level, reopened = restarts > 0)) restarts = 0
                }
                return
            } catch (_: SecurityException) {
                val detail = "Grant microphone permission in Speecher"
                fail(current, FailureReason.MicrophoneDenied, detail)
                return
            } catch (_: Exception) {
                val over = synchronized(this) { current != session || !micOn }
                if (over) return
                if (heardBytes == 0L || restarts++ == MOST_MICROPHONE_RESTARTS) {
                    fail(current, FailureReason.MicrophoneUnavailable, "Microphone unavailable")
                    return
                }
                pause(MICROPHONE_RESTART_MS)
            }
        }
    }

    /** Takes in what the microphone heard; false once it is off. */
    @Synchronized
    private fun hear(current: Int, audio: ByteArray, level: Float, reopened: Boolean): Boolean {
        val now = phase
        if (current != session || now !is Phase.Listening || now.mic != Mic.On) return false
        recording?.hear(audio)
        if (now.finishingPause) heardAfterResume.add(audio)
        else if (!onlyRecording) client?.sendAudio(audio) ?: unsent.add(audio)
        heardBytes += audio.size
        if (reopened) microphoneCutOut = true
        // Once it has heard some, only silence no room has, as a muted microphone sends, counts:
        // the person may be thinking.
        val sound = if (heardSpeech) audio.any { it != 0.toByte() } else level >= SPEECH_LEVEL
        if (sound) heardSpeech = true
        silentMillis = if (sound) 0 else silentMillis + audio.size / PCM_BYTES_PER_MILLI
        // The client can fail as it is sent audio, which can end the listening.
        if (micOn) publish(listening(level))
        return true
    }

    /**
     * Cleans up [raw] with each replacement's text held in a placeholder the model must keep, as on
     * the desktop. Words that are all spoken phrases need no model, and an answer that garbles or
     * invents a placeholder goes in as heard, with the replacements.
     */
    private fun refineTranscript(provider: CleanupProvider, raw: String) {
        val replaced = replaced(raw)
        val edited = selected
        if (edited == null && replaced.skipsRefinement) {
            commitTranscript(replaced.text, raw)
            return
        }
        val current = session
        val cancellation = Cancellation()
        phase = Phase.Refining(cancellation, provider, raw)
        publish(DictationState.Refining(raw, editsSelection = edited != null))
        executor.execute {
            try {
                // An edit streams the whole revised selection, so like the desktop it shows none.
                val text =
                    if (edited != null)
                        editSelection(provider, edited, replaced.refinementInput, cancellation)
                    else
                        refine(provider, replaced.refinementInput, cancellation) { refined ->
                            synchronized(this) {
                                if (isRunning(cancellation))
                                    publish(DictationState.Refining(raw, replaced.preview(refined)))
                            }
                        }
                synchronized(this) {
                    // A cleanup cancelled as it finished, by Insert or a failure, never goes in.
                    if (!isRunning(cancellation)) return@execute
                    // Null when the profile does no cleanup, so no provider was called.
                    if (text != null) cleanupsCalled += provider
                    if (edited == null)
                        commitTranscript(text?.let(replaced::restore) ?: replaced.text, raw)
                    else if (text == null)
                        fail(current, FailureReason.SelectionNeedsCleanup, "No cleanup", raw)
                    else
                        replaced.restoreEdit(text, edited)?.let { commitTranscript(it, raw) }
                            ?: fail(
                                current,
                                FailureReason.Cleanup(provider, ProviderFailureKind.InvalidResult),
                                "The refinement model returned an unusable selection edit",
                                raw,
                            )
                }
            } catch (e: Exception) {
                synchronized(this) {
                    // Called and failed, it still counts as one this dictation used.
                    if (current == session) cleanupsCalled += provider
                    if (isRunning(cancellation))
                        fail(
                            current,
                            FailureReason.Cleanup(provider, failureKind(e)),
                            "Could not refine the transcript",
                            raw,
                        )
                }
            }
        }
    }

    /** Whether [request] is still the one this dictation waits on. */
    private fun isRunning(request: Cancellation) = running === request

    /** The batch pass, cleanup or repeated transcription this dictation waits on. */
    private val running: Cancellation?
        get() =
            when (val now = phase) {
                is Phase.Refining -> now.request
                is Phase.Transcribing -> now.request
                else -> null
            }

    /**
     * Has the speech service transcribe the whole recording again, then goes on as the Insert
     * [tapped] does. [heard] is what the panel keeps, should that fail.
     */
    private fun transcribeRecording(heard: String) {
        val source = recording ?: return
        cancelSession()
        source.close()
        val current = session
        val cancellation = Cancellation()
        phase = Phase.Transcribing(cancellation, heard)
        onlyRecording = false
        owesWords = false
        publish(listening(0f))
        executor.execute {
            val result = runCatching {
                transcribeAgain(sourceProvider, source, cancellation).also {
                    if (it.isBlank() && heardSpeech) throw noWords()
                }
            }
            synchronized(this) {
                if (!isRunning(cancellation)) return@execute
                result
                    .onSuccess { text ->
                        finalText.clear()
                        finalText.append(text)
                        interim = ""
                        insertBest(tapped?.cleanup)
                    }
                    .onFailure { error ->
                        val reason =
                            (error as? CannotListen)?.reason
                                ?: FailureReason.Speech(sourceProvider, failureKind(error))
                        fail(current, reason, error.message.orEmpty(), heard)
                    }
            }
        }
    }

    @Synchronized
    private fun onSpeech(current: Int, opening: Int, event: SpeechEvent) {
        val now = listeningTo(current, opening) ?: return
        when (event) {
            SpeechEvent.Connected -> {
                streamed = true
                if (reconnecting) {
                    reconnecting = false
                    publishListening()
                }
            }
            is SpeechEvent.Partial -> {
                heardSpeech = heardSpeech || event.text.isNotBlank()
                interim = event.text
                publishListening()
            }
            is SpeechEvent.Final -> {
                heardSpeech = heardSpeech || event.text.isNotBlank()
                if (finalText.isNotEmpty()) finalText.append(' ')
                finalText.append(event.text)
                interim = ""
                publishListening()
            }
            SpeechEvent.Completed ->
                when {
                    now.finishingPause -> pausedStreamEnded(current, now.mic)
                    now.mic is Mic.Stopped -> insertBest(now.mic.cleanup)
                    // Still recording, so the provider ended the session itself, as ChatGPT does at
                    // its session limit. That is not an error: carry on in a new session.
                    now.mic == Mic.On -> reopen(current)
                    else -> publish(listening(0f))
                }
            is SpeechEvent.Failed -> {
                val detail = event.detail.ifEmpty { "Speech connection failed" }
                when {
                    // A failed upload loses every word it carried, so going on would hide that.
                    sourceProvider.transcribesAfterStop ||
                        opening == heldAudioStream &&
                            (now.mic is Mic.Stopped ||
                                recording == null ||
                                event.kind.needsSignIn) ->
                        fail(current, FailureReason.Speech(sourceProvider, event.kind), detail)
                    // A paused stream that fails to finish, closed during a long pause, has still
                    // ended.
                    now.finishingPause -> {
                        owesWords = true
                        pausedStreamEnded(current, now.mic)
                    }
                    else -> streamFailed(current, now.mic, event.retryable, event.kind, detail)
                }
            }
        }
    }

    /**
     * A stream failed, or could not open. A retryable loss mid-dictation reconnects while the
     * budget lasts, as on the desktop. After that the person can keep talking, as it is all
     * recorded, and a pending Insert sends the recording once more. What signing in would fix fails
     * at once. Without a recording, a pending Insert takes what a live stream heard and anything
     * else fails.
     */
    private fun streamFailed(
        current: Int,
        mic: Mic,
        retryable: Boolean,
        kind: ProviderFailureKind,
        detail: String,
    ) {
        val recorded = recording != null && !kind.needsSignIn
        if (mic is Mic.Stopped && recorded && retryable) transcribeRecording(transcript())
        else if (
            mic is Mic.Stopped &&
                recording == null &&
                !sourceProvider.transcribesAfterStop &&
                !kind.needsSignIn &&
                transcript().isNotBlank()
        )
            insertBest(mic.cleanup)
        else if (retryable && streamed && mic == Mic.On && reconnectsLeft > 0) {
            val backoff = RECONNECT_BACKOFF_MS[RECONNECT_BACKOFF_MS.size - reconnectsLeft]
            reconnectsLeft--
            reconnecting = true
            owesWords = true
            reopen(current, backoff)
        } else if (recorded && mic !is Mic.Stopped) recordOnly()
        else fail(current, FailureReason.Speech(sourceProvider, kind), detail)
    }

    /** Goes on without a speech service, for the stop to send it the recording. */
    private fun recordOnly() {
        endStream()
        phase = Phase.Listening((phase as Phase.Listening).mic)
        unsent.clear()
        heardAfterResume.clear()
        reconnecting = false
        onlyRecording = true
        publishListening()
    }

    /** Lets go of the stream, with the words in progress committed: it will never finalise them. */
    private fun endStream() {
        if (interim.isNotEmpty()) {
            owesWords = true
            if (finalText.isNotEmpty()) finalText.append(' ')
            finalText.append(interim)
            interim = ""
        }
        client?.cancel()
        client = null
    }

    /**
     * Replaces the ended stream with a new one after [delayMillis]. The microphone keeps running
     * into [unsent] meanwhile.
     */
    private fun reopen(current: Int, delayMillis: Long = 0) {
        endStream()
        publishListening()
        openStream(current, delayMillis)
    }

    /**
     * The paused stream ended. What was heard after a resume goes to the next stream: one that
     * keeps listening, or, with the microphone off again, one that ends as it opens and is waited
     * on like the paused one. Only then does an Insert go ahead. A stream that could not open, as
     * [openFailure] says, leaves that audio in [unsent] for the next resume or Insert rather than
     * retrying while paused; with an Insert waiting, the dictation fails instead of putting the
     * words in without it.
     */
    private fun pausedStreamEnded(
        current: Int,
        mic: Mic,
        openFailure: ProviderFailureKind? = null,
    ) {
        client = null
        unsent.addAll(heardAfterResume)
        heardAfterResume.clear()
        if (openFailure == null && mic != Mic.On && unsent.isNotEmpty()) {
            sendHeldAudio(current)
            return
        }
        if (openFailure != null && mic is Mic.Stopped && unsent.isNotEmpty()) {
            fail(
                current,
                FailureReason.Speech(sourceProvider, openFailure),
                "Could not connect to the speech provider",
            )
            return
        }
        phase = Phase.Listening(mic)
        when (mic) {
            is Mic.Stopped -> insertBest(mic.cleanup)
            Mic.On -> reopen(current)
            Mic.Paused -> publishListening()
        }
    }

    /** Opens a stream for the audio in [unsent], which ends as it opens; see [heldAudioStream]. */
    private fun sendHeldAudio(current: Int) {
        reopen(current)
        heldAudioStream = attempt
    }

    /**
     * Both Insert buttons: ChatGPT re-transcribes the whole recording for accuracy when the extra
     * pass is on, then [cleanup], if any, tidies the text. A failed or truncated batch pass falls
     * back to the streamed transcript, and a recording too long for it skips the pass.
     */
    private fun insertBest(cleanup: CleanupProvider?) {
        val streamed = transcript()
        if (owesWords && recording != null) {
            transcribeRecording(streamed)
            return
        }
        recording?.close()
        // Nothing heard, as a server that transcribes after the stop can answer, is not cleaned up;
        // where the microphone did hear something, the service owes its words.
        fun finish(text: String) =
            if (text.isBlank() && heardSpeech && recording != null)
                noWords().let {
                    fail(session, FailureReason.Speech(sourceProvider, it.kind), it.message!!)
                }
            else if (cleanup != null && text.isNotBlank()) refineTranscript(cleanup, text)
            else commitHeard(text)
        val audio = recording?.takeIf { it.bytes in 1..MAX_RETRANSCRIBE_BYTES }
        if (transcribe == null || !sourceProvider.hasBatchTranscription || audio == null) {
            finish(streamed)
            return
        }
        val cancellation = Cancellation()
        phase = Phase.Refining(cancellation, cleanup = null, streamed)
        publish(DictationState.Refining(streamed, transcribingAgain = true))
        executor.execute {
            val batch =
                try {
                    transcribe(audio.audio().use { it.readBytes() }, cancellation)
                } catch (_: Exception) {
                    null
                }
            synchronized(this) {
                if (isRunning(cancellation)) finish(preferredTranscript(batch, streamed))
            }
        }
    }

    /**
     * Fails the dictation, unless it ended or failed already: the microphone and the connection
     * start together and can both fail, and the first failure is the one shown. What was heard is
     * saved. Retry repeats a failed cleanup, and otherwise sends the recording again, or, with
     * nothing recorded, listens again.
     */
    @Synchronized
    private fun fail(
        current: Int,
        reason: FailureReason,
        detail: String,
        raw: String? = null,
    ) {
        val now = phase
        if (current != session || now == Phase.Idle || now is Phase.Failed) return
        val cleanup = (now as? Phase.Refining)?.cleanup
        // The transcript is read here, under the lock: a default argument would read it before
        // the lock is taken, while the speech thread may be appending to it.
        showFailure(
            reason,
            detail,
            raw ?: transcript(),
            cleanup?.let(Retry::Refine)
                ?: if ((recording?.bytes ?: 0) > 0) Retry.Transcribe else Retry.Restart,
        )
    }

    /** The field did not take [text]. This replaces any failure, with a retry that commits it. */
    private fun failCommit(reason: FailureReason, detail: String, text: String, heard: String) =
        showFailure(reason, detail, heard, Retry.Commit(text))

    private fun showFailure(reason: FailureReason, detail: String, raw: String, retry: Retry) {
        cancelSession()
        resumeMedia()
        phase = Phase.Failed(retry, raw)
        val recording = recording?.takeIf { it.bytes > 0 }
        if (retry is Retry.Commit) onRefused(inserted(retry.text, raw), reason)
        else recording?.save(reason.problem, reason.tooLongFor)
        publish(
            DictationState.Failed(
                reason,
                detail,
                (retry as? Retry.Commit)?.text ?: raw,
                editsSelection = selected != null,
                savedMillis =
                    recording?.takeIf { it.isSafe }?.let { it.bytes / PCM_BYTES_PER_MILLI },
            ),
        )
    }

    /** Commits words as heard, each spoken phrase replaced by its text. */
    private fun commitHeard(raw: String) = commitTranscript(replaced(raw).text, raw)

    /**
     * The replacement step for [raw], run once per dictation: a retried cleanup and the Insert
     * after a failed one reuse it, so they insert the same {date} and {time}, as the desktop's
     * single snapshot does. Only the first Insert's words reach here before a new session clears
     * it.
     */
    private fun replaced(raw: String): ReplacedTranscript =
        prepared ?: replaceSpoken(raw, replacements()).also { prepared = it }

    /** Commits [text], made of the words [heard]. */
    private fun commitTranscript(text: String, heard: String) {
        // commitText replaces whatever is selected now, so an edit goes in only over the text it
        // revised.
        val edited = selected
        if (edited != null && selection() != edited) {
            failCommit(FailureReason.SelectionChanged, "The selection changed", text, heard)
            return
        }
        // Nothing heard leaves the field as it was: committing no text would delete a selection.
        if (text.isBlank() || commit(text)) {
            phase = Phase.Idle
            if (text.isBlank()) recording?.drop()
            onCommitted(inserted(text, heard))
            recording = null
        } else failCommit(FailureReason.Commit, "Could not insert text", text, heard)
    }

    private fun inserted(text: String, heard: String) =
        Inserted(
            text,
            heardBytes / PCM_BYTES_PER_MILLI,
            sourceProvider,
            cleanupsCalled.toList(),
            if (selected != null) prepared?.text ?: text else text,
            heard,
            edit = selected != null,
            wordsMissing,
        )

    private fun publishListening() =
        publish(listening((state as? DictationState.Listening)?.level ?: 0f))

    /** The current preview split into its committed and interim parts for the panel to render. */
    private fun listening(level: Float): DictationState.Listening {
        val now = phase
        if (now is Phase.Transcribing)
            return DictationState.Listening(now.transcript, stopping = true)
        val mic = (now as? Phase.Listening)?.mic
        return DictationState.Listening(
            finalText.toString(),
            interim,
            level,
            reconnecting,
            paused = mic == Mic.Paused,
            stopping = mic is Mic.Stopped,
            textAfterStop = sourceProvider.transcribesAfterStop || onlyRecording,
            notice =
                when {
                    mic != Mic.On -> null
                    silentMillis >= NOT_HEARING_MS -> ListeningNotice.NotHearing
                    onlyRecording -> ListeningNotice.OnlyRecording
                    microphoneCutOut -> ListeningNotice.MicrophoneCutOut
                    else -> null
                },
        )
    }

    private fun transcript(): String =
        if (finalText.isEmpty()) interim
        else if (interim.isEmpty()) finalText.toString() else "$finalText $interim"

    private fun publish(next: DictationState) {
        state = next
        onState(next)
    }

    /** Stops everything the dictation runs and leaves it idle, for the caller to move on from. */
    private fun cancelSession() {
        val request = running
        phase = Phase.Idle
        stopCapture()
        client?.cancel()
        client = null
        request?.cancel()
        unsent.clear()
        heardAfterResume.clear()
        silentMillis = 0
    }

    override fun close() = cancel()
}

/**
 * The wait before each reconnect after a dropped stream, so a Wi-Fi to mobile handoff can settle.
 * Its length is the desktop's budget of reconnects per dictation; session rollovers cost none.
 */
private val RECONNECT_BACKOFF_MS = longArrayOf(1_000, 3_000)

/**
 * The [DictationState.Listening.level] that counts as speech: about -46 dBFS held, or one louder
 * sound. The desktop's 0.02 is of another scale.
 */
private const val SPEECH_LEVEL = 0.1f

/** How long the microphone may go without sound before the person is told, the desktop's. */
private const val NOT_HEARING_MS = 4_000L

/** When and how often in a row a microphone that cut out is opened again, the desktop's. */
private const val MICROPHONE_RESTART_MS = 500L
private const val MOST_MICROPHONE_RESTARTS = 3

/**
 * 80 s of audio. The batch endpoint transcribes only the first ~86 s of a recording and returns
 * that prefix as a success (docs/research/0004), so a longer dictation keeps its streamed
 * transcript rather than lose its tail; 80 s keeps a margin under the observed cutoff.
 */
const val MAX_RETRANSCRIBE_BYTES = 80_000 * PCM_BYTES_PER_MILLI

/**
 * The speech stream can't open, as [reason] says: the provider can't listen for the saved spoken
 * language, or Android keeps Speecher from reaching the server. Retrying would not change that.
 */
class CannotListen(val reason: FailureReason) : Exception("$reason")

/** The speech service answered with nothing, though there was something to hear. */
internal fun noWords() =
    ProviderFailure(ProviderFailureKind.InvalidResult, "No words for what was heard")
