package app.speecher.protocol

import java.io.File
import java.util.Base64
import java.util.concurrent.LinkedBlockingQueue
import java.util.concurrent.TimeUnit
import mockwebserver3.MockResponse
import mockwebserver3.MockWebServer
import mockwebserver3.RecordedRequest
import okhttp3.OkHttpClient
import org.junit.jupiter.api.Assertions.assertEquals
import org.junit.jupiter.api.Assertions.assertNull
import org.junit.jupiter.api.Assertions.assertThrows
import org.junit.jupiter.api.Test
import org.junit.jupiter.api.io.TempDir

class GeminiTest {
    private val tokens =
        OAuthTokens("access", "refresh", "", Long.MAX_VALUE, "", projectId = "my-project")
    private val userAgent =
        "antigravity/hub/2.43.1 (aidev_client; os_type=darwin; arch=arm64; cl=1051944599)"

    /** Runs [block] against a server that answers with each of [bodies] in turn. */
    private fun <T> serving(
        vararg bodies: String,
        block: (base: String) -> T,
    ): Pair<T, List<RecordedRequest>> =
        MockWebServer().use { server ->
            bodies.forEach { server.enqueue(MockResponse.Builder().body(it).build()) }
            server.start()
            block(server.url("").toString().trimEnd('/')) to
                List(server.requestCount) { server.takeRequest() }
        }

    private fun refine(base: String, level: String = "minimal") =
        refineTranscript(
            OkHttpClient(),
            OAuthProvider.Gemini,
            tokens,
            "hello",
            emptyList(),
            "gemini-helium-low",
            level,
            RefinementContext(screenshotJpeg = "anBlZw=="),
            base,
        )

    @Test
    fun `cleanup streams from Cloud Code in Antigravity's envelope`() {
        val (text, requests) =
            serving(
                "data: {\"response\":{\"candidates\":[{\"content\":{\"parts\":[" +
                    "{\"text\":\"hm\",\"thought\":true},{\"text\":\"Hel\"}]}}]}}\n\n" +
                    "data: {\"response\":{\"candidates\":[{\"content\":{\"parts\":[" +
                    "{\"text\":\"lo.\"}]},\"finishReason\":\"STOP\"}]}}\n\n",
            ) {
                refine(it)
            }
        assertEquals("Hello.", text)
        val request = requests.single()
        assertEquals("/v1internal:streamGenerateContent?alt=sse", request.target)
        assertEquals("Bearer access", request.headers["Authorization"])
        assertEquals("application/json", request.headers["Content-Type"])
        assertEquals(userAgent, request.headers["User-Agent"])
        assertEquals("consumer", request.headers["X-Aicode-Account-Track"])

        // Each conversation's ids are random, and the prompts have tests of their own.
        val id = "[0-9a-f]{8}(?:-[0-9a-f]{4}){3}-[0-9a-f]{12}"
        val body =
            request.body!!
                .utf8()
                .replace(Regex("""(\{"text":")[^"\\]*+(?:\\.[^"\\]*+)*+""""), "$1TEXT\"")
                .replace(Regex("agent/$id/[0-9]+/$id/1"), "REQUEST")
                .replace(Regex(id), "ID")
                .replace(Regex("\"sessionId\":\"-?[0-9]+\""), "\"sessionId\":\"SESSION\"")
        assertEquals(
            """{"project":"my-project","requestId":"REQUEST","request":{"contents":[{"role":"user","parts":[{"text":"TEXT"},{"inlineData":{"mimeType":"image/jpeg","data":"anBlZw=="}}]}],"systemInstruction":{"role":"user","parts":[{"text":"TEXT"}]},"labels":{"cascade_id":"ID","last_step_index":"0","request_id":"ID-0","root_cascade_id":"ID","trajectory_id":"ID","used_claude":"false","used_claude_conservative":"false","used_non_gemini_model":"false"},"sessionId":"SESSION","generationConfig":{"thinkingConfig":{"thinkingLevel":"minimal"}}},"model":"gemini-helium-low","userAgent":"antigravity","requestType":"agent"}""",
            body,
        )
        // FNV-1a's published 64-bit hash of "a", af63dc4c8601ec8c, as a signed number.
        assertEquals("-5808556873153909620", sessionId("a"))
    }

    @Test
    fun `a business account's Cloud Code requests name its track, and transcription doesn't`() {
        val business = tokens.copy(businessTrack = true)
        val (_, requests) =
            serving("""{"models":{}}""", """{"text":"hi"}""") {
                geminiModels(OkHttpClient(), business, it)
                transcribeWithGemini(
                    OkHttpClient(),
                    business,
                    SpeechAudio(File(cache, "pcm")) { false }.apply { add(ByteArray(3200) { 1 }) },
                    emptyList(),
                    AUTOMATIC_LANGUAGE,
                    it,
                    Cancellation(),
                )
            }
        assertEquals(
            listOf("business", null),
            requests.map { it.headers["X-Aicode-Account-Track"] },
        )
    }

    @Test
    fun `an answer cut short is no cleanup`() {
        val failure =
            assertThrows(ProviderFailure::class.java) {
                serving(
                    "data: {\"response\":{\"candidates\":[{\"content\":{\"parts\":[" +
                        "{\"text\":\"Hel\"}]},\"finishReason\":\"MAX_TOKENS\"}]}}\n\n",
                ) {
                    refine(it)
                }
            }
        assertEquals(ProviderFailureKind.InvalidResult, failure.kind)
    }

    @Test
    fun `an account without a project is given one`() {
        val (project, requests) =
            serving(
                """{"allowedTiers":[{"id":"legacy-tier"},{"id":"free-tier","isDefault":true}]}""",
                """{"name":"operations/op-1"}""",
                """{"done":true,"response":{"cloudaicompanionProject":{"id":"new-project"}}}""",
            ) {
                geminiProject(OkHttpClient(), tokens, it, pause = {})
            }
        assertEquals("new-project", project)
        assertEquals(
            listOf(
                "POST /v1internal:loadCodeAssist " +
                    """{"metadata":{"ideType":"ANTIGRAVITY"},"mode":"FULL_ELIGIBILITY_CHECK"}""",
                "POST /v1internal:onboardUser " +
                    """{"tierId":"free-tier","metadata":{"ideType":"ANTIGRAVITY"}}""",
                "GET /v1internal/operations/op-1 ",
            ),
            requests.map { "${it.method} ${it.target} ${it.body?.utf8().orEmpty()}" },
        )
    }

    @Test
    fun `the account's text models are listed, without its image and transcription ones`() {
        val (models, requests) =
            serving(
                """{"models":{
                "gemini-4-neon-high":{"displayName":"Gemini 4 Neon"},
                "gemini-4-neon-low":{"displayName":"Gemini 4 Neon"},
                "gemini-3.8-flash-high":{"displayName":"Gemini 3.8 Flash"},
                "gemini-3.1-flash-image":{"displayName":"Gemini Image"},
                "gemini-hears":{"displayName":"Gemini Hears"},
                "gemini-off":{"displayName":"Gemini Off","disabled":true},
                "tab_flash_lite":{},
                "gemini-inside":{"displayName":"Gemini Inside","isInternal":true}},
                "audioTranscriptionModelIds":["gemini-hears"],
                "imageGenerationModelIds":["gemini-3.1-flash-image"],
                "tieredModelIds":{"flash":["gemini-3.8-flash-high"]}}""",
            ) {
                geminiModels(OkHttpClient(), tokens, it)
            }
        assertEquals(
            listOf(
                GeminiModel("gemini-3.8-flash-high", "Gemini 3.8 Flash", flash = true),
                GeminiModel("gemini-4-neon-high", "Gemini 4 Neon (gemini-4-neon-high)"),
                GeminiModel("gemini-4-neon-low", "Gemini 4 Neon (gemini-4-neon-low)"),
            ),
            models,
        )
        assertEquals("/v1internal:fetchAvailableModels", requests.single().target)
        assertEquals("""{"project":"my-project"}""", requests.single().body!!.utf8())
    }

    @Test
    fun `a model goes by the id the account lists it under, at its thinking level`() {
        val flash = GeminiModel("gemini-3.8-flash-high", "Flash", flash = true)
        val helium = listOf("low", "medium", "high").map { GeminiModel("gemini-helium-$it", it) }
        assertEquals(
            GeminiModelRequest("gemini-helium-low", "minimal"),
            geminiModelRequest("gemini-helium", helium + flash),
        )
        assertEquals(
            GeminiModelRequest("gemini-helium-high", "high"),
            geminiModelRequest("gemini-helium-high", helium),
        )
        assertEquals(
            GeminiModelRequest("gemini-helium-low", "minimal"),
            geminiModelRequest("gemini-helium", emptyList()),
        )
        // Only the default gives way to another model; one the person typed is sent as typed.
        assertEquals(
            GeminiModelRequest("gemini-3.8-flash-high", "high"),
            geminiModelRequest("gemini-helium", listOf(flash)),
        )
        assertEquals(
            GeminiModelRequest("gemini-typed"),
            geminiModelRequest("gemini-typed", listOf(flash)),
        )
    }

    @TempDir lateinit var cache: File

    /** Dictates [audio] through Gemini, against a server answering each request with [answers]. */
    private fun dictate(
        vararg answers: String,
        audio: ByteArray,
    ): Pair<List<SpeechEvent>, List<RecordedRequest>> =
        serving(*answers) { base ->
            val events = LinkedBlockingQueue<SpeechEvent>()
            val client =
                SpeechUploadClient(cache, events::add) { recording, cancellation, _ ->
                    transcribeWithGemini(
                        OkHttpClient(),
                        tokens,
                        recording,
                        listOf("Speecher", "Kotlin"),
                        "de",
                        base,
                        cancellation,
                    )
                }
            client.sendAudio(audio)
            client.stop()
            buildList {
                do add(events.poll(10, TimeUnit.SECONDS)!!) while (
                    last() != SpeechEvent.Completed && last() !is SpeechEvent.Failed
                )
            }
        }

    @Test
    fun `speech is sent to Antigravity's transcription`() {
        val (events, requests) = dictate("""{"text":"Hallo."}""", audio = byteArrayOf(1, 2, 3, 4))
        assertEquals(listOf(SpeechEvent.Final("Hallo."), SpeechEvent.Completed), events)
        val request = requests.single()
        assertEquals("/v1alpha/remote:transcribeAudio", request.target)
        assertEquals("Bearer access", request.headers["Authorization"])
        assertEquals(userAgent, request.headers["User-Agent"])
        assertEquals("application/json", request.headers["Content-Type"])
        assertNull(request.headers["X-Goog-User-Project"])
        // A WAV file of those four bytes.
        assertEquals(
            """{"audio":"UklGRigAAABXQVZFZm10IBAAAAABAAEAgD4AAAB9AAACABAAZGF0YQQAAAABAgME",""" +
                """"mimeType":"audio/wav","languageCodes":["de"],"mode":"TRANSCRIPTION_MODE_VERBATIM",""" +
                """"contexts":[{"target":"vocabulary","text":"Speecher, Kotlin"}]}""",
            request.body!!.utf8(),
        )
    }

    /** [seconds] of a steady tone, loud enough to be no pause. */
    private fun speech(seconds: Int) = ByteArray(seconds * 32_000) { 64 }

    @Test
    fun `a long dictation goes in pieces of up to two minutes, cut at its pauses`() {
        // Pauses end at 30.3 s and 100.3 s; without one, a cut comes every 40 s.
        val pause = ByteArray(9_600)
        val (events, requests) =
            dictate(
                """{"text":"one"}""",
                """{"text":"two"}""",
                audio = speech(30) + pause + speech(70) + pause + speech(30),
            )
        assertEquals(listOf(SpeechEvent.Final("one two"), SpeechEvent.Completed), events)
        // 100.6 s, then 30 s, each with a WAV header.
        assertEquals(
            listOf(3_219_244, 960_044),
            requests.map {
                val audio = it.body!!.utf8().substringAfter("\"audio\":\"").substringBefore('"')
                Base64.getDecoder().decode(audio).size
            },
        )
    }

    @Test
    fun `a muted microphone's zeros are not sent`() {
        val (events, requests) = dictate(audio = ByteArray(64_000))
        assertEquals(listOf(SpeechEvent.Completed), events)
        assertEquals(emptyList<RecordedRequest>(), requests)
    }

    @Test
    fun `refused transcription is not a signed-out account`() {
        val upload = geminiSpeechUpload(tokens, AUTOMATIC_LANGUAGE, emptyList())
        assertEquals(ProviderFailureKind.Unavailable, upload.failureKind(403))
        assertEquals(ProviderFailureKind.Authentication, upload.failureKind(401))
        assertEquals("", upload.transcript("{}"))
        assertNull(upload.transcript("<html>"))
    }
}
