package app.speecher.protocol

import kotlinx.serialization.Serializable
import kotlinx.serialization.json.JsonObject
import kotlinx.serialization.json.buildJsonObject
import kotlinx.serialization.json.put
import kotlinx.serialization.json.putJsonObject
import okhttp3.HttpUrl
import okhttp3.HttpUrl.Companion.toHttpUrlOrNull

/** How a service takes the audio. The desktop's CloudRequestStyle. */
sealed interface CloudRequestShape {
    /** OpenAI's audio transcriptions: form fields, with the WAV as `file`. */
    class Multipart(
        /** Whether the WAV goes after every other field rather than first. */
        val fileLast: Boolean = false,
    ) : CloudRequestShape

    /** A form with the WAV in [filePart] and a JSON config, built on [template], in another. */
    class AudioWithConfig(
        val filePart: String,
        val configPart: String,
        val configContentType: String? = null,
        val template: JsonObject = JsonObject(emptyMap()),
    ) : CloudRequestShape

    /** The WAV as the whole body, the options in the query. */
    data object RawAudio : CloudRequestShape

    /** A JSON body with the WAV in base64. */
    data object Base64Json : CloudRequestShape
}

/** How a service takes the vocabulary's spellings. The desktop's CloudVocabulary. */
enum class CloudVocabulary {
    None,
    /** Joined into the prompt text. */
    Prompt,
    /** A list: a repeated form field or query parameter, or a JSON array. */
    Terms,
}

/**
 * One named cloud speech service: everything that differs between them, from what the request looks
 * like to how the key is checked. A field's place is a form field, a query parameter or a dotted
 * JSON path, as [shape] has it.
 */
class CloudSpeechService(
    /** What settings and the key are saved under; never changes. */
    val id: String,
    val label: String,
    /** What else people call it, for search: its company, its models. */
    val searchWords: String,
    val shape: CloudRequestShape = CloudRequestShape.Multipart(),
    /** The service's origin, or empty where the person's own resource names the host (Azure). */
    val baseUrl: String = "",
    /** What the person's address looks like, for a service that [needsAddress]. */
    val addressExample: String = "",
    /** The request's path, with any query it always sends. */
    val path: String,
    val authHeader: String = "Authorization",
    /** What goes before the key in [authHeader]. */
    val authPrefix: String = "Bearer ",
    /**
     * The models offered, as API id to label, the default first; empty where there is no choice.
     */
    val models: Map<String, String> = emptyMap(),
    val modelField: String? = null,
    val modelPrefix: String = "",
    val languageField: String,
    /** The code goes as a one-element JSON array. */
    val languageAsList: Boolean = false,
    /** Longer codes are left out, so the service detects the language. */
    val twoLetterLanguages: Boolean = false,
    /** The field and value Automatic sends, where the service needs one. */
    val automatic: Pair<String, String>? = null,
    /** The codes the service listens for, without Automatic; empty takes any. */
    val languages: List<String> = emptyList(),
    /** Whether it detects the language itself, so Automatic is offered. */
    val detectsLanguage: Boolean = true,
    val vocabulary: CloudVocabulary = CloudVocabulary.None,
    /** Where [CloudVocabulary.Terms] go. */
    val vocabularyField: String = "",
    /** Terms go as JSON objects with the term under this key. */
    val vocabularyObjectKey: String? = null,
    val maxTermChars: Int = Int.MAX_VALUE,
    val maxTermWords: Int = Int.MAX_VALUE,
    /** A term holding one of these is left out. */
    val forbiddenTermChars: String = "",
    /** The largest upload the service takes, where it names one. */
    val maxRequestBytes: Long? = null,
    /** The longest audio the service takes in one request, where it names a limit. */
    val maxAudioMinutes: Int? = null,
    /** Where the transcript is in the answer: a dotted path with array indexes. */
    val textPath: String = "text",
    /** A GET that needs the key and costs no audio, or null where a short silence must do. */
    val checkPath: String? = null,
    /** A GET listing the service's models, where it lists any for speech. */
    val modelsPath: String? = null,
    /** A listed model is offered when its id holds one of these; empty offers all. */
    val modelsFilter: List<String> = emptyList(),
    /** Where a person makes a key. */
    val keyUrl: String,
) {
    val needsAddress: Boolean
        get() = baseUrl.isEmpty()

    /** The model used until the person chooses another; empty where there is no choice. */
    val defaultModel: String
        get() = models.keys.firstOrNull().orEmpty()
}

/** What the person chose for one cloud service, as typed. Its key is kept apart, encrypted. */
@Serializable
data class CloudSpeechChoice(
    /** Their own resource or a regional host; empty for the service's own address. */
    val address: String = "",
    /** Empty for the service's default. */
    val model: String = "",
)

/** The service saved as [id], or null when there is none. */
fun cloudSpeechService(id: String): CloudSpeechService? = cloudSpeechServices.firstOrNull {
    it.id == id
}

/**
 * Why an address can't be used, as a person reads it, or null when it can. Only https, so the key
 * never travels unencrypted; the desktop also takes http to a server on the local network.
 */
fun cloudAddressRefusal(address: String): String? =
    when {
        !withScheme(address).startsWith("https://", ignoreCase = true) ->
            "Use an https:// address, so your key is sent encrypted."
        cloudAddressUrl(address) == null ->
            "Enter an address with a host, such as https://speech.example.com."
        else -> null
    }

/**
 * What is wrong with the address chosen for the service, or null when requests have one to go to.
 */
fun cloudAddressProblem(service: CloudSpeechService, choice: CloudSpeechChoice): String? =
    when {
        choice.address.isNotBlank() -> cloudAddressRefusal(choice.address)
        service.needsAddress -> "Enter your ${service.label} resource's address."
        else -> null
    }

/** What stops the service before any request, as a person reads it, or null when nothing does. */
fun cloudSpeechProblem(
    service: CloudSpeechService,
    choice: CloudSpeechChoice,
    apiKey: String,
): String? {
    val key = apiKey.trim()
    return cloudAddressProblem(service, choice)
        ?: when {
            key.isEmpty() -> "Add your ${service.label} API key."
            // OkHttp would refuse such a header with an error that quotes the key.
            key.any { it !in '!'..'~' } ->
                "That doesn't look like a key. Copy your ${service.label} API key again."
            else -> null
        }
}

/** The origin requests go to: the person's address, or the service's own. */
internal fun cloudSpeechOrigin(service: CloudSpeechService, choice: CloudSpeechChoice): String =
    if (choice.address.isBlank()) service.baseUrl
    else
        cloudAddressUrl(choice.address)!!
            .let {
                // Only the host and port, whatever path or user name was typed.
                HttpUrl.Builder().scheme(it.scheme).host(it.host).port(it.port).build()
            }
            .toString()
            .removeSuffix("/")

private fun withScheme(address: String): String =
    address.trim().let { if ("://" in it) it else "https://$it" }

private fun cloudAddressUrl(address: String): HttpUrl? = withScheme(address).toHttpUrlOrNull()

/** The [terms] the service gets, already within [speechTerms]' limits: those within its own. */
fun cloudVocabularyTerms(service: CloudSpeechService, terms: List<String>): List<String> =
    if (service.vocabulary == CloudVocabulary.None) emptyList()
    else
        terms.filter { term ->
            term.length <= service.maxTermChars &&
                term.split(' ').size <= service.maxTermWords &&
                term.none { it in service.forbiddenTermChars }
        }

private fun codes(list: String): List<String> = list.split(' ')

/**
 * Every named cloud speech service, in the desktop's order. The desktop's table,
 * `src/core/CloudSpeechServices.cpp`, names the documentation each row comes from; none has been
 * called for real. A new service is a new row.
 */
val cloudSpeechServices: List<CloudSpeechService> =
    listOf(
        CloudSpeechService(
            id = "openai-api",
            label = "OpenAI API",
            searchWords = "ChatGPT GPT",
            baseUrl = "https://api.openai.com",
            path = "/v1/audio/transcriptions",
            // The desktop also offers GPT-6.3 Astra, which takes audio only on /v1/responses.
            models = mapOf("gpt-transcribe" to "GPT Transcribe"),
            modelField = "model",
            languageField = "languages[]",
            languages = whisperLanguages,
            vocabulary = CloudVocabulary.Terms,
            vocabularyField = "keywords[]",
            // One keyword with these refuses the whole request.
            forbiddenTermChars = "<>\r\n",
            maxRequestBytes = 25_000_000,
            checkPath = "/v1/models",
            modelsPath = "/v1/models",
            modelsFilter = listOf("gpt-transcribe"),
            keyUrl = "https://platform.openai.com/api-keys",
        ),
        CloudSpeechService(
            id = "groq",
            label = "Groq",
            searchWords = "Whisper",
            baseUrl = "https://api.groq.com",
            path = "/openai/v1/audio/transcriptions",
            models =
                mapOf(
                    "whisper-large-v3-turbo" to "Whisper Large v3 Turbo",
                    "whisper-large-v3" to "Whisper Large v3",
                ),
            modelField = "model",
            languageField = "language",
            languages = whisperLanguages,
            vocabulary = CloudVocabulary.Prompt,
            // The free tier's.
            maxRequestBytes = 25_000_000,
            checkPath = "/openai/v1/models",
            modelsPath = "/openai/v1/models",
            modelsFilter = listOf("whisper"),
            keyUrl = "https://console.groq.com/keys",
        ),
        CloudSpeechService(
            id = "deepgram",
            label = "Deepgram",
            searchWords = "Nova",
            shape = CloudRequestShape.RawAudio,
            baseUrl = "https://api.deepgram.com",
            path = "/v1/listen?smart_format=true",
            authPrefix = "Token ",
            // Only models that take keyterm.
            models = mapOf("nova-3" to "Nova-3", "nova-3-medical" to "Nova-3 Medical"),
            modelField = "model",
            // Without a language Deepgram assumes English.
            languageField = "language",
            automatic = "detect_language" to "true",
            vocabulary = CloudVocabulary.Terms,
            vocabularyField = "keyterm",
            maxRequestBytes = 2_000_000_000,
            textPath = "results.channels.0.alternatives.0.transcript",
            checkPath = "/v1/projects",
            keyUrl = "https://console.deepgram.com",
        ),
        CloudSpeechService(
            id = "assemblyai",
            label = "AssemblyAI",
            searchWords = "Assembly Universal",
            shape =
                CloudRequestShape.AudioWithConfig(
                    filePart = "audio",
                    configPart = "config",
                    configContentType = "application/json",
                ),
            baseUrl = "https://dictation.assemblyai.com",
            path = "/v1/transcribe",
            authPrefix = "",
            languageField = "language_codes",
            languageAsList = true,
            // Any other code is a 400.
            languages =
                codes(
                    "af ar ca da de en es et fa fi fr gl he hi it ja ko mr nl nn no pt ro ru sv " +
                        "tr ur vi yue zh",
                ),
            vocabulary = CloudVocabulary.Terms,
            vocabularyField = "keyterms_prompt",
            maxRequestBytes = 256_000_000,
            maxAudioMinutes = 20,
            keyUrl = "https://www.assemblyai.com/dashboard",
        ),
        CloudSpeechService(
            id = "elevenlabs",
            label = "ElevenLabs",
            searchWords = "Eleven Labs Scribe",
            baseUrl = "https://api.elevenlabs.io",
            path = "/v1/speech-to-text",
            authHeader = "xi-api-key",
            authPrefix = "",
            models = mapOf("scribe_v3" to "Scribe v3", "scribe_v2" to "Scribe v2"),
            modelField = "model_id",
            languageField = "language_code",
            vocabulary = CloudVocabulary.Terms,
            vocabularyField = "keyterms",
            maxTermChars = 50,
            maxTermWords = 5,
            forbiddenTermChars = "<>{}[]\\",
            maxRequestBytes = 5_000_000_000,
            maxAudioMinutes = 15 * 60,
            checkPath = "/v1/models",
            keyUrl = "https://elevenlabs.io/app/settings/api-keys",
        ),
        CloudSpeechService(
            id = "openrouter",
            label = "OpenRouter",
            searchWords = "Open Router Whisper",
            baseUrl = "https://openrouter.ai",
            path = "/api/v1/audio/transcriptions",
            models = mapOf("openai/whisper-large-v3" to "Whisper Large v3"),
            modelField = "model",
            languageField = "language",
            languages = whisperLanguages,
            vocabulary = CloudVocabulary.Prompt,
            maxRequestBytes = 25_000_000,
            // Its model listing answers without a key.
            checkPath = "/api/v1/key",
            modelsPath = "/api/v1/models?output_modalities=transcription",
            keyUrl = "https://openrouter.ai/settings/keys",
        ),
        CloudSpeechService(
            id = "mistral",
            label = "Mistral",
            searchWords = "Mistral AI Voxtral",
            baseUrl = "https://api.mistral.ai",
            path = "/v1/audio/transcriptions",
            models =
                mapOf(
                    "voxtral-mini-transcribe-3" to "Voxtral Mini Transcribe",
                    "voxtral-small-transcribe-3" to "Voxtral Small Transcribe",
                ),
            modelField = "model",
            languageField = "language",
            twoLetterLanguages = true,
            vocabulary = CloudVocabulary.Terms,
            vocabularyField = "context_bias",
            checkPath = "/v1/models",
            modelsPath = "/v1/models",
            modelsFilter = listOf("transcribe"),
            keyUrl = "https://console.mistral.ai/api-keys",
        ),
        CloudSpeechService(
            id = "xai",
            label = "xAI",
            searchWords = "Grok",
            // Fields after the file may be ignored.
            shape = CloudRequestShape.Multipart(fileLast = true),
            baseUrl = "https://api.x.ai",
            path = "/v1/stt",
            models = mapOf("grok-voice-transcribe-2.0" to "Grok Voice Transcribe 2.0"),
            modelField = "model",
            languageField = "language",
            languages =
                codes(
                    "ar bg bs ca cs da de el en es fa fi fr hi hr hu id it ja ko mk ms nl pl pt " +
                        "ro ru sk sv th tr uk ur vi yue zh",
                ),
            vocabulary = CloudVocabulary.Terms,
            vocabularyField = "keyterm",
            maxTermChars = 50,
            maxRequestBytes = 500_000_000,
            checkPath = "/v1/models",
            keyUrl = "https://console.x.ai",
        ),
        CloudSpeechService(
            id = "gemini",
            label = "Google Gemini",
            searchWords = "Google",
            shape = CloudRequestShape.Base64Json,
            baseUrl = "https://generativelanguage.googleapis.com",
            path = "/v1beta/interactions",
            authHeader = "x-goog-api-key",
            authPrefix = "",
            models =
                mapOf(
                    "gemini-3.5-transcribe" to "Gemini 3.5 Transcribe",
                    "gemini-transcribe-1" to "Gemini Transcribe 1",
                ),
            modelField = "model",
            modelPrefix = "models/",
            languageField = "generation_config.transcription_config.language_codes",
            languageAsList = true,
            vocabulary = CloudVocabulary.Terms,
            vocabularyField = "generation_config.transcription_config.custom_vocabulary",
            // About 7.5 minutes as base64 WAV.
            maxRequestBytes = 20_000_000,
            maxAudioMinutes = 60,
            textPath = "steps.0.content.0.text",
            checkPath = "/v1beta/models",
            modelsPath = "/v1beta/models",
            modelsFilter = listOf("transcribe"),
            keyUrl = "https://aistudio.google.com/apikey",
        ),
        CloudSpeechService(
            id = "azure-speech",
            label = "Azure Speech",
            searchWords = "Microsoft Azure AI Speech MAI",
            shape =
                CloudRequestShape.AudioWithConfig(
                    filePart = "audio",
                    configPart = "definition",
                    template =
                        buildJsonObject {
                            putJsonObject("enhancedMode") { put("enabled", true) }
                        },
                ),
            addressExample = "https://your-resource.cognitiveservices.azure.com",
            path = "/speechtotext/transcriptions:transcribe?api-version=2025-10-15",
            authHeader = "Ocp-Apim-Subscription-Key",
            authPrefix = "",
            models =
                mapOf(
                    "MAI-Transcribe-2.5" to "MAI-Transcribe 2.5",
                    "MAI-Transcribe-2" to "MAI-Transcribe 2",
                ),
            modelField = "enhancedMode.model",
            languageField = "locales",
            languageAsList = true,
            languages =
                codes(
                    "af ar as az bg bn bs ca cs cy da de el en es et fa fi fr gl gu he hi hr hu " +
                        "hy id is it ja kk kn ko lt lv mk ml mr ms my ne nl pa pl pt ro ru sk " +
                        "sl sr sv sw ta te th tr uk ur vi yue zh",
                ),
            vocabulary = CloudVocabulary.Terms,
            vocabularyField = "phraseList.phrases",
            maxRequestBytes = 500_000_000,
            maxAudioMinutes = 5 * 60,
            textPath = "combinedPhrases.0.text",
            checkPath = "/speechtotext/transcriptions/locales?api-version=2024-11-15",
            keyUrl = "https://portal.azure.com",
        ),
        CloudSpeechService(
            id = "cohere",
            label = "Cohere",
            searchWords = "Cohere Transcribe",
            baseUrl = "https://api.cohere.com",
            path = "/v2/audio/transcriptions",
            models =
                mapOf(
                    "cohere-transcribe-2.0" to "Cohere Transcribe 2",
                    "cohere-transcribe-2.0-nano" to "Cohere Transcribe 2 Nano",
                    "cohere-transcribe-03-2026" to "Cohere Transcribe",
                ),
            modelField = "model",
            languageField = "language",
            languages = codes("ar de el en es fr it ja ko nl pl pt vi zh"),
            detectsLanguage = false,
            maxRequestBytes = 25_000_000,
            checkPath = "/v1/models",
            modelsPath = "/v1/models",
            modelsFilter = listOf("transcribe"),
            keyUrl = "https://dashboard.cohere.com/api-keys",
        ),
        CloudSpeechService(
            id = "azure-openai",
            label = "Azure OpenAI",
            searchWords = "Microsoft GPT",
            addressExample = "https://your-resource.openai.azure.com",
            path = "/openai/v1/audio/transcriptions",
            authHeader = "api-key",
            authPrefix = "",
            // The model is the person's deployment name.
            models = mapOf("gpt-transcribe" to "GPT Transcribe"),
            modelField = "model",
            languageField = "languages[]",
            languages = whisperLanguages,
            vocabulary = CloudVocabulary.Terms,
            vocabularyField = "keywords[]",
            forbiddenTermChars = "<>\r\n",
            maxRequestBytes = 25_000_000,
            // Lists the base models, not the deployments, so not for choosing.
            checkPath = "/openai/v1/models",
            keyUrl = "https://portal.azure.com",
        ),
        CloudSpeechService(
            id = "together",
            label = "Together AI",
            searchWords = "Together Whisper Parakeet",
            // The model before the file.
            shape = CloudRequestShape.Multipart(fileLast = true),
            baseUrl = "https://api.together.ai",
            path = "/v1/audio/transcriptions",
            models =
                mapOf(
                    "openai/whisper-large-v3" to "Whisper Large v3",
                    "nvidia/parakeet-tdt-0.6b-v3" to "Parakeet TDT 0.6B v3",
                ),
            modelField = "model",
            languageField = "language",
            languages = whisperLanguages,
            vocabulary = CloudVocabulary.Prompt,
            maxRequestBytes = 80_000_000,
            maxAudioMinutes = 4 * 60,
            checkPath = "/v1/models",
            keyUrl = "https://api.together.ai/settings/api-keys",
        ),
        CloudSpeechService(
            id = "deepinfra",
            label = "DeepInfra",
            searchWords = "Deep Infra Whisper",
            baseUrl = "https://api.deepinfra.com",
            path = "/v1/openai/audio/transcriptions",
            models =
                mapOf(
                    "openai/whisper-large-v3-turbo" to "Whisper Large v3 Turbo",
                    "openai/whisper-large-v3" to "Whisper Large v3",
                ),
            modelField = "model",
            languageField = "language",
            languages = whisperLanguages,
            vocabulary = CloudVocabulary.Prompt,
            checkPath = "/v1/openai/models",
            modelsPath = "/v1/openai/models",
            modelsFilter = listOf("whisper", "transcribe"),
            keyUrl = "https://deepinfra.com/dash/api_keys",
        ),
        CloudSpeechService(
            id = "speechmatics",
            label = "Speechmatics",
            searchWords = "Melia",
            shape =
                CloudRequestShape.AudioWithConfig(
                    filePart = "data_file",
                    configPart = "config",
                    template = buildJsonObject { put("type", "transcription") },
                ),
            baseUrl = "https://asr.api.speechmatics.com",
            // Waits for the job in the same request, inside the inactivity limit.
            path = "/v2/jobs?wait=50&format=txt",
            models = mapOf("melia-1" to "Melia 1"),
            modelField = "transcription_config.model",
            languageField = "transcription_config.language",
            // Melia 1 refuses "auto" and detects the language with "multi".
            automatic = "transcription_config.language" to "multi",
            vocabulary = CloudVocabulary.Terms,
            vocabularyField = "transcription_config.additional_vocab",
            vocabularyObjectKey = "content",
            maxRequestBytes = 1_000_000_000,
            textPath = "txt",
            checkPath = "/v2/jobs?limit=1",
            keyUrl = "https://portal.speechmatics.com",
        ),
    )
