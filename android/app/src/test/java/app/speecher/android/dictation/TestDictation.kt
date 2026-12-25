package app.speecher.android.dictation

import app.speecher.android.provider.CleanupProvider
import app.speecher.protocol.Cancellation
import app.speecher.protocol.Replacement
import app.speecher.protocol.SpeechClient
import app.speecher.protocol.SpeechEvent
import java.io.File
import java.io.IOException
import java.util.concurrent.Executor
import kotlin.io.path.createTempDirectory

/**
 * A [DictationEngine] whose microphone, speech streams and field a test drives by hand, recording
 * what the engine did to them. Every collaborator has a default, so a test passes only what it
 * varies: the cleanup, the batch pass, the selection edit, the replacements, how background work
 * runs (on the calling thread unless given an [executor]) and, for protocol tests, a real speech
 * client in place of the fake [FakeSpeechClient].
 */
internal class TestDictation(
    refine: (CleanupProvider, String, Cancellation, (String) -> Unit) -> String? = { _, raw, _, _ ->
        raw
    },
    transcribe: ((ByteArray, Cancellation) -> String)? = null,
    editSelection: (CleanupProvider, String, String, Cancellation) -> String? = { _, _, _, _ ->
        null
    },
    replacements: () -> List<Replacement> = { emptyList() },
    executor: Executor = Executor(Runnable::run),
    speechClient: (((SpeechEvent) -> Unit) -> SpeechClient)? = null,
    /** The fields the dictation has had: an ordinary one, unless a test says otherwise. */
    val secrecy: FieldSecrecy = FieldSecrecy(false).apply { sees(password = false) },
    /** Where the recording is written; a path that can't be written stands for a full disk. */
    val file: File = File(createTempDirectory().toFile(), "dictation.wav"),
    /** The speech service's answer to the whole recording, given its audio. */
    transcribeAgain: (ByteArray) -> String = { throw IOException("offline") },
    /** How many times the microphone hears 100 ms of speech, then cuts out. */
    private var cutsOut: Int = 0,
    /** Keeps the dictation in the real History, in place of [file]. */
    history: DictationKeeper? = null,
    onState: (DictationState) -> Unit = {},
) {
    /** Each fake stream the engine opened, in order. Empty when [speechClient] opens them. */
    val clients = mutableListOf<FakeSpeechClient>()
    /** Every text the engine tried to put into the field, whether or not the field took it. */
    val commits = mutableListOf<String>()
    val states = mutableListOf<DictationState>()
    val inserted = mutableListOf<Inserted>()
    /** The time, in seconds, which passes as a test says. */
    var seconds = 0L
    /** The reconnect backoffs the engine waited out, which take no time here. */
    val pauses = mutableListOf<Long>()
    /** "pause" and "resume", as the engine paused and resumed other apps' media. */
    val media = mutableListOf<String>()
    /** Whether the field takes a commit. */
    var fieldTakesText = true
    /** How many taps bound the words to the field focused then. */
    var fieldsBound = 0
    /** The field's selected text, read when Insert refined is tapped. */
    var selection: String? = null
    /** Thrown by every stream the engine opens while set. */
    var connectFailure: Exception? = null
    /** Thrown by the microphone as it starts while set. */
    var microphoneFailure: Exception? = null
    /** What became of the recording, for History. */
    val recording = mutableListOf<RecordingEvent>()
    val refused = mutableListOf<Inserted>()
    private var microphone: ((ByteArray, Float) -> Unit)? = null

    val engine =
        DictationEngine(
            capture = { shouldContinue, onAudio ->
                microphoneFailure?.let { throw it }
                if (cutsOut > 0) {
                    cutsOut--
                    onAudio(ByteArray(3_200) { 1 }, 0.5f)
                    error("Microphone read failed")
                }
                if (shouldContinue()) microphone = onAudio
            },
            stopCapture = { microphone = null },
            connect = { _, events ->
                connectFailure?.let { throw it }
                speechClient?.invoke(events) ?: FakeSpeechClient(events).also(clients::add)
            },
            refine = refine,
            transcribe = transcribe,
            transcribeAgain = { _, recording, _ ->
                transcribeAgain(recording.audio().use { it.readBytes() })
            },
            record = { history?.record() ?: Recording(file, secrecy, recording::add) },
            commit = {
                commits.add(it)
                fieldTakesText
            },
            bindField = { fieldsBound++ },
            executor = executor,
            onState = {
                states.add(it)
                onState(it)
            },
            pause = pauses::add,
            clock = { seconds * 1_000_000_000 },
            pauseMedia = { media.add("pause") },
            resumeMedia = { media.add("resume") },
            replacements = replacements,
            onCommitted = {
                inserted.add(it)
                history?.delivered(it)
            },
            onRefused = { inserted, onLost ->
                refused.add(inserted)
                history?.refused(inserted, onLost) ?: true
            },
            selection = { selection },
            editSelection = editSelection,
        )

    /** The stream opened last. */
    val client: FakeSpeechClient
        get() = clients.last()

    /** The microphone hears [audio] at [level], if it is on. */
    fun hear(vararg audio: Byte, level: Float = 0f) = microphone?.invoke(audio, level)

    /** The stream opened last reports [event]. */
    fun speak(event: SpeechEvent) = client.events(event)
}

/** A speech stream that keeps the audio it was sent and reports what a test tells [events]. */
internal class FakeSpeechClient(val events: (SpeechEvent) -> Unit) : SpeechClient {
    var stopped = false
    var cancelled = false
    override var answeredBytes = 0L
    val audio = mutableListOf<ByteArray>()
    /** [audio] as lists, which compare by value. */
    val heard: List<List<Byte>>
        get() = audio.map { it.toList() }

    override fun sendAudio(pcm: ByteArray) {
        audio.add(pcm)
    }

    override fun stop() {
        stopped = true
    }

    override fun cancel() {
        cancelled = true
    }
}

/** Holds the engine's background work until the test runs it. */
internal class ManualExecutor : Executor {
    private val queue = ArrayDeque<Runnable>()

    override fun execute(task: Runnable) {
        queue.add(task)
    }

    fun runNext() = takeFirst().run()

    fun takeFirst(): Runnable = queue.removeFirst()

    fun runAll() {
        while (queue.isNotEmpty()) runNext()
    }

    fun isEmpty() = queue.isEmpty()
}
