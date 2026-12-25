package app.speecher.android.dictation

import app.speecher.android.provider.CleanupProvider
import app.speecher.android.provider.SpeechProvider
import app.speecher.protocol.ClaudeVoiceClient
import app.speecher.protocol.CodexDictationClient
import app.speecher.protocol.ProviderFailure
import app.speecher.protocol.ProviderFailureKind
import app.speecher.protocol.SpeechClient
import app.speecher.protocol.SpeechEvent
import app.speecher.protocol.WebSocketTransport
import java.io.File
import java.io.IOException
import java.util.Base64
import java.util.PriorityQueue
import java.util.concurrent.Executor
import java.util.concurrent.Executors
import java.util.concurrent.Semaphore
import java.util.concurrent.TimeUnit
import kotlin.io.path.createTempDirectory
import kotlin.random.Random
import org.junit.Test

/**
 * Random dictations, each replayed from its seed. The person says numbered words, and a service
 * knows only the ones in the audio it was sent, so what should go in is known: every word once, in
 * order, or as many as the dictation says are not all of them.
 *
 * SPEECHER_DICTATION_RUNS sets how many of each kind to run, for more than the suite's, and
 * SPEECHER_DICTATION_SEED runs one and tells all of it.
 */
class RandomDictationTest {
    private val seed = System.getenv("SPEECHER_DICTATION_SEED")?.toInt()
    private val runs = System.getenv("SPEECHER_DICTATION_RUNS")?.toInt() ?: 80

    private fun run(kind: Kind) {
        val failures =
            (seed?.let { it..it } ?: 0 until runs).flatMap { seed ->
                val run = RandomDictation(kind, seed)
                run.play()
                run.problems.map { (problem, log) ->
                    Triple(problem, seed, if (this.seed == null) log.takeLast(60) else log)
                }
            }
        if (failures.isEmpty()) return
        throw AssertionError(
            "$kind failed for ${failures.distinctBy { it.second }.size} of $runs seeds.\n" +
                failures
                    .groupBy({ it.first }, { it.second to it.third })
                    .map { (problem, seeds) ->
                        "${seeds.size}x $problem, seeds ${seeds.take(8).map { it.first }}\n" +
                            seeds.first().second.joinToString("\n")
                    }
                    .joinToString("\n\n"),
        )
    }

    @Test fun `a live service, however its streams end`() = run(Kind.Live)

    @Test fun `a service that transcribes uploads`() = run(Kind.Upload)

    @Test fun `Claude's client`() = run(Kind.Claude)

    @Test fun `ChatGPT's client`() = run(Kind.ChatGpt)
}

private enum class Kind(val provider: SpeechProvider) {
    Live(SpeechProvider.Claude),
    Upload(SpeechProvider.Endpoint),
    Claude(SpeechProvider.Claude),
    ChatGpt(SpeechProvider.ChatGpt),
}

/** Runs one thing at a time, on a clock of its own, in an order the [random] seed decides. */
private class VirtualTime(private val random: Random) : Executor {
    private class Event(val at: Long, val order: Int, val run: () -> Unit)

    /** In milliseconds. */
    var now = 0L
        private set

    var failure: Throwable? = null
    private val events = PriorityQueue<Event>(compareBy({ it.at }, { it.order }))
    private val turn = Semaphore(0)
    private val sleeper = ThreadLocal<Semaphore>()

    fun after(millis: Long, first: Boolean = false, run: () -> Unit) {
        events += Event(now + millis, if (first) -1 else random.nextInt(0, Int.MAX_VALUE), run)
    }

    override fun execute(task: Runnable) =
        after(0) {
            threads.execute {
                sleeper.set(Semaphore(0))
                try {
                    task.run()
                } catch (error: Throwable) {
                    failure = error
                } finally {
                    turn.release()
                }
            }
            awaitTurn()
        }

    /** Lets everything else run for [millis]; only for what [execute] runs. */
    fun sleep(millis: Long) {
        val me = sleeper.get() ?: error("Waited on a thread that may not")
        after(millis) {
            me.release()
            awaitTurn()
        }
        turn.release()
        me.acquire()
    }

    private fun awaitTurn() = check(turn.tryAcquire(5, TimeUnit.MINUTES)) { "Deadlock" }

    /** Runs what is due in the next [millis], and [check] after each. */
    fun pass(millis: Long, check: () -> Unit) {
        val until = now + millis
        while (events.isNotEmpty() && events.peek()!!.at <= until) {
            val event = events.remove()
            now = event.at
            event.run()
            failure?.let { throw it }
            check()
        }
        now = until
    }

    private companion object {
        val threads = Executors.newCachedThreadPool { Thread(it).apply { isDaemon = true } }
    }
}

/** 100 ms of audio: part [index] of [of] of [word], a cough, or silence. */
private data class Sound(val word: Int, val index: Int = 0, val of: Int = 1) {
    val isWordEnd
        get() = word in 1 until COUGH && index == of - 1

    fun pcm() =
        ByteArray(BYTES).also {
            if (word == 0) return@also
            for (i in 0 until BYTES / 2) it.put(i, 8_000)
            it.put(0, word)
            it.put(1, index)
            it.put(2, of)
        }

    companion object {
        const val BYTES = 3_200
        const val COUGH = 30_000

        private fun ByteArray.put(at: Int, value: Int) {
            this[2 * at] = value.toByte()
            this[2 * at + 1] = (value shr 8).toByte()
        }

        private fun ByteArray.short(at: Int) =
            (this[2 * at].toInt() and 255) or (this[2 * at + 1].toInt() shl 8)

        fun of(pcm: ByteArray): Sound {
            check(pcm.size == BYTES) { "Audio not sent as it was heard" }
            return if (pcm.short(3) == 0) Sound(0)
            else Sound(pcm.short(0), pcm.short(1), pcm.short(2))
        }
    }
}

/** The words of which every part is in [sounds]. */
private fun words(sounds: List<Sound>): List<Int> =
    sounds.indices.mapNotNull { end ->
        sounds[end]
            .takeIf { last ->
                last.isWordEnd &&
                    end - last.index >= 0 &&
                    (0..last.index).all { sounds[end - last.index + it] == last.copy(index = it) }
            }
            ?.word
    }

private class RandomDictation(private val kind: Kind, private val seed: Int) {
    private val random = Random(seed * 31 + kind.ordinal)
    private val time = VirtualTime(random)
    private val log = mutableListOf<String>()
    /** What went wrong, each with what led to it. */
    val problems = linkedMapOf<String, List<String>>()

    private fun log(what: String) {
        log += "%8.1f s  %s".format(time.now / 1000.0, what)
    }

    private fun chance(of: Double) = random.nextDouble() < of

    private fun between(from: Int, to: Int) = random.nextInt(from, to + 1).toLong()

    // What the person says, whether or not the microphone is on.

    private val speech = mutableListOf<Sound>()
    private var lastWord = 0

    private fun sound(at: Int): Sound {
        while (speech.size <= at) {
            if (chance(0.08)) speech += Sound(Sound.COUGH)
            else {
                val parts = random.nextInt(1, 5)
                lastWord++
                repeat(parts) { speech += Sound(lastWord, it, parts) }
            }
            val pause = if (chance(0.3)) between(3, 15) else between(0, 2)
            repeat(pause.toInt()) { speech += Sound(0) }
        }
        return speech[at]
    }

    // The services and the network to them.

    private enum class Network {
        Good,
        Dropping,
        Refusing,
        Hanging,
    }

    private var network = Network.Good
    /** The network stays as it is, however long that is. */
    private var networkStays = false
    /** The service has ended a stream that heard words and gave none. */
    private var deaf = false
    /** Words a service heard and never gave, which nobody can know. */
    private val neverGiven = mutableSetOf<Int>()
    /** Something kept a service from the end of the dictation after the microphone went off. */
    private var troubled = false
    private var unserved = false
    /** Streams on their way: waiting to be opened, opening, or not live yet. */
    private var opening = 0

    private fun trouble() {
        if (kind == Kind.Upload) unserved = true
        if (stopped) troubled = true
    }

    /** What a service has heard, the words it has not given yet, and how far it answered. */
    private inner class Hearing {
        val sounds = mutableListOf<Sound>()
        var given = 0

        val rest: List<Int>
            get() = words(sounds).let { all -> all - words(sounds.take(given)).toSet() }

        /** After the last whole word, and no further than where the next sound begins. */
        fun answered(): Int {
            val end = sounds.indexOfLast { it.isWordEnd } + 1
            val next =
                (end until sounds.size).firstOrNull { sounds[it].word in 1 until Sound.COUGH }
                    ?: sounds.size
            return random.nextInt(end, next + 1)
        }
    }

    private inner class Live(private val events: (SpeechEvent) -> Unit) : SpeechClient {
        private val name = "stream ${++streams}"
        private val hearing = Hearing()
        private var live = false
        private var told = false
        private var over = false
        private val hears = !chance(0.06)
        private val closes = !chance(0.1)
        private var gave = false
        /** The furthest it has said it answered. */
        private var saidAnswered = 0L
        /** It showed words it has not settled. */
        private var guessed = false
        private var last = 0L
        override var answeredBytes = 0L

        init {
            opening++
            when (network) {
                Network.Refusing ->
                    time.after(between(20, 1_500)) {
                        fail(ProviderFailureKind.Network, "refused", retryable = true)
                    }
                Network.Hanging -> timeOut(10_000)
                else -> time.after(between(20, 1_500), run = ::goLive)
            }
        }

        private fun timeOut(millis: Long) =
            time.after(millis) {
                if (!live) fail(ProviderFailureKind.Timeout, "no connect", retryable = true)
            }

        private fun goLive() {
            if (over) return
            live = true
            log("$name live")
            if (told) finish()
            else {
                opening--
                events(SpeechEvent.Connected)
            }
            if (network == Network.Dropping || chance(0.2))
                time.after(between(100, 25_000), run = ::die)
        }

        private fun die() {
            if (over) return
            // Out with what it has, as ChatGPT's client does.
            if (hears && chance(0.5)) {
                val guess = guess()
                answeredBytes = 0
                say(SpeechEvent.Final(guess))
            }
            when (random.nextInt(8)) {
                in 0..3 -> fail(ProviderFailureKind.Network, "dropped", retryable = true)
                in 4..6 ->
                    if (told) fail(ProviderFailureKind.Network, "closed", retryable = true)
                    else end(SpeechEvent.Completed)
                else -> fail(ProviderFailureKind.RateLimited, "out of usage", retryable = false)
            }
        }

        private fun fail(kind: ProviderFailureKind, detail: String, retryable: Boolean) {
            if (over) return
            trouble()
            end(SpeechEvent.Failed(kind, detail, retryable))
        }

        private fun end(event: SpeechEvent) {
            over()
            log("$name: $event")
            events(event)
        }

        private fun over() {
            if (!over && (!live || told)) opening--
            over = true
        }

        private fun say(event: SpeechEvent) {
            if (over) return
            if (event is SpeechEvent.Final) saidAnswered = maxOf(saidAnswered, answeredBytes)
            log("$name: $event, answered ${answeredBytes / Sound.BYTES} of ${hearing.sounds.size}")
            events(event)
        }

        /** The words so far, with what it may have misheard. */
        private fun guess(): String {
            val unanswered = saidAnswered < hearing.sounds.size * Sound.BYTES
            val um = List(if (unanswered) random.nextInt(3) else 0) { "um" }
            return (hearing.rest.map(Int::toString) + um).joinToString(" ")
        }

        override fun sendAudio(pcm: ByteArray) {
            if (over) return
            hearing.sounds += Sound.of(pcm)
            // In the order it was heard, and later than that.
            last = maxOf(last, time.now + between(20, 400))
            time.after(last - time.now) { if (live && !told && hears) answer() }
        }

        private fun answer() {
            if (over) return
            if (hearing.sounds.last().word == 0 && chance(0.3)) giveRest()
            else if (chance(0.3)) {
                guessed = true
                say(SpeechEvent.Partial(guess()))
            }
        }

        private fun giveRest() {
            val rest = hearing.rest
            hearing.given = hearing.sounds.size
            answeredBytes = if (chance(0.7)) hearing.answered() * Sound.BYTES.toLong() else 0
            if (rest.isNotEmpty()) gave = true
            if (rest.isNotEmpty() || guessed || chance(0.1))
                say(SpeechEvent.Final(rest.joinToString(" ")))
            guessed = false
        }

        override fun stop() {
            if (over) return
            if (live) opening++
            told = true
            if (live) finish() else if (network == Network.Hanging) timeOut(5_000)
        }

        private fun finish() {
            if (hears && chance(0.8)) time.after(between(20, 1_000)) { if (!over) giveRest() }
            if (!closes)
                time.after(6_000) {
                    fail(ProviderFailureKind.Timeout, "no close", retryable = true)
                }
            else
                time.after(1_000 + between(20, 1_000)) {
                    if (over) return@after
                    // Nothing more to hear looks like not hearing it.
                    if (hearing.rest.isEmpty() && !gave) deaf = true
                    if (hears) giveRest()
                    else if (hearing.rest.isNotEmpty()) {
                        deaf = true
                        neverGiven += hearing.rest
                    }
                    end(SpeechEvent.Completed)
                }
        }

        override fun cancel() = over()
    }

    private inner class Upload(private val events: (SpeechEvent) -> Unit) : SpeechClient {
        private val sounds = mutableListOf<Sound>()
        private var over = false

        override fun sendAudio(pcm: ByteArray) {
            sounds += Sound.of(pcm)
        }

        override fun stop() =
            time.after(between(200, 4_000)) {
                if (over) return@after
                if (network == Network.Good) {
                    val words = words(sounds).joinToString(" ")
                    if (words.isNotEmpty()) events(SpeechEvent.Final(words))
                    log("upload: $words")
                    events(SpeechEvent.Completed)
                } else {
                    trouble()
                    log("upload failed")
                    events(SpeechEvent.Failed(ProviderFailureKind.Server, "HTTP 500"))
                }
            }

        override fun cancel() {
            over = true
        }
    }

    /** The far end of a socket. It answers later, and in order. */
    private abstract inner class Socket : WebSocketTransport {
        protected lateinit var client: WebSocketTransport.Listener
        protected val name = "socket ${++streams}"
        protected val sounds = mutableListOf<Sound>()
        protected var over = false
        private val replies = ArrayDeque<() -> Unit>()
        private var last = 0L

        override fun open(
            url: String,
            headers: Map<String, String>,
            subprotocol: String?,
            listener: WebSocketTransport.Listener,
        ) {
            client = listener
            if (network == Network.Good || network == Network.Dropping) {
                later(between(20, 1_500)) { client.onOpen() }
                if (network == Network.Dropping || chance(0.2))
                    time.after(between(1_600, 60_000)) {
                        if (chance(0.6)) drop("dropped") else close()
                    }
            } else time.after(between(20, 3_000)) { drop("refused") }
        }

        /** At once is before anything else is sent. */
        protected fun later(millis: Long, run: () -> Unit) {
            last = maxOf(last, time.now + millis)
            replies += run
            time.after(last - time.now, first = millis == 0L) {
                val next = replies.removeFirst()
                if (!over) next()
            }
        }

        protected fun say(type: String, vararg fields: Pair<String, String>) {
            log("$name: $type ${fields.toList()}")
            client.onText(
                (listOf("type" to type) + fields).joinToString(",", "{", "}") { (name, value) ->
                    "\"$name\":\"$value\""
                },
            )
        }

        private fun drop(why: String) {
            if (over) return
            trouble()
            over = true
            log("$name $why")
            client.onFailure(IOException(why), null)
        }

        protected fun close() {
            if (over) return
            trouble()
            over = true
            log("$name closed")
            client.onClosed(1000, "")
        }

        override fun sendBinary(bytes: ByteArray) = true

        override fun close(code: Int, reason: String?) {
            over = true
        }

        override fun cancel() {
            over = true
        }
    }

    private inner class ClaudeSocket : Socket() {
        private var given = 0

        private fun rest(upTo: Int = sounds.size) =
            words(sounds.subList(given, maxOf(given, upTo))).joinToString(" ")

        override fun sendBinary(bytes: ByteArray): Boolean {
            sounds += Sound.of(bytes)
            if (rest().isEmpty()) return true
            val upTo = sounds.size
            if (sounds.takeLast(3).all { it.word == 0 }) later(0) { endpoint(upTo) }
            else if (chance(0.3)) later(between(20, 90)) { interim() }
            return true
        }

        private fun interim() {
            val um = if (chance(0.3)) " um um" else ""
            rest().takeIf(String::isNotEmpty)?.let { say("TranscriptInterim", "data" to it + um) }
        }

        private fun endpoint(upTo: Int) {
            val rest = rest(upTo)
            if (rest.isEmpty() && given == 0) deaf = true
            given = maxOf(given, upTo)
            if (rest.isNotEmpty() || upTo == sounds.size) say("TranscriptEndpoint", "data" to rest)
        }

        override fun sendText(text: String): Boolean {
            if ("CloseStream" in text) {
                later(between(20, 1_500)) { endpoint(sounds.size) }
                later(10, ::close)
            }
            return true
        }
    }

    private inner class ChatGptSocket : Socket() {
        private inner class Utterance(val id: Int) {
            val sounds = mutableListOf<Sound>()
        }

        private var utterance: Utterance? = null
        private val waiting = mutableListOf<Utterance>()
        private var utterances = 0

        override fun sendText(text: String): Boolean {
            when {
                "session.start" in text -> later(between(20, 500)) { say("session.started") }
                "audio.append" in text -> {
                    val data = text.substringAfter("\"audio\":\"").substringBefore('"')
                    hear(Sound.of(Base64.getDecoder().decode(data)))
                }
                "audio.flush" in text -> {
                    waiting.shuffled(random).forEach { asked ->
                        val words = words(asked.sounds).joinToString(" ")
                        later(between(50, 1_500)) {
                            say(
                                "transcript.final",
                                "utterance_id" to "${asked.id}",
                                "text" to words,
                            )
                        }
                    }
                    waiting.clear()
                    utterance = null
                }
                "session.close" in text -> {
                    if (words(sounds).isEmpty()) deaf = true
                    later(between(20, 800)) {
                        log("$name session closed")
                        client.onText(
                            """{"type":"session.updated","session":{"status":"closed"}}""",
                        )
                        over = true
                    }
                }
            }
            return true
        }

        private fun hear(sound: Sound) {
            sounds += sound
            val now =
                utterance
                    ?: if (sound.word == 0) return
                    else
                        Utterance(++utterances).also {
                            utterance = it
                            waiting += it
                            later(between(10, 250)) {
                                say("speech.started", "utterance_id" to "${it.id}")
                            }
                        }
            now.sounds += sound
            if (now.sounds.takeLast(5).let { it.size == 5 && it.all { s -> s.word == 0 } })
                utterance = null
            if (chance(0.15)) {
                val words = words(now.sounds)
                val um = List(random.nextInt(2)) { "um" }
                if (words.isNotEmpty())
                    later(between(20, 300)) {
                        say(
                            "transcript.segment",
                            "utterance_id" to "${now.id}",
                            "text" to (words + um).joinToString(" "),
                        )
                    }
            }
        }
    }

    private var streams = 0

    private fun connect(events: (SpeechEvent) -> Unit): SpeechClient {
        opening++
        try {
            // Its sign-in may have to be renewed first.
            if (chance(0.3)) time.sleep(between(10, 3_000))
            if (network != Network.Good && chance(0.2)) {
                trouble()
                throw IOException("offline")
            }
            return when (kind) {
                Kind.Live -> Live(events)
                Kind.Upload -> Upload(events)
                Kind.Claude ->
                    ClaudeVoiceClient(
                        ClaudeSocket(),
                        "token",
                        emptyList(),
                        "en",
                        tracked(events),
                        clock = { time.now * 1_000_000 },
                    )
                Kind.ChatGpt ->
                    CodexDictationClient(
                        ChatGptSocket(),
                        "token",
                        "en",
                        tracked(events),
                        clock = { time.now * 1_000_000 },
                    )
            }
        } finally {
            opening--
        }
    }

    /** Counts a real client's stream as opening until it is live or over. */
    private fun tracked(events: (SpeechEvent) -> Unit): (SpeechEvent) -> Unit {
        opening++
        var waits = true
        return { event ->
            val done = event !is SpeechEvent.Partial && event !is SpeechEvent.Final
            if (waits && done) {
                waits = false
                opening--
            }
            log("event $event")
            events(event)
        }
    }

    // The phone.

    private val secrecy = FieldSecrecy(tapped = chance(0.1))
    private val diskFull = chance(0.1)
    private val folder = createTempDirectory("dictation").toFile()
    private val edits = chance(0.1)
    private var microphone: Any? = null
    private var recorderBusy = false
    private var microphoneGone = false

    private fun capture(goesOn: () -> Boolean, onAudio: (ByteArray, Float) -> Unit) {
        while (recorderBusy) time.sleep(10)
        if (!goesOn()) return
        if (microphoneGone) error("Microphone unavailable")
        val mine = Any()
        microphone = mine
        recorderBusy = true
        try {
            while (microphone === mine && goesOn()) {
                time.sleep(100)
                if (microphoneGone) error("Microphone read failed")
                val sound = sound((time.now / 100).toInt())
                onAudio(sound.pcm(), if (sound.word == 0) 0f else 0.5f)
            }
        } finally {
            recorderBusy = false
        }
    }

    private lateinit var recording: Recording

    /** Where the person paused, which can be inside a word: then no service hears all of it. */
    private val cuts = mutableListOf<Int>()

    private val recorded: List<Int>
        get() =
            sounds().let { sounds ->
                val ends = (cuts.filter { it < sounds.size } + sounds.size).distinct().sorted()
                (listOf(0) + ends).zipWithNext().flatMap { (from, to) ->
                    words(sounds.subList(from, to))
                }
            }

    private val recordedSounds
        get() = (recording.bytes / Sound.BYTES).toInt()

    private fun sounds() =
        recording
            .audio()
            .use { it.readBytes() }
            .toList()
            .chunked(Sound.BYTES)
            .map {
                Sound.of(it.toByteArray())
            }

    /** How much had been recorded, with the microphone off, before a password field came. */
    private var beforeSecret = 0

    private val savable
        get() = !diskFull && (!secrecy.secret || recordedSounds == beforeSecret)

    private var stopped = false
    /** What the panel showed as the person tapped, while the tap does its work. */
    private var tappedOn: DictationState? = null
    private var tookEarly = false
    private var commits = 0
    private var done = false
    private var reconnectingSince: Long? = null
    private var idleSince: Long? = null
    private val shown = mutableSetOf<Int>()

    private val engine =
        DictationEngine(
            capture = ::capture,
            stopCapture = { microphone = null },
            connect = { _, events -> connect(events) },
            refine = { _, raw, _, _ -> tidy(raw) },
            transcribe =
                if (chance(0.3))
                    { _, _ ->
                        tidy(recorded.joinToString(" "))
                    }
                else null,
            transcribeAgain = { _, _, _ -> hearAgain() },
            record = {
                val file =
                    if (diskFull) File("/proc/no-such-folder/dictation.wav")
                    else File(folder, "dictation.wav")
                cuts.clear()
                Recording(file, secrecy) {}.also { recording = it }
            },
            commit = ::commit,
            bindField = {},
            executor = time,
            onState = ::see,
            pause = { millis ->
                val reopens = millis >= 1_000
                if (reopens) opening++
                time.sleep(millis)
                if (reopens) opening--
            },
            clock = { time.now * 1_000_000 },
            onCommitted = ::committed,
            selection = { "old".takeIf { edits } },
            editSelection = { _, _, instructions, _ -> "edited " + tidy(instructions) },
        )

    private fun tidy(raw: String): String {
        time.sleep(between(100, 3_000))
        if (chance(0.3)) throw ProviderFailure(ProviderFailureKind.Server, "HTTP 500")
        return raw
    }

    private fun hearAgain(): String {
        time.sleep(between(100, 8_000))
        if (network == Network.Good && !chance(0.2)) return recorded.joinToString(" ")
        trouble()
        log("the recording was turned down")
        throw ProviderFailure(ProviderFailureKind.Server, "HTTP 500")
    }

    private fun require(holds: Boolean, what: () -> String) {
        if (!holds) problems.putIfAbsent(what(), log.toList())
    }

    private fun see(state: DictationState) {
        if (state is DictationState.Listening && kind != Kind.Upload && !state.stopping)
            unserved = state.textAfterStop
        if (state is DictationState.Listening)
            shown += state.text.split(' ').mapNotNull(String::toIntOrNull)
        if (state is DictationState.Failed) {
            log("panel: $state")
            if (state.savedMillis != null)
                require(savable) { "Promised a recording that can't be saved is safe" }
        }
    }

    private fun commit(text: String): Boolean {
        if (chance(0.1)) return false
        commits++
        log("committed: $text")
        return true
    }

    private fun committed(inserted: Inserted) {
        done = true
        require(commits <= 1) { "Committed twice" }
        val given = inserted.text.split(' ').filter { it.isNotEmpty() && it != "edited" }
        val numbers = given.mapNotNull(String::toIntOrNull)
        val said = recorded
        log("said $said, missing ${inserted.wordsMissing}, recording savable $savable")
        require(numbers == numbers.distinct()) { "Words twice" }
        require(numbers == numbers.sorted()) { "Words out of order" }
        if (inserted.wordsMissing) {
            require(!inserted.edit) { "Edited with instructions that were not all heard" }
            require(deaf || tookEarly || troubled || unserved) {
                "Said words were missing where none were"
            }
            recording.save("Only part of it was transcribed.")
            if (savable) require(recording.isSafe) { "Words are missing and so is the recording" }
            else {
                require(tappedOn != null) { "Words that can't be saved went missing without a tap" }
                require(tappedOn == null || warned(tappedOn)) {
                    "The panel didn't say the rest isn't saved"
                }
            }
        } else {
            val lost = said - numbers.toSet() - (neverGiven - shown)
            require(lost.isEmpty()) { "Lost words said to be all there" }
            require(numbers.size == given.size) { "Misheard words said to be right" }
            recording.erase()
        }
    }

    /** The person tapped Insert on a panel that said the rest isn't saved. */
    private fun warned(state: DictationState?) =
        when (state) {
            is DictationState.Failed -> state.unsaved
            is DictationState.Listening -> state.notice?.text.orEmpty().contains("isn't saved")
            else -> false
        }

    /** What must hold whenever nothing is running. */
    private fun check() {
        val state = engine.state as? DictationState.Listening
        if (state?.reconnecting == true && !done) {
            // What was only just asked for has yet to begin.
            if (opening > 0) idleSince = null
            val idle = if (opening > 0) time.now else idleSince ?: time.now.also { idleSince = it }
            require(idle == time.now) { "Reconnecting, with nothing being opened" }
            val since = reconnectingSince ?: time.now.also { reconnectingSince = it }
            require(time.now - since < 45_000) { "Reconnecting for ever" }
        } else {
            reconnectingSince = null
            idleSince = null
        }
    }

    private fun pass(millis: Long) = time.pass(millis, ::check)

    private fun tap(what: String, act: () -> Unit) {
        log("tapped $what")
        tappedOn = engine.state
        act()
        tappedOn = null
    }

    private fun insertAgain() {
        if (!stopped || !engine.state.offersInsert) return
        if (engine.state is DictationState.Listening) tookEarly = true
        tap("Insert again") { engine.insert() }
    }

    fun play() {
        try {
            if (!secrecy.secret) secrecy.sees(password = false)
            changeNetwork()
            engine.start(kind.provider)
            val calm = chance(0.4)
            val long = kind == Kind.ChatGpt || chance(0.1)
            val talks = between(1_000, if (long) 120_000 else 30_000)
            while (time.now < talks && engine.state !is DictationState.Failed) {
                pass(between(0, 6_000))
                // Some people hardly ever pause.
                when (if (calm && chance(0.9)) 8 else random.nextInt(12)) {
                    in 0..2 -> pause()
                    in 3..6 -> engine.resume().also { log("resumed") }
                    in 7..8 -> if (chance(0.5)) changeNetwork()
                    9 -> if (chance(0.1)) password()
                }
            }
            finish()
        } catch (error: Throwable) {
            require(false) { "Crashed: $error at ${error.stackTrace.firstOrNull()}" }
        } finally {
            engine.cancel()
            time.pass(600_000) {}
            folder.deleteRecursively()
        }
    }

    private fun pause() {
        log("paused")
        cuts += recordedSounds
        engine.pause()
    }

    private fun password() {
        log("password")
        val state = engine.state as? DictationState.Listening
        if (!secrecy.secret) beforeSecret = if (state?.paused == true) recordedSounds else -1
        secrecy.sees(password = true)
    }

    private fun changeNetwork() {
        if (chance(0.1)) networkStays = time.now > 5_000
        if (networkStays) return
        network = if (chance(0.5)) Network.Good else Network.entries.random(random)
        log("network $network")
    }

    private fun finish() {
        stopped = true
        when (random.nextInt(10)) {
            0 -> return end()
            1 -> {
                microphoneGone = true
                engine.resume()
                log("microphone gone")
            }
            in 2..5 -> tap("Insert refined") { engine.insertRefined(CleanupProvider.Claude) }
            else -> tap("Insert") { engine.insert() }
        }
        repeat(6) {
            repeat(random.nextInt(4)) {
                if (done) return
                pass(between(0, 5_000))
                if (chance(0.3)) insertAgain()
                if (chance(0.2)) changeNetwork()
            }
            if (!done && engine.state !is DictationState.Failed) pass(150_000)
            if (done) return
            require(engine.state is DictationState.Failed) { "Never ended" }
            if (engine.state !is DictationState.Failed) return end()
            if (chance(0.5) && engine.state.offersInsert) insertAgain()
            else {
                if (chance(0.5)) {
                    networkStays = false
                    network = Network.Good
                }
                tap("Retry") {
                    if (engine.retry(CleanupProvider.Claude.takeIf { chance(0.5) })) {
                        // Nothing had been recorded, so it listens again.
                        engine.insert()
                    }
                }
            }
        }
        if (!done) end()
    }

    /** The keyboard goes away. */
    private fun end() {
        val heard = sounds().any { it.word != 0 }
        log("keyboard gone")
        engine.cancel("Canceled.")
        if (heard && savable) require(recording.isSafe) { "The keyboard took the recording" }
        if (!savable && recordedSounds > 0) require(!recording.isSafe) { "Saved what can't be" }
    }
}
