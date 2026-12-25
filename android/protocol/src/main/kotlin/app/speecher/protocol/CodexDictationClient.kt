package app.speecher.protocol

import java.util.Base64
import kotlinx.serialization.json.Json
import kotlinx.serialization.json.JsonObject
import kotlinx.serialization.json.JsonPrimitive
import kotlinx.serialization.json.buildJsonObject
import kotlinx.serialization.json.jsonPrimitive

/** chatgpt.com's speech endpoints expect a browser, as the ChatGPT web app is their client. */
internal const val codexBrowserUserAgent =
    "Mozilla/5.0 (X11; Linux x86_64) AppleWebKit/537.36 (KHTML, like Gecko) Chrome/144.0.0.0 Safari/537.36"

/** The spoken languages ChatGPT dictation listens for, as codes, Automatic first. */
val codexDictationLanguages: List<String> =
    listOf(AUTOMATIC_LANGUAGE) +
        ("af am ar az be bg bn bs ca cs cy da de el en es et fa fi fr gl gu he hi hr hu hy id is " +
                "it ja ka kk kn ko lt lv mi mk ml mn mr ms my ne nl no pl pt ro ru sk sl so sr sv sw " +
                "ta te th tl tr uk ur vi yue zh")
            .split(' ')

/** Ends the utterance sent so far, which ChatGPT answers only after this. */
private const val FLUSH = """{"type":"audio.flush","reason":"client"}"""

class CodexDictationClient(
    private val transport: WebSocketTransport,
    token: String,
    /** Sent as the session's `language`; Automatic leaves it out. */
    private val language: String,
    private val events: (SpeechEvent) -> Unit,
    endpoint: String = "wss://chatgpt.com/backend-api/dictation/stream",
    closeTimeoutMillis: Long = 8_000,
    /** How long an utterance may go without a word while a later one's final waits for it. */
    private val unansweredMillis: Long = 5_000,
    /** The time in nanoseconds, from any start. */
    clock: () -> Long = System::nanoTime,
) : WebSocketTransport.Listener, SpeechClient {
    private val stream =
        StreamLifecycle(
            transport,
            events,
            ::sendAudioMessage,
            {
                transport.sendText(FLUSH)
                transport.sendText("{\"type\":\"session.close\"}")
            },
            closeTimeoutMillis,
            ::releaseHeld,
        )
    private val cuts = UtteranceCuts()

    /** An utterance ChatGPT has begun: its words so far, and its final once that came. */
    private class Utterance(var partial: String = "", var final: String? = null)

    /**
     * Held while results are taken in and reported, which the reader and [stream]'s timer both do.
     * [sendAudio], [stop] and [cancel] stay off it once the stream is live, as their caller may
     * hold a lock that [events] takes.
     */
    private val results = Any()
    private val finalIds = mutableSetOf<String>()
    /**
     * The utterances whose text has not been given out, by id, in the order they were spoken.
     * ChatGPT reads them side by side, so a short one's final can overtake the one before it.
     */
    private val open = linkedMapOf<String, Utterance>()
    /**
     * The utterances given up on, by id. Their final still counts if it comes after all, and the
     * words they had if the stream ends first.
     */
    private val overdue = linkedMapOf<String, Utterance>()
    /** The ids of the utterances ChatGPT still owes words, for [endUtterance] to read unlocked. */
    @Volatile private var owed = emptySet<String>()

    /** The audio up to an utterance's end, and the utterances [owed] then, itself among them. */
    private class Asked(val bytes: Long, val utterances: Set<String>)

    @Volatile private var asked = Asked(0, emptySet())
    /** The [asked] that a final from after it came out before, so the finals say more than it. */
    private var passed: Asked? = null
    private var sentBytes = 0L
    private val pace = HearingPace(clock)
    /**
     * Set while finals are held, as ChatGPT may begin an utterance at a short sound and never
     * answer it. Each wait has its own, so one that was replaced as it ran out does nothing.
     */
    private var waiting: Any? = null

    init {
        transport.open(
            endpoint,
            mapOf("User-Agent" to codexBrowserUserAgent),
            "chatgpt-dictation, openai-bearer.$token",
            this,
        )
        stream.failUnlessLiveWithin(10, "no session.start in 10s")
    }

    override fun onOpen() {
        if (stream.ended) return
        val vad = buildJsonObject {
            put("type", JsonPrimitive("server_vad"))
            put("threshold", JsonPrimitive(0.5))
            put("prefix_padding_ms", JsonPrimitive(300))
            put("silence_duration_ms", JsonPrimitive(500))
        }
        val config = buildJsonObject {
            put("input_audio_format", JsonPrimitive("pcm16"))
            put("sample_rate_hz", JsonPrimitive(16000))
            put("num_channels", JsonPrimitive(1))
            put("max_buffer_size_bytes", JsonPrimitive(4 * 1024 * 1024))
            put("max_utterance_duration_ms", JsonPrimitive(30000))
            put("session_ttl_ms", JsonPrimitive(300000))
            put("provider_mode", JsonPrimitive("streaming_sse"))
            put("transcript_delivery_mode", JsonPrimitive("segment"))
            put("vad", vad)
            if (language != AUTOMATIC_LANGUAGE) put("language", JsonPrimitive(language))
        }
        transport.sendText(
            buildJsonObject {
                put("type", JsonPrimitive("session.start"))
                put("config", config)
            }
                .toString(),
        )
    }

    override fun onText(text: String) {
        if (stream.ended) return
        val event = runCatching {
            Json.parseToJsonElement(text) as JsonObject
        }
            .getOrElse {
                stream.fail(ProviderFailureKind.Other, "bad event payload")
                return
            }
        when (event.string("type")) {
            "session.started" -> stream.goLive()
            "speech.started" -> {
                val id = event.string("utterance_id")
                synchronized(results) {
                    if (id.isNotEmpty() && id !in finalIds && id !in open) open[id] = Utterance()
                    noteOwed()
                }
            }
            "transcript.segment",
            "transcript.final" -> {
                stream.extendCloseWait()
                val id = event.string("utterance_id")
                val value = event.string("text").trim()
                synchronized(results) {
                    if (stream.ended || id in finalIds) return
                    if (event.string("type") == "transcript.final") onFinal(id, value)
                    else onPartial(id, value)
                }
            }
            "session.updated" ->
                if ((event["session"] as? JsonObject)?.string("status") == "closed") {
                    stream.complete()
                    transport.close(1000, null)
                }
            "transcript.failed" -> failWith(event)
            "session.error" -> if (event["fatal"]?.jsonPrimitive?.content == "true") failWith(event)
        }
    }

    /** Shows only the oldest open utterance: a later one's words come after its final. */
    private fun onPartial(id: String, text: String) {
        if (text.isNotEmpty()) (open[id] ?: overdue[id])?.partial = text
        noteOwed()
        if (id in open && id != open.keys.first()) return
        if (waiting != null) awaitAnswer()
        if (text.isNotEmpty()) events(SpeechEvent.Partial(text))
    }

    private fun onFinal(id: String, text: String) {
        if (id.isNotEmpty() && text.isNotEmpty()) finalIds.add(id)
        overdue.remove(id)
        noteOwed()
        val utterance = open[id]
        if (utterance != null) {
            utterance.final = text
            releaseFinals()
        } else giveFinal(id, text)
    }

    /** One given up on that never had a word was a sound, and is owed none. */
    private fun noteOwed() {
        owed = open.keys + overdue.filterValues { it.partial.isNotEmpty() }.keys
    }

    override val answeredBytes: Long
        get() {
            val asked = asked
            val tells = !stream.stopped && !stream.ended && asked !== passed
            return if (tells && asked.utterances.none { it in owed }) asked.bytes else 0
        }

    private fun giveFinal(id: String, text: String) {
        if (text.isEmpty()) return
        asked.let { if (id !in it.utterances) passed = it }
        events(SpeechEvent.Final(text))
    }

    /** Reports the oldest utterances' finals, up to the first utterance still being read. */
    private fun releaseFinals() {
        while (true) {
            val (id, utterance) = open.entries.firstOrNull() ?: break
            val text = utterance.final ?: break
            open.remove(id)
            noteOwed()
            giveFinal(id, text)
        }
        if (open.values.none { it.final != null }) waiting = null
        else if (waiting == null) awaitAnswer()
    }

    private fun awaitAnswer() {
        val wait = Any()
        waiting = wait
        stream.schedule(unansweredMillis) {
            synchronized(results) {
                if (stream.ended || waiting !== wait) return@synchronized
                while (open.isNotEmpty() && open.values.first().final == null) {
                    val id = open.keys.first()
                    overdue[id] = open.remove(id)!!
                }
                waiting = null
                releaseFinals()
            }
        }
    }

    /**
     * The stream ended with utterances open. One without a final gives the words it had, which
     * unlike on the desktop show until its audio is heard again.
     */
    private fun releaseHeld() =
        synchronized(results) {
            (overdue.values + open.values)
                .map { it.final ?: it.partial }
                .filter(String::isNotEmpty)
                .forEach { events(SpeechEvent.Final(it)) }
            overdue.clear()
            open.clear()
        }

    override fun onFailure(error: Throwable, statusCode: Int?) = stream.onFailure(error, statusCode)

    override fun onClosed(code: Int, reason: String) = stream.onClosed(code, reason)

    /**
     * A provider error is retryable unless it is about sign-in or says `"retryable": false`. Its
     * code and type say what kind of failure it is.
     */
    private fun failWith(event: JsonObject) {
        val error = event["error"] as? JsonObject ?: JsonObject(emptyMap())
        val kind =
            if (event.authenticationError()) ProviderFailureKind.Authentication
            else streamedErrorKind(error)
        val retryable = error["retryable"]?.jsonPrimitive?.content
        stream.fail(
            kind,
            event.errorDetail(),
            kind != ProviderFailureKind.Authentication && retryable != "false",
        )
    }

    private fun JsonObject.errorDetail(): String {
        val error = this["error"] as? JsonObject ?: return "provider error"
        return "${error.string("code")} ${error.string("message")}".trim().take(120)
    }

    override fun sendAudio(pcm: ByteArray) = stream.sendAudio(pcm)

    private fun sendAudioMessage(pcm: ByteArray) {
        transport.sendText(
            buildJsonObject {
                put("type", JsonPrimitive("audio.append"))
                put("audio", JsonPrimitive(Base64.getEncoder().encodeToString(pcm)))
            }
                .toString(),
        )
        sentBytes += pcm.size
        pace.sent(pcm.size)
        if (cuts.endsAfter(pcm)) endUtterance()
    }

    private fun endUtterance() {
        // First, as the answer can overtake it. With no utterance begun, its final can't be told
        // from the next one's, and while ChatGPT is behind, word of the last one is still to come.
        val owed = owed
        if (owed.isNotEmpty() && pace.keepsUp) asked = Asked(sentBytes, owed)
        transport.sendText(FLUSH)
    }

    override fun stop() {
        stream.stop()
    }

    override fun cancel() = stream.cancel()
}

private fun JsonObject.string(key: String): String = this[key]?.jsonPrimitive?.content.orEmpty()

private fun JsonObject.authenticationError(): Boolean {
    val error = this["error"] as? JsonObject ?: return false
    return streamedErrorKind(error) == ProviderFailureKind.Authentication ||
        isAuthenticationError("${error.string("code")} ${error.string("message")}")
}
