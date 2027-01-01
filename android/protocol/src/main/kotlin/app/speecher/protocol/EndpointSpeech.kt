package app.speecher.protocol

import java.io.BufferedReader
import java.io.File
import java.util.UUID
import java.util.concurrent.TimeUnit
import kotlin.concurrent.thread
import kotlinx.serialization.json.Json
import kotlinx.serialization.json.JsonArray
import kotlinx.serialization.json.JsonObject
import kotlinx.serialization.json.JsonPrimitive
import okhttp3.Headers.Companion.toHeaders
import okhttp3.MediaType.Companion.toMediaType
import okhttp3.MultipartBody
import okhttp3.OkHttpClient
import okhttp3.Request
import okhttp3.RequestBody
import okio.BufferedSink
import okio.source

/**
 * The speech Custom Endpoint: an OpenAI-style audio transcriptions server the person runs or chose.
 * Fields are as typed; requests normalize them. Its API key is kept apart, encrypted.
 */
data class SpeechEndpoint(
    /** The server's origin, without the path. */
    val baseUrl: String = "",
    /** whisper.cpp's server answers on /inference. */
    val path: String = DEFAULT_SPEECH_ENDPOINT_PATH,
    val model: String = "",
) {
    /** The server's origin, or empty when none is set. */
    val server: String
        get() = endpointServerBase(baseUrl)

    val transcriptionsUrl: String
        get() {
            val path = path.trim().ifEmpty { DEFAULT_SPEECH_ENDPOINT_PATH }
            return server + if (path.startsWith('/')) path else "/$path"
        }
}

const val DEFAULT_SPEECH_ENDPOINT_PATH = "/v1/audio/transcriptions"

/** The server's origin from a URL as typed: trailing slashes and /v1 segments removed. */
fun endpointServerBase(url: String): String {
    var base = url.trim().trimEnd('/')
    while (base.endsWith("/v1")) base = base.removeSuffix("/v1").trimEnd('/')
    return base
}

/** The codes Whisper listens for. */
internal val whisperLanguages: List<String> =
    ("af am ar as az ba be bg bn bo br bs ca cs cy da de el en es et eu fa fi fo fr gl gu " +
            "haw ha he hi hr ht hu hy id is it ja jw ka kk km kn ko la lb ln lo lt lv mg mi mk " +
            "ml mn mr ms mt my ne nl nn no oc pa pl ps pt ro ru sa sd si sk sl sn so sq sr su " +
            "sv sw ta te tg th tk tl tr tt uk ur uz vi yi yo yue zh")
        .split(' ')

/**
 * The spoken languages a Custom Endpoint is offered, as codes, Automatic first. Its server is
 * unknown; most speak Whisper's languages.
 */
val endpointSpeechLanguages: List<String> = listOf(AUTOMATIC_LANGUAGE) + whisperLanguages

/** What one service is sent and how it answers; [SpeechUploadClient] does the rest. */
class SpeechUpload(
    /** Names the service in failure details. */
    val name: String,
    /** The request carrying the recording, a WAV file. Throws when the service can't take it. */
    val request: (wav: RequestBody) -> Request,
    /** What an HTTP status that isn't a success means. */
    val failureKind: (status: Int) -> ProviderFailureKind,
    /** The text in an answer that wasn't streamed, or null when it holds none. */
    val transcript: (body: String) -> String?,
)

/**
 * The upload to the speech Custom Endpoint. [prompt] goes in the OpenAI `prompt` field, left out
 * when empty, and [language] in `language`, left out for Automatic.
 */
fun endpointSpeechUpload(
    endpoint: SpeechEndpoint,
    apiKey: String,
    prompt: String,
    language: String,
) =
    SpeechUpload(
        "Speech endpoint",
        { wav ->
            val form =
                MultipartBody.Builder()
                    .setType(MultipartBody.FORM)
                    .addFormDataPart("file", "dictation.wav", wav)
            val model = endpoint.model.trim()
            if (model.isNotEmpty()) form.addFormDataPart("model", model)
            form.addFormDataPart("response_format", "json")
            if (language != AUTOMATIC_LANGUAGE) form.addFormDataPart("language", language)
            if (prompt.isNotEmpty()) form.addFormDataPart("prompt", prompt)
            // Servers that stream answer with text/event-stream; the rest ignore it.
            form.addFormDataPart("stream", "true")
            Request.Builder()
                .url(endpoint.transcriptionsUrl)
                .headers(bearer(apiKey).toHeaders())
                .post(form.build())
                .build()
        },
        ::selfHostedFailureKind,
        { jsonObject(it)?.text("text").orEmpty() },
    )

/**
 * Transcription of the whole recording by [transcribe], once [stop] is called. The recording waits
 * in a file in [cacheDir], deleted once sent or cancelled, so a long dictation does not sit in
 * memory, but for what [mayWrite] keeps off the disk. [transcribe] returns the words and reports
 * those so far as they arrive. The audio is sent once, so a failure ends the dictation, keeping any
 * text already reported.
 */
class SpeechUploadClient(
    cacheDir: File,
    private val events: (SpeechEvent) -> Unit,
    mayWrite: () -> Boolean = { true },
    private val transcribe:
        (audio: SpeechAudio, cancellation: Cancellation, onText: (String) -> Unit) -> String,
) : SpeechClient {
    /**
     * Transcription by [upload], the recording POSTed as a WAV file. A batch server sends nothing
     * while it transcribes, so [inactivityMillis] allows a long recording on a slow machine;
     * [deadlineMillis] caps a server that keeps trickling.
     */
    constructor(
        http: OkHttpClient,
        upload: SpeechUpload,
        cacheDir: File,
        events: (SpeechEvent) -> Unit,
        inactivityMillis: Long = UPLOAD_INACTIVITY_MILLIS,
        deadlineMillis: Long = UPLOAD_DEADLINE_MILLIS,
        mayWrite: () -> Boolean = { true },
    ) : this(
        cacheDir,
        events,
        mayWrite,
        { audio, cancellation, onText ->
            sendUpload(
                http,
                upload,
                wavBody(audio),
                cancellation,
                inactivityMillis,
                deadlineMillis,
                onText,
            )
        },
    )

    /** Used only under its own lock until [stopped]. */
    private val recording = SpeechAudio(newRecording(cacheDir), mayWrite = mayWrite)
    private val cancellation = Cancellation()
    private var stopped = false
    @Volatile private var cancelled = false

    override fun sendAudio(pcm: ByteArray) {
        synchronized(recording) { if (!stopped) recording.add(pcm) }
    }

    override fun stop() {
        if (!endRecording()) return
        thread(isDaemon = true, name = "speech-endpoint") {
            try {
                finish()
            } finally {
                recording.delete()
            }
        }
    }

    override fun cancel() {
        cancelled = true
        cancellation.cancel()
        // Once stopped, the upload deletes the recording as it ends.
        if (endRecording()) recording.delete()
    }

    /** Ends the recording; false when it had ended already. */
    private fun endRecording(): Boolean =
        synchronized(recording) { !stopped.also { stopped = true } }

    private fun finish() {
        if (recording.bytes == 0L) {
            emit(SpeechEvent.Completed)
            return
        }
        var heard = ""
        try {
            val text =
                transcribe(recording, cancellation) {
                        heard = it
                        emit(SpeechEvent.Partial(it))
                    }
                    .trim()
            if (text.isNotEmpty()) emit(SpeechEvent.Final(text))
            emit(SpeechEvent.Completed)
        } catch (error: Exception) {
            // Text the stream already produced is the dictation, cut short; the audio is not sent
            // again, so keep what arrived.
            if (heard.isNotBlank()) emit(SpeechEvent.Final(heard.trim()))
            emit(SpeechEvent.Failed(failureKind(error), error.message.orEmpty()))
        }
    }

    private fun emit(event: SpeechEvent) {
        if (!cancelled) events(event)
    }
}

internal const val UPLOAD_INACTIVITY_MILLIS = 60_000L

internal const val UPLOAD_DEADLINE_MILLIS = 300_000L

/** Sends [wav] as [upload] has it, and returns the words the service answers with. */
internal fun sendUpload(
    http: OkHttpClient,
    upload: SpeechUpload,
    wav: RequestBody,
    cancellation: Cancellation,
    inactivityMillis: Long = UPLOAD_INACTIVITY_MILLIS,
    deadlineMillis: Long = UPLOAD_DEADLINE_MILLIS,
    onText: (String) -> Unit = {},
): String {
    val call =
        serverHttp(http)
            .newBuilder()
            .readTimeout(inactivityMillis, TimeUnit.MILLISECONDS)
            .build()
            .newCall(upload.request(wav))
    val deadline = System.nanoTime() + TimeUnit.MILLISECONDS.toNanos(deadlineMillis)
    return cancellation.request(call::cancel, deadline) {
        call.execute().use { response ->
            if (!response.isSuccessful)
                throw ProviderFailure(
                    upload.failureKind(response.code),
                    "${upload.name} failed with HTTP ${response.code}",
                    response.code,
                )
            if (response.header("Content-Type").orEmpty().startsWith("text/event-stream"))
                readStream(upload.name, response.body.charStream().buffered(), onText)
            else
                upload.transcript(response.body.string())
                    ?: throw ProviderFailure(
                        ProviderFailureKind.InvalidResult,
                        "${upload.name}'s answer held no transcript",
                    )
        }
    }
}

/**
 * `transcript.text.delta` events carry pieces, `transcript.text.done` the whole. Speaches before
 * 0.9 sends untyped `{"text": …}` events, one per segment.
 */
private fun readStream(
    service: String,
    reader: BufferedReader,
    onText: (String) -> Unit,
): String {
    val streamed = StringBuilder()
    var done = ""
    forEachServerSentEvent(reader) { name, data ->
        val event = jsonObject(data) ?: JsonObject(emptyMap())
        val type = event.string("type") ?: name
        if (type == "error" || name == "error")
            throw ProviderFailure(
                streamedErrorKind(event["error"] as? JsonObject ?: JsonObject(emptyMap())),
                "$service streamed an error",
            )
        val piece =
            when (type) {
                "transcript.text.delta" -> event.text("delta")
                "" -> spacedSegment(streamed, event.text("text").trim())
                "transcript.text.done" -> {
                    done = event.text("text")
                    ""
                }
                else -> ""
            }
        if (piece.isNotEmpty()) onText(streamed.append(piece).toString())
    }
    return done.ifEmpty { streamed.toString() }
}

/** Directories whose recordings left by a process that died mid-dictation are deleted. */
private val clearedDirs = mutableSetOf<File>()

/**
 * A file for a new recording in [cacheDir]. The first in each directory in a process deletes the
 * recordings a dead process left there; no recording of this process exists yet.
 */
private fun newRecording(cacheDir: File): File {
    synchronized(clearedDirs) {
        if (clearedDirs.add(cacheDir))
            cacheDir
                .listFiles { file -> file.name.startsWith(RECORDING_PREFIX) }
                ?.forEach { it.delete() }
    }
    return File(cacheDir, "$RECORDING_PREFIX${UUID.randomUUID()}.pcm")
}

private const val RECORDING_PREFIX = "speech-endpoint"

/** [audio], 16 kHz mono PCM16, as a WAV file, read from where it is as it is sent. */
private fun wavBody(audio: SpeechAudio): RequestBody =
    object : RequestBody() {
        override fun contentType() = "audio/wav".toMediaType()

        override fun contentLength() = WAV_HEADER_BYTES + audio.bytes

        override fun writeTo(sink: BufferedSink) {
            sink.write(wavHeaderPcm16Mono(audio.bytes.toInt(), 16000))
            audio.open().source().use(sink::writeAll)
        }
    }

/** Calls [onEvent] with each complete event's name and data; an unfinished last one is dropped. */
private fun forEachServerSentEvent(reader: BufferedReader, onEvent: (String, String) -> Unit) {
    var name = ""
    val data = StringBuilder()
    while (true) {
        val line = reader.readLine() ?: return
        when {
            line.isEmpty() -> {
                onEvent(name, data.toString())
                name = ""
                data.clear()
            }
            line.startsWith("event:") -> name = line.substringAfter(':').trim()
            line.startsWith("data:") -> data.append(line.substringAfter(':').trim())
        }
    }
}

/**
 * A trimmed segment as it follows [text]: after a space, the way Whisper spaces segments, except
 * next to a script written without spaces between words.
 */
internal fun spacedSegment(text: CharSequence, segment: String): String =
    if (
        text.isEmpty() ||
            segment.isEmpty() ||
            firstLetterWrittenWithoutSpaces(text.codePoints().toArray().reversed()) ||
            firstLetterWrittenWithoutSpaces(segment.codePoints().toArray().asList())
    )
        segment
    else " $segment"

/**
 * Whether the first character with a script of its own, past punctuation and digits, is in a script
 * written without spaces between words.
 */
private fun firstLetterWrittenWithoutSpaces(codePoints: List<Int>): Boolean =
    codePoints
        .map(Character.UnicodeScript::of)
        .firstOrNull { it !in sharedScripts }
        ?.let { it in scriptsWithoutSpaces } == true

private val sharedScripts =
    setOf(
        Character.UnicodeScript.COMMON,
        Character.UnicodeScript.INHERITED,
        Character.UnicodeScript.UNKNOWN,
    )

private val scriptsWithoutSpaces =
    setOf(
        Character.UnicodeScript.HAN,
        Character.UnicodeScript.HIRAGANA,
        Character.UnicodeScript.KATAKANA,
        Character.UnicodeScript.THAI,
        Character.UnicodeScript.LAO,
        Character.UnicodeScript.KHMER,
        Character.UnicodeScript.MYANMAR,
        Character.UnicodeScript.TIBETAN,
    )

/** The answer to Test connection. */
data class EndpointCheck(
    val ok: Boolean,
    /** One line a person can act on. */
    val message: String,
    /** The server's models, for the model picker; empty when it lists none. */
    val models: List<String> = emptyList(),
)

/** Tests the speech Custom Endpoint by its model listing. Blocking, a few seconds at most. */
fun checkSpeechEndpoint(
    http: OkHttpClient,
    endpoint: SpeechEndpoint,
    apiKey: String,
): EndpointCheck {
    val server = endpoint.server
    if (server.isEmpty()) return EndpointCheck(false, "Enter the server URL.")
    return checkModelListing(http, "$server/v1/models", bearer(apiKey), server)
}

/**
 * Asks for the model listing at [url] with [headers] and says what the answer means for [server]:
 * unreachable, a refused key, or connected, with the models it lists. Blocking, five seconds at
 * most.
 */
fun checkModelListing(
    http: OkHttpClient,
    url: String,
    headers: Map<String, String>,
    server: String,
): EndpointCheck {
    val (status, body) =
        try {
            checkAnswer(http, Request.Builder().url(url).headers(headers.toHeaders()).build())
        } catch (error: Exception) {
            return EndpointCheck(false, "Could not reach $server: ${error.message}")
        }
    if (status == 401 || status == 403)
        return EndpointCheck(false, "The server refused the API key (HTTP $status).")
    val models = if (status == 200) modelIdsFromListing(body) else emptyList()
    if (models.isEmpty())
        return EndpointCheck(true, "Connected. The server does not list its models; type one.")
    return EndpointCheck(true, "Connected. Models available: ${models.size}.", models)
}

/** A connection test's answer to [request], as its status and body, within five seconds. */
internal fun checkAnswer(http: OkHttpClient, request: Request): Pair<Int, String> =
    serverHttp(http)
        .newBuilder()
        .callTimeout(5, TimeUnit.SECONDS)
        .build()
        .newCall(request)
        .execute()
        .use { it.code to it.body.string() }

/**
 * Model ids from an OpenAI-style `{"data":[{"id":..}]}` or Ollama-style `{"models":[{"name":..}]}`
 * listing.
 */
fun modelIdsFromListing(body: String): List<String> {
    val listing = jsonObject(body) ?: return emptyList()
    fun ids(key: String, field: String) =
        (listing[key] as? JsonArray).orEmpty().map { (it as? JsonObject)?.text(field).orEmpty() }
    return (ids("data", "id") + ids("models", "name")).filter(String::isNotEmpty)
}

/** The Authorization header for an optional API key. */
fun bearer(apiKey: String): Map<String, String> =
    if (apiKey.isEmpty()) emptyMap() else mapOf("Authorization" to "Bearer $apiKey")

/**
 * Requests to a server the person chose stay on it: a redirect is answered, not followed, so
 * neither the key nor the audio goes anywhere else.
 */
private fun serverHttp(http: OkHttpClient): OkHttpClient =
    http.newBuilder().followRedirects(false).build()

internal fun jsonObject(text: String): JsonObject? = runCatching {
    Json.parseToJsonElement(text) as? JsonObject
}
    .getOrNull()

private fun JsonObject.string(key: String): String? =
    (this[key] as? JsonPrimitive)?.takeIf { it.isString }?.content

private fun JsonObject.text(key: String): String = string(key).orEmpty()
