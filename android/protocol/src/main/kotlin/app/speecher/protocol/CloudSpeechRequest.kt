package app.speecher.protocol

import java.io.IOException
import kotlinx.serialization.json.JsonArray
import kotlinx.serialization.json.JsonElement
import kotlinx.serialization.json.JsonObject
import kotlinx.serialization.json.JsonPrimitive
import okhttp3.MediaType.Companion.toMediaType
import okhttp3.MultipartBody
import okhttp3.OkHttpClient
import okhttp3.Request
import okhttp3.RequestBody
import okhttp3.RequestBody.Companion.toRequestBody
import okio.Buffer
import okio.BufferedSink

// The desktop's src/providers/CloudSpeechRequest.cpp.

/**
 * One dictation's upload to [service], as its row describes it, for a [SpeechUploadClient]. [terms]
 * are [speechTerms]', cut here to what the service takes. Fails as Unavailable when
 * [cloudSpeechProblem] stops the service. A recording longer than the service takes fails as
 * TooLong without being sent, or once the service says so where it names no limit.
 */
fun cloudSpeechUpload(
    service: CloudSpeechService,
    choice: CloudSpeechChoice,
    apiKey: String,
    terms: List<String>,
    language: String,
): SpeechUpload {
    cloudSpeechProblem(service, choice, apiKey)?.let {
        throw ProviderFailure(ProviderFailureKind.Unavailable, it)
    }
    val fields = fields(service, choice, cloudVocabularyTerms(service, terms), language)
    val target = authorized(service, choice, apiKey, service.path)
    return SpeechUpload(
        service.label,
        { wav -> uploadRequest(service, target, fields, wav) },
        { if (it == 413) ProviderFailureKind.TooLong else failureKindForHttpStatus(it) },
        { transcriptAt(service.textPath, it) },
    )
}

/** A request to [path] on the service's origin, carrying the key as the service takes it. */
private fun authorized(
    service: CloudSpeechService,
    choice: CloudSpeechChoice,
    apiKey: String,
    path: String,
): Request =
    Request.Builder()
        .url(cloudSpeechOrigin(service, choice) + path)
        .header(service.authHeader, service.authPrefix + apiKey.trim())
        .build()

/** A field's name or JSON path, and its value; an array is a repeated field, or a JSON array. */
private typealias Field = Pair<String, JsonElement>

/** What the upload carries besides the audio, in the order a form sends it. */
private fun fields(
    service: CloudSpeechService,
    choice: CloudSpeechChoice,
    terms: List<String>,
    language: String,
): List<Field> = buildList {
    val model = choice.model.trim().ifEmpty { service.defaultModel }
    service.modelField?.let { add(it to JsonPrimitive(model)) }
    val detect =
        language == AUTOMATIC_LANGUAGE || service.twoLetterLanguages && language.length != 2
    if (detect) service.automatic?.let { (field, value) -> add(field to JsonPrimitive(value)) }
    else {
        val code = JsonPrimitive(language)
        add(service.languageField to if (service.languageAsList) JsonArray(listOf(code)) else code)
    }
    if (terms.isEmpty()) return@buildList
    if (service.vocabulary == CloudVocabulary.Prompt)
        add("prompt" to JsonPrimitive(terms.joinToString(", ")))
    else {
        val key = service.vocabularyObjectKey
        val values = terms.map(::JsonPrimitive)
        add(
            service.vocabularyField to
                JsonArray(if (key == null) values else values.map { JsonObject(mapOf(key to it)) }),
        )
    }
}

private fun uploadRequest(
    service: CloudSpeechService,
    target: Request,
    fields: List<Field>,
    wav: RequestBody,
): Request {
    val body =
        when (val shape = service.shape) {
            is CloudRequestShape.Multipart -> {
                val audio = MultipartBody.Part.createFormData("file", WAV_FILE_NAME, wav)
                val form = MultipartBody.Builder().setType(MultipartBody.FORM)
                if (!shape.fileLast) form.addPart(audio)
                fields.texts().forEach { (name, value) -> form.addFormDataPart(name, value) }
                if (shape.fileLast) form.addPart(audio)
                form.build()
            }
            is CloudRequestShape.AudioWithConfig ->
                MultipartBody.Builder()
                    .setType(MultipartBody.FORM)
                    .addFormDataPart(shape.filePart, WAV_FILE_NAME, wav)
                    .addFormDataPart(
                        shape.configPart,
                        null,
                        shape.template
                            .with(fields)
                            .toString()
                            .toByteArray()
                            .toRequestBody(shape.configContentType?.toMediaType()),
                    )
                    .build()
            CloudRequestShape.RawAudio -> wav
            // The fields, a model at least, follow the audio in the one object.
            CloudRequestShape.Base64Json ->
                Base64WavBody(
                    "{\"input\":[{\"type\":\"audio\",\"mime_type\":\"audio/wav\",\"data\":\"",
                    wav,
                    "\"}],${JsonObject(emptyMap()).with(fields).toString().drop(1)}",
                )
        }
    // A service names its limit for the file, or for the whole body where the file is part of it.
    val size = (if (body is Base64WavBody) body else wav).contentLength()
    val pcmBytes = wav.contentLength() - WAV_HEADER_BYTES
    val limit =
        when {
            service.maxRequestBytes != null && size > service.maxRequestBytes ->
                "${service.maxRequestBytes / 1_000_000} MB"
            service.maxAudioMinutes != null &&
                pcmBytes > service.maxAudioMinutes * PCM_BYTES_PER_MINUTE ->
                "${service.maxAudioMinutes} minutes"
            else -> null
        }
    if (limit != null)
        throw ProviderFailure(
            ProviderFailureKind.TooLong,
            "${service.label} failed: the dictation is too long for one request, which takes at " +
                "most $limit",
        )
    val url = target.url.newBuilder()
    if (service.shape == CloudRequestShape.RawAudio)
        fields.texts().forEach { (name, value) -> url.addQueryParameter(name, value) }
    return target.newBuilder().url(url.build()).post(body).build()
}

/** Each field as text, an array's once per value. */
private fun List<Field>.texts(): List<Pair<String, String>> = flatMap { (name, value) ->
    (value as? JsonArray ?: listOf(value)).map { name to (it as JsonPrimitive).content }
}

/** With every field set at its dotted path, making the objects on the way. */
private fun JsonObject.with(fields: List<Field>): JsonObject =
    fields.fold(this) { json, (path, value) -> json.with(path, value) }

private fun JsonObject.with(path: String, value: JsonElement): JsonObject {
    val key = path.substringBefore('.')
    if (key == path) return JsonObject(this + (key to value))
    val child = this[key] as? JsonObject ?: JsonObject(emptyMap())
    return JsonObject(this + (key to child.with(path.substringAfter('.'), value)))
}

/** JSON that carries [wav] in base64, encoded as it is sent, between [before] and [after]. */
internal class Base64WavBody(before: String, private val wav: RequestBody, after: String) :
    RequestBody() {
    private val before = before.encodeToByteArray()
    private val after = after.encodeToByteArray()

    override fun contentType() = "application/json".toMediaType()

    override fun contentLength() = before.size + (wav.contentLength() + 2) / 3 * 4 + after.size

    override fun writeTo(sink: BufferedSink) {
        sink.write(before)
        val audio = Buffer().also(wav::writeTo)
        // Whole groups of three bytes, so only the end is padded.
        while (!audio.exhausted()) sink.writeUtf8(
            audio.readByteString(minOf(audio.size, 3 * 8192L)).base64(),
        )
        sink.write(after)
    }
}

/**
 * The text at the dotted [path] of a JSON answer, or null when it holds none. Only the last list on
 * the way may be empty, for no words heard.
 */
private fun transcriptAt(path: String, body: String): String? {
    var value: JsonElement = jsonObject(body) ?: return null
    val steps = path.split('.')
    val lastList = steps.indexOfLast { it.toIntOrNull() != null }
    steps.forEachIndexed { at, step ->
        val index = step.toIntOrNull()
        val list = value as? JsonArray
        if (at == lastList && list?.isEmpty() == true) return ""
        value =
            (if (index == null) (value as? JsonObject)?.get(step) else list?.getOrNull(index))
                ?: return null
    }
    return (value as? JsonPrimitive)?.takeIf { it.isString }?.content
}

/**
 * Test connection: one request that proves the key without audio, or with a quarter second of
 * silence for a service that has none. Connected only on a success, with the service's speech
 * models where it lists them. Blocking, a few seconds at most.
 */
fun checkCloudSpeechService(
    http: OkHttpClient,
    service: CloudSpeechService,
    choice: CloudSpeechChoice,
    apiKey: String,
): EndpointCheck {
    cloudSpeechProblem(service, choice, apiKey)?.let {
        return EndpointCheck(false, it)
    }
    fun get(path: String) = checkAnswer(http, authorized(service, choice, apiKey, path))
    val (status, body) =
        try {
            if (service.checkPath != null) get(service.checkPath)
            else {
                val silence = wavFromPcm16Mono(ByteArray(8000), 16000)
                val upload =
                    cloudSpeechUpload(
                        service,
                        choice,
                        apiKey,
                        emptyList(),
                        AUTOMATIC_LANGUAGE,
                    )
                checkAnswer(http, upload.request(silence.toRequestBody("audio/wav".toMediaType())))
            }
        } catch (error: IOException) {
            return EndpointCheck(false, "Could not reach ${service.label}: ${error.message}")
        }
    if (status == 401 || status == 403)
        return EndpointCheck(false, "${service.label} refused the API key (HTTP $status).")
    if (status !in 200..299) {
        // Its words may quote the key.
        val reason =
            serverErrorMessage(body)?.let { ": ${it.replace(apiKey.trim(), "•••")}" } ?: "."
        return EndpointCheck(false, "${service.label} answered HTTP $status$reason")
    }
    val listing =
        when (service.modelsPath) {
            null -> ""
            service.checkPath -> body
            else ->
                try {
                    get(service.modelsPath).takeIf { (code) -> code in 200..299 }?.second.orEmpty()
                } catch (_: IOException) {
                    ""
                }
        }
    val models =
        modelIdsFromListing(listing)
            .map { it.removePrefix(service.modelPrefix) }
            .filter { id ->
                !streamsOnly(id) &&
                    (service.modelsFilter.isEmpty() ||
                        service.modelsFilter.any { id.contains(it, ignoreCase = true) })
            }
    if (models.isEmpty()) return EndpointCheck(true, "Connected.")
    return EndpointCheck(true, "Connected. Models available: ${models.size}.", models)
}

/** A listed model that only streams over a socket, so it takes no file. */
private fun streamsOnly(model: String): Boolean =
    model.lowercase().split('-', '_', '/', '.', ':').any { it == "realtime" || it == "live" }

/** What a service's error [body] says went wrong, or null when it doesn't. */
private fun serverErrorMessage(body: String): String? {
    val answer = jsonObject(body) ?: return null
    fun JsonElement?.text() =
        (this as? JsonPrimitive)?.takeIf { it.isString }?.content?.ifEmpty { null }
    val error = answer["error"]
    val detail =
        when (val detail = answer["detail"]) {
            is JsonObject -> detail["message"].text()
            // FastAPI's validation errors.
            is JsonArray -> (detail.firstOrNull() as? JsonObject)?.get("msg").text()
            else -> detail.text()
        }
    return (error as? JsonObject)?.get("message").text()
        ?: error.text()?.let { if (detail == null) it else "$it: $detail" }
        ?: answer["message"].text()
        ?: answer["err_msg"].text()
        ?: detail
}

private const val WAV_FILE_NAME = "dictation.wav"

/** 16 kHz mono PCM16. */
private const val PCM_BYTES_PER_MINUTE = 60 * 32_000L
