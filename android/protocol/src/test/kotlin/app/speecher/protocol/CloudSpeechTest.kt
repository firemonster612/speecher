package app.speecher.protocol

import java.io.File
import java.util.Base64
import java.util.concurrent.LinkedBlockingQueue
import java.util.concurrent.TimeUnit
import kotlinx.serialization.json.Json
import kotlinx.serialization.json.JsonArray
import kotlinx.serialization.json.JsonElement
import kotlinx.serialization.json.JsonObject
import mockwebserver3.MockResponse
import mockwebserver3.MockWebServer
import mockwebserver3.RecordedRequest
import okhttp3.MediaType.Companion.toMediaType
import okhttp3.OkHttpClient
import okhttp3.RequestBody
import okhttp3.tls.HandshakeCertificates
import okhttp3.tls.HeldCertificate
import okio.BufferedSink
import org.junit.jupiter.api.AfterEach
import org.junit.jupiter.api.Assertions.assertEquals
import org.junit.jupiter.api.Assertions.assertNull
import org.junit.jupiter.api.Assertions.assertThrows
import org.junit.jupiter.api.Assertions.assertTrue
import org.junit.jupiter.api.BeforeEach
import org.junit.jupiter.api.Test
import org.junit.jupiter.api.io.TempDir

/**
 * The cloud speech services against a fake server; none has been called for real. The expected
 * requests are the desktop's, from tests/test_cloud_speech.cpp.
 */
class CloudSpeechTest {
    @TempDir lateinit var cache: File
    private val certificate =
        HeldCertificate.Builder().addSubjectAlternativeName("localhost").build()
    private val server = MockWebServer()
    private val http =
        HandshakeCertificates.Builder()
            .addTrustedCertificate(certificate.certificate)
            .build()
            .let { OkHttpClient.Builder().sslSocketFactory(it.sslSocketFactory(), it.trustManager) }
            .build()

    @BeforeEach
    fun startServer() {
        server.useHttps(
            HandshakeCertificates.Builder().heldCertificate(certificate).build().sslSocketFactory(),
        )
        server.start()
    }

    @AfterEach fun stopServer() = server.close()

    private val terms = listOf("Speecher", "Kubernetes, Helm", "a <b>")
    private val origin
        get() = "https://localhost:${server.port}"

    private fun service(id: String) = cloudSpeechService(id)!!

    private fun answer(body: String, code: Int = 200) =
        server.enqueue(MockResponse.Builder().code(code).body(body).build())

    /** Dictates through the service [id] with its key "key-id", and returns every event. */
    private fun dictate(
        id: String,
        terms: List<String> = this.terms,
        language: String = "de",
        choice: CloudSpeechChoice = CloudSpeechChoice(origin),
    ): List<SpeechEvent> {
        val events = LinkedBlockingQueue<SpeechEvent>()
        val upload = cloudSpeechUpload(service(id), choice, "key-$id", terms, language)
        SpeechUploadClient(http, upload, cache, events::put).run {
            sendAudio(ByteArray(640))
            stop()
        }
        return buildList {
            do {
                val event = events.poll(5, TimeUnit.SECONDS)!!
                add(event)
            } while (event != SpeechEvent.Completed && event !is SpeechEvent.Failed)
        }
    }

    private val wav = String(wavFromPcm16Mono(ByteArray(640), 16000), Charsets.ISO_8859_1)
    private val wavBase64 =
        Base64.getEncoder().encodeToString(wavFromPcm16Mono(ByteArray(640), 16000))

    /** A value as the expectations write it: the WAV as <wav>, JSON with its keys in order. */
    private fun shown(value: String): String =
        when {
            value == wav -> "<wav>"
            value.startsWith("{") ->
                sorted(Json.parseToJsonElement(value)).toString().replace(wavBase64, "<wav>")
            else -> value
        }

    private fun sorted(json: JsonElement): JsonElement =
        when (json) {
            is JsonObject -> JsonObject(json.toSortedMap().mapValues { sorted(it.value) })
            is JsonArray -> JsonArray(json.map(::sorted))
            else -> json
        }

    /**
     * What a request carried, in order: its line, the key's header, then each form part as
     * "name=value", with " (type)" after the name where it has one, or the body as "body (type)=".
     */
    private fun shown(request: RecordedRequest, keyHeader: String): List<String> {
        val type = request.headers["Content-Type"]!!
        val body = request.body!!.string(Charsets.ISO_8859_1)
        val parts =
            if (!type.startsWith("multipart/form-data")) listOf("body ($type)=${shown(body)}")
            else
                body.split("--${type.substringAfter("boundary=")}").drop(1).dropLast(1).map { part
                    ->
                    val (head, value) = part.removeSurrounding("\r\n").split("\r\n\r\n", limit = 2)
                    val name = Regex("name=\"([^\"]+)\"").find(head)!!.groupValues[1]
                    val partType = Regex("Content-Type: (.+)").find(head)?.groupValues?.get(1)
                    name + partType?.let { " ($it)" }.orEmpty() + "=" + shown(value)
                }
        return listOf(
            "${request.method} ${request.target}",
            "$keyHeader: ${request.headers[keyHeader]}",
        ) + parts
    }

    /** The service [id], its answer, then what [shown] should make of its request. */
    private class Exchange(val id: String, val answer: String, vararg val request: String)

    private fun assertExchanges(vararg exchanges: Exchange) = exchanges.forEach {
        answer(it.answer)
        assertEquals(
            listOf(SpeechEvent.Final("Hallo Welt"), SpeechEvent.Completed),
            dictate(it.id),
            it.id,
        )
        assertEquals(
            it.request.toList(),
            shown(server.takeRequest(), it.request[1].substringBefore(':')),
            it.id,
        )
    }

    /** Each service [id]'s error answer and what it fails as; details carry no answer. */
    private fun assertFailures(vararg failures: Triple<String, Pair<Int, String>, SpeechEvent>) =
        failures.forEach { (id, error, expected) ->
            answer(error.second, error.first)
            assertEquals(listOf(expected), dictate(id), id)
        }

    private fun failed(kind: ProviderFailureKind, detail: String) = SpeechEvent.Failed(kind, detail)

    @Test
    fun `the form services are sent their fields and answer with the text`() {
        val prompt = "prompt=Speecher, Kubernetes, Helm, a <b>"
        val file = "file (audio/wav)=<wav>"
        assertExchanges(
            Exchange(
                "openai-api",
                """{"text":"Hallo Welt","languages":[{"code":"de"}]}""",
                "POST /v1/audio/transcriptions",
                "Authorization: Bearer key-openai-api",
                file,
                "model=gpt-transcribe",
                "languages[]=de",
                "keywords[]=Speecher",
                "keywords[]=Kubernetes, Helm",
            ),
            Exchange(
                "groq",
                """{"text":" Hallo Welt "}""",
                "POST /openai/v1/audio/transcriptions",
                "Authorization: Bearer key-groq",
                file,
                "model=whisper-large-v3-turbo",
                "language=de",
                prompt,
            ),
            Exchange(
                "elevenlabs",
                """{"language_code":"de","language_probability":0.98,"text":"Hallo Welt"}""",
                "POST /v1/speech-to-text",
                "xi-api-key: key-elevenlabs",
                file,
                "model_id=scribe_v3",
                "language_code=de",
                "keyterms=Speecher",
                "keyterms=Kubernetes, Helm",
            ),
            Exchange(
                "openrouter",
                """{"text":"Hallo Welt","usage":{"seconds":1,"cost":0}}""",
                "POST /api/v1/audio/transcriptions",
                "Authorization: Bearer key-openrouter",
                file,
                "model=openai/whisper-large-v3",
                "language=de",
                prompt,
            ),
            Exchange(
                "mistral",
                """{"text":"Hallo Welt","language":null,"segments":[]}""",
                "POST /v1/audio/transcriptions",
                "Authorization: Bearer key-mistral",
                file,
                "model=voxtral-mini-transcribe-3",
                "language=de",
                "context_bias=Speecher",
                "context_bias=Kubernetes, Helm",
                "context_bias=a <b>",
            ),
            Exchange(
                "xai",
                """{"text":"Hallo Welt","language":"de","duration":1.0}""",
                "POST /v1/stt",
                "Authorization: Bearer key-xai",
                "model=grok-voice-transcribe-2.0",
                "language=de",
                "keyterm=Speecher",
                "keyterm=Kubernetes, Helm",
                "keyterm=a <b>",
                file,
            ),
            Exchange(
                "cohere",
                """{"text":" Hallo Welt "}""",
                "POST /v2/audio/transcriptions",
                "Authorization: Bearer key-cohere",
                file,
                "model=cohere-transcribe-2.0",
                "language=de",
            ),
            Exchange(
                "azure-openai",
                """{"text":" Hallo Welt "}""",
                "POST /openai/v1/audio/transcriptions",
                "api-key: key-azure-openai",
                file,
                "model=gpt-transcribe",
                "languages[]=de",
                "keywords[]=Speecher",
                "keywords[]=Kubernetes, Helm",
            ),
            Exchange(
                "together",
                """{"text":" Hallo Welt "}""",
                "POST /v1/audio/transcriptions",
                "Authorization: Bearer key-together",
                "model=openai/whisper-large-v3",
                "language=de",
                prompt,
                file,
            ),
            Exchange(
                "deepinfra",
                """{"text":" Hallo Welt "}""",
                "POST /v1/openai/audio/transcriptions",
                "Authorization: Bearer key-deepinfra",
                file,
                "model=openai/whisper-large-v3-turbo",
                "language=de",
                prompt,
            ),
        )
        answer("""{"text":""}""")
        assertEquals(listOf(SpeechEvent.Completed), dictate("groq"))
        assertFailures(
            Triple(
                "openai-api",
                400 to """{"error":{"message":"Invalid keyword"}}""",
                failed(ProviderFailureKind.Other, "OpenAI API failed with HTTP 400"),
            ),
            Triple(
                "mistral",
                401 to """{"message":"Invalid API key"}""",
                failed(ProviderFailureKind.Authentication, "Mistral failed with HTTP 401"),
            ),
            Triple(
                "mistral",
                413 to "",
                failed(ProviderFailureKind.TooLong, "Mistral failed with HTTP 413"),
            ),
            Triple(
                "xai",
                200 to "<html>login</html>",
                failed(ProviderFailureKind.InvalidResult, "xAI's answer held no transcript"),
            ),
        )
    }

    @Test
    fun `the services with a config part are sent it as JSON beside the audio`() {
        assertExchanges(
            Exchange(
                "assemblyai",
                """{"text":"Hallo Welt","llm_response":"Hallo, Welt!","llm_error":null}""",
                "POST /v1/transcribe",
                "Authorization: key-assemblyai",
                "audio (audio/wav)=<wav>",
                "config (application/json)=" +
                    """{"keyterms_prompt":["Speecher","Kubernetes, Helm","a <b>"],""" +
                    """"language_codes":["de"]}""",
            ),
            Exchange(
                "azure-speech",
                """{"durationMilliseconds":1000,""" +
                    """"combinedPhrases":[{"channel":0,"text":"Hallo Welt"}],"phrases":[]}""",
                "POST /speechtotext/transcriptions:transcribe?api-version=2025-10-15",
                "Ocp-Apim-Subscription-Key: key-azure-speech",
                "audio (audio/wav)=<wav>",
                """definition={"enhancedMode":{"enabled":true,"model":"MAI-Transcribe-2.5"},""" +
                    """"locales":["de"],""" +
                    """"phraseList":{"phrases":["Speecher","Kubernetes, Helm","a <b>"]}}""",
            ),
            Exchange(
                "speechmatics",
                """{"id":"a1b2","status":"done","txt":"Hallo Welt"}""",
                "POST /v2/jobs?wait=50&format=txt",
                "Authorization: Bearer key-speechmatics",
                "data_file (audio/wav)=<wav>",
                """config={"transcription_config":{"additional_vocab":[{"content":"Speecher"},""" +
                    """{"content":"Kubernetes, Helm"},{"content":"a <b>"}],"language":"de",""" +
                    """"model":"melia-1"},"type":"transcription"}""",
            ),
        )
        answer("""{"durationMilliseconds":0,"combinedPhrases":[],"phrases":[]}""")
        assertEquals(listOf(SpeechEvent.Completed), dictate("azure-speech"))
        assertFailures(
            Triple(
                "speechmatics",
                400 to """{"code":400,"error":"Job rejected"}""",
                failed(ProviderFailureKind.Other, "Speechmatics failed with HTTP 400"),
            ),
            Triple(
                "assemblyai",
                401 to "{}",
                failed(ProviderFailureKind.Authentication, "AssemblyAI failed with HTTP 401"),
            ),
        )
    }

    @Test
    fun `Deepgram is sent the audio as the body and the options in the query`() {
        assertExchanges(
            Exchange(
                "deepgram",
                """{"metadata":{},"results":{"channels":[{"alternatives":""" +
                    """[{"transcript":"Hallo Welt","confidence":0.99}]}]}}""",
                "POST /v1/listen?smart_format=true&model=nova-3&language=de&keyterm=Speecher" +
                    "&keyterm=Kubernetes%2C%20Helm&keyterm=a%20%3Cb%3E",
                "Authorization: Token key-deepgram",
                "body (audio/wav)=<wav>",
            ),
        )
        answer("""{"results":{"channels":[{"alternatives":[{"transcript":""}]}]}}""")
        assertEquals(listOf(SpeechEvent.Completed), dictate("deepgram"))
        assertFailures(
            Triple(
                "deepgram",
                400 to """{"err_code":"Bad Request","err_msg":"Bad language"}""",
                failed(ProviderFailureKind.Other, "Deepgram failed with HTTP 400"),
            ),
            Triple(
                "deepgram",
                401 to "{}",
                failed(ProviderFailureKind.Authentication, "Deepgram failed with HTTP 401"),
            ),
        )
    }

    @Test
    fun `Gemini is sent JSON with the audio in base64`() {
        assertExchanges(
            Exchange(
                "gemini",
                """{"id":"interactions/1","status":"completed","steps":[{"type":"model_output",""" +
                    """"content":[{"type":"text","text":"Hallo Welt"}]}]}""",
                "POST /v1beta/interactions",
                "x-goog-api-key: key-gemini",
                """body (application/json)={"generation_config":{"transcription_config":""" +
                    """{"custom_vocabulary":["Speecher","Kubernetes, Helm","a <b>"],""" +
                    """"language_codes":["de"]}},"input":[{"data":"<wav>",""" +
                    """"mime_type":"audio/wav","type":"audio"}],""" +
                    """"model":"models/gemini-3.5-transcribe"}""",
            ),
        )
        answer("""{"status":"completed","steps":[{"content":[]}]}""")
        assertEquals(listOf(SpeechEvent.Completed), dictate("gemini"))
        assertFailures(
            // Only an empty last list is silence.
            Triple(
                "gemini",
                200 to """{"status":"in_progress","steps":[]}""",
                failed(
                    ProviderFailureKind.InvalidResult,
                    "Google Gemini's answer held no transcript",
                ),
            ),
            Triple(
                "gemini",
                400 to """{"error":{"code":400,"message":"Invalid audio"}}""",
                failed(ProviderFailureKind.Other, "Google Gemini failed with HTTP 400"),
            ),
            Triple(
                "gemini",
                401 to "{}",
                failed(ProviderFailureKind.Authentication, "Google Gemini failed with HTTP 401"),
            ),
        )
    }

    @Test
    fun `Automatic leaves the language to the service, and a chosen model replaces the default`() {
        fun sent(id: String, header: String, language: String, model: String = ""): List<String> {
            answer("{}")
            dictate(id, emptyList(), language, CloudSpeechChoice(origin, model))
            return shown(server.takeRequest(), header).filterNot { "<wav>" in it || ": " in it }
        }
        assertEquals(
            listOf("POST /v1/audio/transcriptions", "model=gpt-transcribe"),
            sent("openai-api", "Authorization", AUTOMATIC_LANGUAGE),
        )
        assertEquals(
            listOf("POST /v1/listen?smart_format=true&model=nova-3-medical&detect_language=true"),
            sent("deepgram", "Authorization", AUTOMATIC_LANGUAGE, " nova-3-medical "),
        )
        assertEquals(
            """config={"transcription_config":{"language":"multi","model":"melia-1"},""" +
                """"type":"transcription"}""",
            sent("speechmatics", "Authorization", AUTOMATIC_LANGUAGE).last(),
        )
        assertEquals(
            "config (application/json)={}",
            sent("assemblyai", "Authorization", AUTOMATIC_LANGUAGE).last(),
        )
        // Mistral refuses a code longer than two letters, so it detects.
        assertEquals(
            listOf("POST /v1/audio/transcriptions", "model=voxtral-mini-transcribe-3"),
            sent("mistral", "Authorization", "haw"),
        )
    }

    /** A recording of [bytes], never read. */
    private fun recording(bytes: Long) =
        object : RequestBody() {
            override fun contentType() = "audio/wav".toMediaType()

            override fun contentLength() = bytes

            override fun writeTo(sink: BufferedSink) = error("Not sent")
        }

    @Test
    fun `a dictation longer than the service takes is not sent`() {
        val limits =
            listOf(
                Triple("openai-api", 25_000_000L, "25 MB"),
                Triple("groq", 25_000_000L, "25 MB"),
                // In base64, with the JSON around it.
                Triple("gemini", 14_999_000L, "20 MB"),
                Triple("together", 80_000_000L, "80 MB"),
                Triple("assemblyai", 44 + 20 * 60 * 32_000L, "20 minutes"),
            )
        for ((id, longest, limit) in limits) {
            val upload = cloudSpeechUpload(service(id), CloudSpeechChoice(), "k", emptyList(), "de")
            fun send(bytes: Long) {
                assertEquals("POST", upload.request(recording(bytes)).method)
            }
            send(longest)
            val failure = assertThrows(ProviderFailure::class.java) { send(longest + 1_000) }
            assertEquals(ProviderFailureKind.TooLong, failure.kind)
            assertTrue(failure.message!!.endsWith("takes at most $limit"), failure.message)
        }
    }

    @Test
    fun `neither the key nor the audio follows a redirect`() {
        MockWebServer().use { other ->
            other.start()
            server.enqueue(
                MockResponse.Builder()
                    .code(307)
                    .addHeader("Location", other.url("/elsewhere"))
                    .build(),
            )
            assertEquals(
                listOf(failed(ProviderFailureKind.Other, "Groq failed with HTTP 307")),
                dictate("groq"),
            )
            assertEquals(0, other.requestCount)
        }
    }

    @Test
    fun `an address is only ever https, cut to its origin`() {
        val groq = service("groq")
        fun origin(address: String) = cloudSpeechOrigin(groq, CloudSpeechChoice(address))
        assertEquals("https://api.groq.com", origin(" "))
        assertEquals(
            "https://my-res.openai.azure.com",
            origin(" my-res.openai.azure.com/openai/v1/ "),
        )
        assertEquals(
            "https://eu.example.com:8443",
            origin("https://me:pw@eu.example.com:8443/v1?a=b"),
        )
        assertNull(cloudAddressRefusal("https://api.eu.residency.elevenlabs.io"))
        val refusals =
            listOf(
                "http://api.groq.com" to "Use an https:// address, so your key is sent encrypted.",
                "http://192.168.1.20" to "Use an https:// address, so your key is sent encrypted.",
                "ftp://files.example.com" to
                    "Use an https:// address, so your key is sent encrypted.",
                "not a url" to "Enter an address with a host, such as https://speech.example.com.",
            )
        for ((address, refusal) in refusals) {
            assertEquals(refusal, cloudAddressRefusal(address))
            // So no upload to it exists.
            val failure =
                assertThrows(ProviderFailure::class.java) {
                    cloudSpeechUpload(groq, CloudSpeechChoice(address), "k", emptyList(), "de")
                }
            assertEquals(
                ProviderFailureKind.Unavailable to refusal,
                failure.kind to failure.message,
            )
        }
    }

    @Test
    fun `a service that isn't set up says what it lacks, never quoting the key`() {
        fun problem(id: String, key: String, address: String = "") =
            cloudSpeechProblem(service(id), CloudSpeechChoice(address), key)
        assertEquals("Add your Groq API key.", problem("groq", " "))
        assertNull(problem("groq", " gsk_1\n"))
        assertEquals(
            "Enter your Azure Speech resource's address.",
            problem("azure-speech", "az"),
        )
        assertNull(problem("azure-speech", "az", "mine.cognitiveservices.azure.com"))
        assertEquals(
            "That doesn't look like a key. Copy your ElevenLabs API key again.",
            problem("elevenlabs", "one\ntwo"),
        )
    }

    @Test
    fun `a service gets the key terms within its own limits`() {
        fun kept(id: String, vararg terms: String) =
            cloudVocabularyTerms(service(id), terms.toList())
        assertEquals(
            listOf("fine"),
            kept("elevenlabs", "one two three four five six", "{x}", "a".repeat(51), "fine"),
        )
        assertEquals(emptyList<String>(), kept("cohere", "x"))
        assertEquals(listOf("c"), kept("openai-api", "a <b>", "c"))
    }

    private fun check(id: String, key: String = "k") =
        checkCloudSpeechService(http, service(id), CloudSpeechChoice(origin), key)

    @Test
    fun `the connection test proves the key and lists the models the service can run`() {
        answer(
            """{"data":[{"id":"whisper-1"},{"id":"gpt-live-transcribe"},{"id":"gpt-transcribe"}]}""",
        )
        assertEquals(
            EndpointCheck(true, "Connected. Models available: 1.", listOf("gpt-transcribe")),
            check("openai-api", "sk-1"),
        )
        server.takeRequest().let {
            assertEquals("GET /v1/models", "${it.method} ${it.target}")
            assertEquals("Bearer sk-1", it.headers["Authorization"])
        }

        answer(
            """{"data":[{"id":"voxtral-mini-transcribe-3"},""" +
                """{"id":"voxtral-mini-transcribe-realtime-3"},{"id":"mistral-large"}]}""",
        )
        assertEquals(listOf("voxtral-mini-transcribe-3"), check("mistral").models)
        server.takeRequest()

        answer(
            """{"models":[{"name":"models/gemini-3.5-transcribe"},""" +
                """{"name":"models/gemini-3.5-transcribe-live"},{"name":"models/gemini-4"}]}""",
        )
        assertEquals(listOf("gemini-3.5-transcribe"), check("gemini").models)
        server.takeRequest()

        // Its listing needs no key, so another request proves it.
        answer("""{"data":{"label":"k"}}""")
        answer("""{"data":[{"id":"openai/whisper-1"}]}""")
        assertEquals(listOf("openai/whisper-1"), check("openrouter").models)
        assertEquals(
            listOf("/api/v1/key", "/api/v1/models?output_modalities=transcription"),
            List(2) { server.takeRequest().target },
        )

        // No request proves the key alone, so it is sent a quarter second of silence.
        answer("""{"text":""}""")
        assertEquals(EndpointCheck(true, "Connected."), check("assemblyai"))
        server.takeRequest().let {
            assertEquals("POST /v1/transcribe", "${it.method} ${it.target}")
            val silence = wavFromPcm16Mono(ByteArray(8000), 16000)
            assertTrue(
                String(silence, Charsets.ISO_8859_1) in it.body!!.string(Charsets.ISO_8859_1),
            )
        }
    }

    @Test
    fun `the connection test says why it failed, in the service's words where it gives any`() {
        val answers =
            listOf(
                Triple("groq", 401 to "{}", "Groq refused the API key (HTTP 401)."),
                Triple(
                    "groq",
                    404 to """{"error":{"message":"Unknown request URL"}}""",
                    "Groq answered HTTP 404: Unknown request URL",
                ),
                Triple(
                    "elevenlabs",
                    422 to """{"detail":[{"loc":["body"],"msg":"Field required"}]}""",
                    "ElevenLabs answered HTTP 422: Field required",
                ),
                Triple(
                    "assemblyai",
                    400 to """{"title":"Bad Request","detail":"Unknown config field"}""",
                    "AssemblyAI answered HTTP 400: Unknown config field",
                ),
                Triple(
                    "speechmatics",
                    400 to """{"error":"Job rejected","detail":"Job config JSON is invalid"}""",
                    "Speechmatics answered HTTP 400: Job rejected: Job config JSON is invalid",
                ),
                Triple(
                    "deepgram",
                    400 to """{"err_code":"Bad Request","err_msg":"Bad language"}""",
                    "Deepgram answered HTTP 400: Bad language",
                ),
                Triple(
                    "gemini",
                    400 to """{"error":{"message":"API key sk-1 not valid"}}""",
                    "Google Gemini answered HTTP 400: API key ••• not valid",
                ),
                Triple("xai", 503 to "<html>", "xAI answered HTTP 503."),
            )
        for ((id, error, message) in answers) {
            answer(error.second, error.first)
            assertEquals(EndpointCheck(false, message), check(id, "sk-1"))
        }
        assertEquals(EndpointCheck(false, "Add your xAI API key."), check("xai", ""))
        server.close()
        assertTrue(check("groq").message.startsWith("Could not reach Groq: "))
    }
}
