package app.speecher.protocol

import java.io.ByteArrayOutputStream
import java.io.InputStream
import java.util.UUID
import kotlinx.serialization.Serializable
import kotlinx.serialization.json.JsonArray
import kotlinx.serialization.json.JsonElement
import kotlinx.serialization.json.JsonObject
import kotlinx.serialization.json.JsonPrimitive
import kotlinx.serialization.json.add
import kotlinx.serialization.json.addJsonObject
import kotlinx.serialization.json.buildJsonObject
import kotlinx.serialization.json.put
import kotlinx.serialization.json.putJsonArray
import kotlinx.serialization.json.putJsonObject
import okhttp3.MediaType.Companion.toMediaType
import okhttp3.OkHttpClient
import okhttp3.Request
import okhttp3.RequestBody
import okhttp3.RequestBody.Companion.toRequestBody

// Gemini through a Google account, as CLI Proxy API's Antigravity provider does it: Cloud Code
// finds the account's project and models and cleans up, and AI Code transcribes.

const val CLOUD_CODE_BASE = "https://daily-cloudcode-pa.googleapis.com"

// The endpoint Antigravity's own dictation calls, read from its CLI rather than from CLI Proxy API,
// which doesn't transcribe. Its version and headers are kept here and in geminiSpeechUpload alone.
// It takes the sign-in's ordinary token, and refuses one that names the account's project.
const val AI_CODE_BASE = "https://aicode.googleapis.com"
private const val TRANSCRIBE_PATH = "/v1alpha/remote:transcribeAudio"

/** The release CLI Proxy API names when it can't look up a newer one; old ones are refused. */
internal const val ANTIGRAVITY_USER_AGENT =
    "antigravity/hub/2.43.1 (aidev_client; os_type=darwin; arch=arm64; cl=1051944599)"

/** The desktop's kGeminiModel. */
const val GEMINI_MODEL = "gemini-helium"

/**
 * The most audio one transcription takes, 120 s of 16 kHz mono PCM16. Google answers HTTP 400 past
 * about 4 MB.
 */
private const val LONGEST_TRANSCRIPTION_BYTES = 120 * 32_000

private const val PROJECT_POLL_MILLIS = 1_000L
private const val MOST_PROJECT_POLLS = 30

/** A request to Cloud Code, with [body] or to read an operation without one. */
private fun cloudCodeRequest(tokens: OAuthTokens, url: String, body: JsonObject?): Request {
    val request =
        Request.Builder()
            .url(url)
            .header("Authorization", "Bearer ${tokens.accessToken}")
            .header("User-Agent", ANTIGRAVITY_USER_AGENT)
            .accountTrack(tokens)
    if (body != null)
        request.post(
            body.toString().toByteArray().toRequestBody("application/json".toMediaType()),
        )
    return request.build()
}

/** The header the newer client's requests carry, as CLI Proxy API sends it. */
private fun Request.Builder.accountTrack(tokens: OAuthTokens): Request.Builder {
    if (tokens.unifiedClient)
        header("X-Aicode-Account-Track", if (tokens.businessTrack) "business" else "consumer")
    return this
}

/**
 * Google answers 401 for a sign-in it rejects; 403 is for what the account may not use, and 404 for
 * a model it doesn't have.
 */
internal fun geminiFailureKind(status: Int): ProviderFailureKind =
    if (status == 403) ProviderFailureKind.Unavailable else selfHostedFailureKind(status)

private fun cloudCodeAnswer(http: OkHttpClient, request: Request): JsonObject =
    http.newCall(request).execute().use { response ->
        if (!response.isSuccessful)
            throw ProviderFailure(
                geminiFailureKind(response.code),
                "Cloud Code failed with HTTP ${response.code}",
                response.code,
            )
        jsonObject(response.body.string())
            ?: throw ProviderFailure(
                ProviderFailureKind.InvalidResult,
                "Cloud Code answered with invalid JSON",
            )
    }

/** The account's Google Cloud project, made for it when it has none. Blocks until it is there. */
fun geminiProject(
    http: OkHttpClient,
    tokens: OAuthTokens,
    base: String = CLOUD_CODE_BASE,
    pause: (Long) -> Unit = Thread::sleep,
): String {
    val metadata = buildJsonObject { put("ideType", "ANTIGRAVITY") }
    fun ask(path: String, body: JsonObject?) =
        cloudCodeAnswer(http, cloudCodeRequest(tokens, "$base/v1internal$path", body))
    val account =
        ask(
            ":loadCodeAssist",
            buildJsonObject {
                put("metadata", metadata)
                put("mode", "FULL_ELIGIBILITY_CHECK")
            },
        )
    projectIn(account)?.let {
        return it
    }
    val tier = tierOf(account) ?: throw noProject()
    var operation =
        ask(
            ":onboardUser",
            buildJsonObject {
                put("tierId", tier)
                put("metadata", metadata)
            },
        )
    val name = operation.text("name").removePrefix("v1internal/")
    repeat(MOST_PROJECT_POLLS) {
        if (operation["done"] == JsonPrimitive(true))
            return (operation["response"] as? JsonObject)?.let(::projectIn) ?: throw noProject()
        if (name.isEmpty()) throw noProject()
        pause(PROJECT_POLL_MILLIS)
        operation = ask("/$name", null)
    }
    throw noProject()
}

private fun noProject() =
    ProviderFailure(
        ProviderFailureKind.Unavailable,
        "Google has no Gemini project for this account",
    )

/** The project an answer names, as an id or an object holding one. */
private fun projectIn(answer: JsonObject): String? {
    val key = "cloudaicompanionProject"
    return geminiProjectId((answer[key] as? JsonObject)?.text("id") ?: answer.text(key))
}

private val PROJECT = Regex("""(?i) *(?:projects/)?([^/\p{Z}\p{Cc}]+) *""")
private val PLACEHOLDER_PROJECTS =
    setOf("outside-of-project", "default-cli-project", "agy-sobi-project")

/**
 * [raw] as a bare project id, as CLI Proxy API reads one, or null for none or a placeholder a tool
 * wrote in its place.
 */
internal fun geminiProjectId(raw: String): String? =
    PROJECT.matchEntire(raw)?.groupValues?.get(1)?.takeUnless {
        it.lowercase() in PLACEHOLDER_PROJECTS
    }

/** The plan to make a project under: the one paid for, the current one, or the default. */
private fun tierOf(account: JsonObject): String? {
    fun id(tier: JsonElement?) = (tier as? JsonObject)?.text("id")?.ifEmpty { null }
    return id(account["paidTier"])
        ?: id(account["currentTier"])
        ?: id(
            (account["allowedTiers"] as? JsonArray)?.firstOrNull {
                (it as? JsonObject)?.get("isDefault") == JsonPrimitive(true)
            },
        )
}

/** A model the account can clean up with. [flash] marks Google's choice of fast model. */
@Serializable data class GeminiModel(val id: String, val name: String, val flash: Boolean = false)

/**
 * The text models the account can use, by name. Its image and transcription models are left out, as
 * are those without a name, Antigravity's own.
 */
fun geminiModels(
    http: OkHttpClient,
    tokens: OAuthTokens,
    base: String = CLOUD_CODE_BASE,
): List<GeminiModel> {
    val catalog =
        cloudCodeAnswer(
            http,
            cloudCodeRequest(
                tokens,
                "$base/v1internal:fetchAvailableModels",
                buildJsonObject { put("project", tokens.projectId) },
            ),
        )
    fun ids(list: JsonElement?) =
        (list as? JsonArray).orEmpty().map { (it as? JsonPrimitive)?.content.orEmpty() }.toSet()
    val unfit = ids(catalog["audioTranscriptionModelIds"]) + ids(catalog["imageGenerationModelIds"])
    val flash = ids((catalog["tieredModelIds"] as? JsonObject)?.get("flash"))
    val models =
        (catalog["models"] as? JsonObject).orEmpty().mapNotNull { (id, details) ->
            val model = details as? JsonObject ?: return@mapNotNull null
            val name = model.text("displayName")
            if (name.isEmpty() || hidden(model) || id in unfit) return@mapNotNull null
            GeminiModel(id, name, id in flash)
        }
    // Thinking levels of one model may share its name.
    val names = models.groupingBy { it.name }.eachCount()
    return models
        .map { if (names[it.name] == 1) it else it.copy(name = "${it.name} (${it.id})") }
        .sortedBy { it.name.lowercase() }
}

/** Switched off or Google's own, as CLI Proxy API reads the catalog. */
private fun hidden(model: JsonObject): Boolean =
    listOf("disabled", "isInternal").any { model[it] == JsonPrimitive(true) }

/** A model as a request asks for it; an empty [thinkingLevel] leaves that to the id. */
data class GeminiModelRequest(val id: String, val thinkingLevel: String = "")

private val NAMED_LEVELS = listOf("low", "medium", "high")

/**
 * What to ask for when [chosen] was picked, given what the account has. Google names a model with
 * its thinking level, which the choice may leave out for the quickest. The default, [GEMINI_MODEL],
 * thinks as little as it can, and an account without it gets Google's fast model. The desktop's
 * AntigravityApi::modelRequest.
 */
fun geminiModelRequest(chosen: String, available: List<GeminiModel>): GeminiModelRequest {
    fun asked(id: String) =
        GeminiModelRequest(id, id.substringAfterLast('-').takeIf { it in NAMED_LEVELS }.orEmpty())
    val ids = available.map { it.id }
    if (chosen in ids) return asked(chosen)
    val leastThinking = if (chosen == GEMINI_MODEL) "minimal" else ""
    (NAMED_LEVELS + listOf("tiered", "xhigh"))
        .map { "$chosen-$it" }
        .firstOrNull { it in ids }
        ?.let {
            return if (leastThinking.isEmpty()) asked(it) else GeminiModelRequest(it, leastThinking)
        }
    if (chosen != GEMINI_MODEL) return asked(chosen)
    return available.firstOrNull { it.flash }?.let { asked(it.id) }
        ?: GeminiModelRequest("$GEMINI_MODEL-low", leastThinking)
}

/**
 * Streams [message] through [model], after [instructions], with the screenshot when there is one.
 */
internal fun geminiRefinementRequest(
    tokens: OAuthTokens,
    model: String,
    thinkingLevel: String,
    instructions: String,
    message: String,
    screenshotJpeg: String?,
    base: String,
): Request {
    val claude = "claude" in model
    val conversation = UUID.randomUUID().toString()
    val trajectory = UUID.randomUUID().toString()
    val request = buildJsonObject {
        putJsonArray("contents") {
            addJsonObject {
                put("role", "user")
                putJsonArray("parts") {
                    addJsonObject { put("text", message) }
                    if (screenshotJpeg != null)
                        addJsonObject {
                            putJsonObject("inlineData") {
                                put("mimeType", SCREENSHOT_MEDIA_TYPE)
                                put("data", screenshotJpeg)
                            }
                        }
                }
            }
        }
        putJsonObject("systemInstruction") {
            put("role", "user")
            putJsonArray("parts") { addJsonObject { put("text", instructions) } }
        }
        putJsonObject("labels") {
            put("cascade_id", conversation)
            put("last_step_index", "0")
            put("request_id", "$trajectory-0")
            put("root_cascade_id", conversation)
            put("trajectory_id", trajectory)
            put("used_claude", "$claude")
            put("used_claude_conservative", "$claude")
            put("used_non_gemini_model", "${"gemini" !in model}")
        }
        put("sessionId", sessionId(conversation))
        if (thinkingLevel.isNotEmpty())
            putJsonObject("generationConfig") {
                putJsonObject("thinkingConfig") { put("thinkingLevel", thinkingLevel) }
            }
        if (claude)
            putJsonObject("toolConfig") {
                putJsonObject("functionCallingConfig") { put("mode", "VALIDATED") }
            }
    }
    val body = buildJsonObject {
        put("project", tokens.projectId)
        put("requestId", "agent/$conversation/${System.currentTimeMillis()}/$trajectory/1")
        put("request", request)
        put("model", model)
        put("userAgent", "antigravity")
        put("requestType", "agent")
    }
    return cloudCodeRequest(tokens, "$base/v1internal:streamGenerateContent?alt=sse", body)
}

/** The conversation's 64-bit FNV-1a hash as a signed number, Antigravity's session id. */
internal fun sessionId(conversation: String): String =
    conversation
        .toByteArray()
        .fold(-0x340d631b7bdddcdbL) { hash, byte ->
            (hash xor (byte.toLong() and 0xff)) * 0x100000001b3L
        }
        .toString()

/** Adds a streamed chunk's words to [output]; true once the answer is complete. */
internal fun appendGeminiChunk(chunk: JsonObject, output: StringBuilder): Boolean {
    (chunk["error"] as? JsonObject)?.let {
        throw ProviderFailure(streamedErrorKind(it), "Gemini streamed an error")
    }
    val response = chunk["response"] as? JsonObject
    val candidate =
        (response?.get("candidates") as? JsonArray)?.firstOrNull() as? JsonObject ?: return false
    val parts = (candidate["content"] as? JsonObject)?.get("parts") as? JsonArray
    parts.orEmpty().forEach {
        val part = it as? JsonObject
        if (part != null && part["thought"] != JsonPrimitive(true)) output.append(part.text("text"))
    }
    val reason = candidate.text("finishReason")
    if (reason.isNotEmpty() && reason != "STOP")
        throw ProviderFailure(
            ProviderFailureKind.InvalidResult,
            "Gemini stopped before finishing: $reason",
        )
    return reason == "STOP"
}

/**
 * The words Antigravity's transcription hears in [audio], 16 kHz mono PCM16. One longer than a
 * request takes goes in several, one after another, cut at its pauses. [terms] are [speechTerms]'.
 * Blocks until the last answer.
 */
fun transcribeWithGemini(
    http: OkHttpClient,
    tokens: OAuthTokens,
    audio: SpeechAudio,
    terms: List<String>,
    language: String,
    base: String,
    cancellation: Cancellation,
): String {
    val upload = geminiSpeechUpload(tokens, language, terms, base)
    val text = StringBuilder()
    audio.open().use { pcm ->
        for (run in runsAtPauses(pcm, LONGEST_TRANSCRIPTION_BYTES)) {
            // The service makes up a sentence for the zeros a muted microphone sends.
            if (run.all { it == 0.toByte() }) continue
            val wav = wavFromPcm16Mono(run, 16000).toRequestBody("audio/wav".toMediaType())
            text.append(spacedSegment(text, sendUpload(http, upload, wav, cancellation).trim()))
        }
    }
    return text.toString()
}

/** [audio] in runs no longer than [longest] bytes, each ending at a pause. */
private fun runsAtPauses(audio: InputStream, longest: Int): Sequence<ByteArray> = sequence {
    val cuts = UtteranceCuts()
    val run = ByteArrayOutputStream()
    val utterance = ByteArrayOutputStream()
    val chunk = ByteArray(SPEECH_CHUNK_BYTES)
    do {
        var filled = 0
        while (filled < chunk.size) {
            val count = audio.read(chunk, filled, chunk.size - filled)
            if (count < 0) break
            filled += count
        }
        val heard = chunk.copyOf(filled)
        utterance.write(heard)
        if (cuts.endsAfter(heard) || filled < chunk.size) {
            if (run.size() > 0 && run.size() + utterance.size() > longest) {
                yield(run.toByteArray())
                run.reset()
            }
            utterance.writeTo(run)
            utterance.reset()
        }
    } while (filled == chunk.size)
    if (run.size() > 0) yield(run.toByteArray())
}

/** One request to Antigravity's transcription. */
internal fun geminiSpeechUpload(
    tokens: OAuthTokens,
    language: String,
    terms: List<String>,
    base: String = AI_CODE_BASE,
) =
    SpeechUpload(
        "Gemini",
        { wav ->
            Request.Builder()
                .url(base + TRANSCRIBE_PATH)
                .header("Authorization", "Bearer ${tokens.accessToken}")
                .header("User-Agent", ANTIGRAVITY_USER_AGENT)
                .post(transcribeBody(wav, language, terms))
                .build()
        },
        ::geminiFailureKind,
        // An answer leaves out an empty text, for no words heard.
        { body -> jsonObject(body)?.text("text") },
    )

private fun transcribeBody(wav: RequestBody, language: String, terms: List<String>): RequestBody {
    val fields = buildJsonObject {
        put("mimeType", "audio/wav")
        if (language != AUTOMATIC_LANGUAGE) putJsonArray("languageCodes") { add(language) }
        put("mode", "TRANSCRIPTION_MODE_VERBATIM")
        if (terms.isNotEmpty())
            putJsonArray("contexts") {
                addJsonObject {
                    put("target", "vocabulary")
                    put("text", terms.joinToString(", "))
                }
            }
    }
    return Base64WavBody("{\"audio\":\"", wav, "\",${fields.toString().drop(1)}")
}

private fun JsonObject.text(key: String): String =
    (this[key] as? JsonPrimitive)?.takeIf { it.isString }?.content.orEmpty()
