package app.speecher.android.dictation

import app.speecher.android.provider.CleanupProvider
import app.speecher.android.provider.SpeechProvider
import app.speecher.android.provider.cleanup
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

    /** The microphone and the [streams] are the person's, until an Insert has their last words. */
    data class Listening(val streams: SpeechStreams) : Phase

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
     * The speech service has the whole recording again, as [request], as none had it at the end.
     * [transcript] is what was heard before.
     */
    data class Transcribing(val request: Cancellation, val transcript: String) : Phase

    /** [transcript] is what was heard before the failure, which Insert and Retry carry on from. */
    data class Failed(val retry: Retry, val transcript: String) : Phase
}

/** What Retry repeats after a failure. */
private sealed interface Retry {
    /** Commits [text] again: the field turned it down, or the selection it edits changed. */
    data class Commit(val text: String) : Retry

    /** Runs [cleanup] again on the words as heard. */
    data class Refine(val cleanup: CleanupProvider) : Retry

    /** Sends the recording to the speech service again, then does what [Insert] was tapped. */
    data object Transcribe : Retry

    /** Listens again: nothing was recorded. */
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
    private val transcribeAgain: (SpeechProvider, Recording, Cancellation) -> String,
    /** The recording of a dictation that starts. */
    private val record: () -> Recording,
    /** Puts non-blank text into the field; false when it could not. */
    private val commit: (String) -> Boolean,
    /**
     * Binds the words to the field focused now, the only one [commit] may put them into. Called by
     * each tap that acts: an Insert that stops the listening or commits, and a Retry.
     */
    private val bindField: () -> Unit,
    private val executor: Executor,
    private val onState: (DictationState) -> Unit,
    /** Waits on the executor thread, before a reconnect and between chunks of older audio. */
    private val pause: (Long) -> Unit = Thread::sleep,
    /** The time in nanoseconds, from any start. */
    private val clock: () -> Long = System::nanoTime,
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
    /**
     * The field turned the words down; true when History takes them, unless it says later that it
     * couldn't. They may still go in later, for [onCommitted] to hear.
     */
    private val onRefused: (Inserted, onLost: () -> Unit) -> Boolean = { _, _ -> false },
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

    /** Null once the words are out. */
    private var recording: Recording? = null
    /** The microphone or the speech service heard something, so there are words to lose. */
    private var heardSpeech = false
    /** The Insert tapped, once one was; it holds through a failure and its retry. */
    private var tapped: Insert? = null
    /** The words may not be all of what was said, until a service has answered all of it. */
    private var wordsMissing = true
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
        startSession(provider)
    }

    private fun startSession(provider: SpeechProvider) {
        cancelSession()
        val current = ++session
        prepared = null
        selected = null
        tapped = null
        wordsMissing = true
        microphoneCutOut = false
        val recording = record()
        this.recording = recording
        sourceProvider = provider
        phase =
            Phase.Listening(
                SpeechStreams(
                    provider,
                    { events -> connect(provider, events) },
                    recording,
                    lock = this,
                    executor,
                    pause,
                    clock,
                    onChange = {
                        if (streams?.transcript.orEmpty().isNotBlank()) heardSpeech = true
                        publishListening()
                    },
                    ::streamsEnded,
                ),
            )
        pauseMedia()
        // Listening from the tap: the microphone starts now and the clients hold audio until their
        // socket is up, so words spoken while it connects are sent, not lost.
        publish(listening(0f))
        executor.execute { captureAudio(current) }
        streams?.open()
    }

    private val streams: SpeechStreams?
        get() = (phase as? Phase.Listening)?.streams

    /** The listening an Insert can still stop: running or paused, not stopped already. */
    private val stoppable: SpeechStreams?
        get() = streams?.takeIf { it.mic != Mic.Stopped }

    private val micOn: Boolean
        get() = streams?.mic == Mic.On

    /**
     * Ends the listening, running or paused, for an Insert that [cleanup], if any, tidies; false
     * when there was none to end.
     */
    private fun stop(cleanup: CleanupProvider?): Boolean {
        val streams = stoppable ?: return false
        bindField()
        tapped = Insert(cleanup)
        // What is said into a field the person moves to from here on isn't in it.
        recording?.settle()
        stopCapture()
        resumeMedia()
        streams.finish()
        return true
    }

    /**
     * Turns the microphone off and lets the stream finish the words already spoken; they stay in
     * the transcript. Resume carries on in a new stream.
     */
    @Synchronized
    fun pause() {
        val streams = streams?.takeIf { micOn } ?: return
        microphoneCutOut = false
        recording?.settle()
        stopCapture()
        streams.pause()
    }

    @Synchronized
    fun resume() {
        val streams = streams?.takeIf { it.mic == Mic.Paused } ?: return
        val current = session
        silentMillis = 0
        streams.resume()
        executor.execute { captureAudio(current) }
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
        if (underWay) {
            if (heardSpeech) recording?.save(problem) else recording?.drop()
        }
        letGoOfRecording()
    }

    /**
     * Inserts what was heard once the stream has finished it, or, while the service hears some of
     * it again, what there is. True when this stopped the listening, the moment the desktop plays
     * its stop sound; a repeated tap or a failure's Insert stops nothing.
     */
    @Synchronized
    fun insert(): Boolean {
        when (val now = phase) {
            is Phase.Listening -> {
                if (stop(null)) return true
                if (now.streams.hearsAgain) insertHeard(now.streams.transcript)
            }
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
                if (retry is Retry.Commit) commitTranscript(retry.text, now.transcript)
                else commitHeard(now.transcript)
            }
            is Phase.Transcribing -> insertHeard(now.transcript)
            Phase.Idle -> {}
        }
        return false
    }

    /**
     * Takes the words [heard] while the service hears the rest again, without waiting for it. Not
     * for an edit, whose instructions they are, nor when there are none.
     */
    private fun insertHeard(heard: String) {
        if (selected != null || heard.isBlank()) return
        bindField()
        cancelSession()
        commitHeard(heard)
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
                startSession(sourceProvider)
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
                    microphoneGone(current)
                    return
                }
                pause(MICROPHONE_RESTART_MS)
            }
        }
    }

    /**
     * The microphone is gone for good. What it heard is finished before that shows, as an Insert
     * would, but nothing goes in without a tap.
     */
    @Synchronized
    private fun microphoneGone(current: Int) {
        val streams = streams
        if (current == session && micOn && heardSpeech && streams != null) {
            recording?.settle()
            stopCapture()
            resumeMedia()
            streams.finish()
        } else fail(current, FailureReason.MicrophoneUnavailable, "Microphone unavailable")
    }

    /** Takes in what the microphone heard; false once it is off. */
    @Synchronized
    private fun hear(current: Int, audio: ByteArray, level: Float, reopened: Boolean): Boolean {
        val streams = streams
        if (current != session || streams == null || !micOn) return false
        recording?.hear(audio)
        heardBytes += audio.size
        if (reopened) microphoneCutOut = true
        // Once it has heard some, only silence no room has, as a muted microphone sends, counts:
        // the person may be thinking.
        val sound = if (heardSpeech) audio.any { it != 0.toByte() } else level >= SPEECH_LEVEL
        if (sound) heardSpeech = true
        silentMillis = if (sound) 0 else silentMillis + audio.size / PCM_BYTES_PER_MILLI
        streams.hear()
        publish(listening(level))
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
        publishListening()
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
                        wordsMissing = false
                        insertBest(text)
                    }
                    .onFailure { error -> couldNotHear(error, heard) }
            }
        }
    }

    /** The streams are done with the words, for the Insert [tapped] or a microphone that went. */
    private fun streamsEnded(end: StreamsEnd) {
        val heard = streams?.transcript.orEmpty()
        wordsMissing = end != StreamsEnd.Complete(wordsMissing = false)
        when {
            tapped == null -> {
                val gone = FailureReason.MicrophoneUnavailable
                fail(session, gone, "Microphone unavailable", heard)
            }
            !wordsMissing -> insertBest(heard)
            end is StreamsEnd.Complete -> couldNotHear(noWords(), heard)
            end is StreamsEnd.Failed -> couldNotHear(end.reason, end.detail, heard)
            else -> transcribeRecording(heard)
        }
    }

    /**
     * No service heard the dictation to its end, because of [reason]. The words [heard] go in as
     * the Insert [tapped] says, with the recording left to History, as on the desktop. The
     * dictation fails with none, with only some of the instructions for an edit, or where the
     * recording can't be saved whole, as in a password field: the panel then says so.
     */
    private fun couldNotHear(reason: FailureReason, detail: String, heard: String) {
        recording?.save(reason.problem, reason.tooLongFor)
        val lost = recording?.run { bytes > 0 && !isSafe } == true
        if (heard.isBlank() || selected != null || lost) return fail(session, reason, detail, heard)
        insertBest(heard)
    }

    private fun couldNotHear(error: Throwable, heard: String) {
        val reason =
            (error as? CannotListen)?.reason
                ?: FailureReason.Speech(sourceProvider, failureKind(error))
        couldNotHear(reason, error.message.orEmpty(), heard)
    }

    /**
     * Both Insert buttons: ChatGPT re-transcribes the whole recording for accuracy when the extra
     * pass is on, then the cleanup [tapped], if any, tidies the text. A failed or truncated batch
     * pass falls back to [heard], the streamed transcript, and a recording too long for it skips
     * the pass.
     */
    private fun insertBest(heard: String) {
        val cleanup = tapped?.cleanup
        recording?.close()
        // Nothing heard, as a server that transcribes after the stop can answer, is not cleaned up;
        // where the microphone did hear something, the service owes its words.
        fun finish(text: String) =
            if (text.isBlank() && heardSpeech && recording != null)
                noWords().let {
                    fail(
                        session,
                        FailureReason.Speech(sourceProvider, it.kind),
                        it.message!!,
                        text,
                    )
                }
            else if (cleanup != null && text.isNotBlank()) refineTranscript(cleanup, text)
            else commitHeard(text)
        val again = recording?.let { secondPass(transcribe, sourceProvider, it.bytes, it::audio) }
        if (again == null) {
            finish(heard)
            return
        }
        val cancellation = Cancellation()
        phase = Phase.Refining(cancellation, cleanup = null, heard)
        publish(DictationState.Refining(heard, transcribingAgain = true))
        executor.execute {
            val text = again(heard, cancellation)
            synchronized(this) {
                if (isRunning(cancellation)) finish(text)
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
            raw ?: streams?.transcript.orEmpty(),
            cleanup?.let(Retry::Refine)
                ?: if ((recording?.bytes ?: 0) > 0) Retry.Transcribe else Retry.Restart,
        )
    }

    /** The field did not take [text]. This replaces any failure, with a retry that commits it. */
    private fun failCommit(reason: FailureReason, detail: String, text: String, heard: String) =
        showFailure(reason, detail, heard, Retry.Commit(text))

    private fun showFailure(
        reason: FailureReason,
        detail: String,
        raw: String,
        retry: Retry,
    ) {
        cancelSession()
        resumeMedia()
        val failed = Phase.Failed(retry, raw)
        phase = failed
        val recording = recording?.takeIf { it.bytes > 0 }
        val shown =
            DictationState.Failed(
                reason,
                detail,
                (retry as? Retry.Commit)?.text ?: raw,
                editsSelection = selected != null,
            )
        fun saveRecording() = recording?.save(reason.problem, reason.tooLongFor)
        val kept =
            retry is Retry.Commit &&
                onRefused(inserted(retry.text, raw)) {
                    synchronized(this) {
                        if (phase === failed) {
                            saveRecording()
                            publish(shown.copy(unsaved = true))
                        }
                    }
                }
        if (!kept) saveRecording()
        publish(
            shown.copy(
                savedMillis =
                    recording?.takeIf { it.isSafe }?.let { it.bytes / PCM_BYTES_PER_MILLI },
                unsaved = !kept && recording?.isSafe == false,
            ),
        )
    }

    private fun letGoOfRecording() {
        recording?.letGo()
        recording = null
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
            letGoOfRecording()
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
        publish(listening((state as? DictationState.Listening)?.level?.takeIf { micOn } ?: 0f))

    /** The current preview split into its committed and interim parts for the panel to render. */
    private fun listening(level: Float): DictationState.Listening {
        val now = phase
        if (now is Phase.Transcribing)
            return DictationState.Listening(
                now.transcript,
                stopping = true,
                hearsAgain = selected == null,
                notice = restUnsaved(now.transcript),
            )
        val streams = streams ?: return DictationState.Listening()
        return DictationState.Listening(
            streams.finished,
            streams.interim,
            level,
            streams.reconnecting,
            paused = streams.mic == Mic.Paused,
            stopping = streams.mic == Mic.Stopped,
            hearsAgain = streams.hearsAgain && selected == null,
            textAfterStop = sourceProvider.transcribesAfterStop || streams.unserved,
            notice =
                when {
                    streams.hearsAgain -> restUnsaved(streams.transcript)
                    !micOn -> null
                    silentMillis >= NOT_HEARING_MS -> ListeningNotice.NotHearing
                    streams.unserved ->
                        if (recording?.secret == true) ListeningNotice.OnlyHeard
                        else ListeningNotice.OnlyRecording
                    microphoneCutOut -> ListeningNotice.MicrophoneCutOut
                    else -> null
                },
        )
    }

    /**
     * What Insert would cost while the service hears audio again, with the words [heard] so far.
     */
    private fun restUnsaved(heard: String) =
        ListeningNotice.RestUnsaved.takeIf {
            selected == null && heard.isNotBlank() && recording?.isOnDisk == false
        }

    private fun publish(next: DictationState) {
        state = next
        onState(next)
    }

    /** Stops everything the dictation runs and leaves it idle, for the caller to move on from. */
    private fun cancelSession() {
        val streams = streams
        val request = running
        phase = Phase.Idle
        stopCapture()
        streams?.cancel()
        request?.cancel()
        silentMillis = 0
    }

    override fun close() = cancel()
}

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

/** The speech service answered with nothing, though there was something to hear. */
internal fun noWords() =
    ProviderFailure(ProviderFailureKind.InvalidResult, "No words for what was heard")
