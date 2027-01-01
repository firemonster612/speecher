package app.speecher.protocol

import java.util.concurrent.LinkedBlockingQueue
import java.util.concurrent.TimeUnit
import mockwebserver3.MockResponse
import mockwebserver3.MockWebServer
import okhttp3.Response
import okhttp3.WebSocket
import okhttp3.WebSocketListener
import okio.ByteString
import org.junit.jupiter.api.Assertions.assertEquals
import org.junit.jupiter.api.Test

class SpeechClientsTest {
    private open class FakeTransport : WebSocketTransport {
        lateinit var server: WebSocketTransport.Listener
        val sent = mutableListOf<String>()

        override fun open(
            url: String,
            headers: Map<String, String>,
            subprotocol: String?,
            listener: WebSocketTransport.Listener,
        ) {
            server = listener
        }

        override fun sendText(text: String) = sent.add(text)

        override fun sendBinary(bytes: ByteArray) = true

        override fun close(code: Int, reason: String?) {}

        override fun cancel() {}
    }

    /** What a live Codex stream reports when the server closes it with [code]. */
    private fun codexClosed(code: Int): SpeechEvent {
        val transport = FakeTransport()
        val events = mutableListOf<SpeechEvent>()
        CodexDictationClient(transport, "token", "en", events::add).also {
            transport.server.onText("""{"type":"session.started"}""")
            transport.server.onClosed(code, "")
            it.cancel()
        }
        return events.last()
    }

    @Test
    fun `an unrequested close ends the session when normal and is a retryable drop otherwise`() {
        assertEquals(
            listOf(
                SpeechEvent.Completed,
                SpeechEvent.Completed,
                SpeechEvent.Failed(ProviderFailureKind.Network, "closed 1001", retryable = true),
                SpeechEvent.Failed(ProviderFailureKind.Network, "closed 1008", retryable = true),
                SpeechEvent.Failed(ProviderFailureKind.Network, "closed 4001", retryable = true),
            ),
            listOf(1000, 1005, 1001, 1008, 4001).map(::codexClosed),
        )
    }

    @Test
    fun `a Codex result while the stream closes restarts the wait for the close`() {
        val transport = FakeTransport()
        val events = LinkedBlockingQueue<SpeechEvent>()
        val client =
            CodexDictationClient(transport, "token", "en", events::add, closeTimeoutMillis = 3_000)
        transport.server.onText("""{"type":"session.started"}""")
        client.stop()
        Thread.sleep(1_800)
        transport.server.onText("""{"type":"transcript.segment","text":"Hello"}""")
        Thread.sleep(1_800)
        transport.server.onText("""{"type":"transcript.final","text":"Hello there."}""")
        transport.server.onText("""{"type":"session.updated","session":{"status":"closed"}}""")

        assertEquals(
            listOf(
                SpeechEvent.Connected,
                SpeechEvent.Partial("Hello"),
                SpeechEvent.Final("Hello there."),
                SpeechEvent.Completed,
            ),
            events.toList(),
        )
        client.cancel()
    }

    /** A live Codex stream, the events it reports and what it sent. */
    private class Codex(unansweredMillis: Long = 5_000, onEvent: (SpeechEvent) -> Unit = {}) {
        val transport = FakeTransport()
        val events = LinkedBlockingQueue<SpeechEvent>()
        var now = 0L
        val client =
            CodexDictationClient(
                transport,
                "token",
                "en",
                {
                    events.add(it)
                    onEvent(it)
                },
                unansweredMillis = unansweredMillis,
                clock = { now },
            )

        init {
            receive("session.started")
            assertEquals(SpeechEvent.Connected, events.poll())
        }

        fun receive(type: String, utterance: String = "", text: String = "") =
            transport.server.onText(
                """{"type":"$type","utterance_id":"$utterance","text":"$text"}""",
            )
    }

    @Test
    fun `Codex finals come in spoken order, and only the oldest utterance shows`() {
        val codex = Codex()
        codex.receive("speech.started", "1")
        codex.receive("speech.started", "2")
        codex.receive("transcript.segment", "2", "and")
        codex.receive("transcript.final", "2", "and more")
        codex.receive("transcript.segment", "1", "hello")
        codex.receive("transcript.final", "1", "hello there")

        assertEquals(
            listOf(
                SpeechEvent.Partial("hello"),
                SpeechEvent.Final("hello there"),
                SpeechEvent.Final("and more"),
            ),
            codex.events.toList(),
        )
        codex.client.cancel()
    }

    @Test
    fun `a Codex utterance that is never answered holds the next ones back only so long`() {
        val codex = Codex(unansweredMillis = 100)
        codex.receive("speech.started", "sound")
        codex.receive("speech.started", "1")
        codex.receive("speech.started", "2")
        codex.receive("transcript.final", "2", "and more")
        codex.receive("transcript.final", "1", "hello there")

        assertEquals(null, codex.events.poll())
        assertEquals(SpeechEvent.Final("hello there"), codex.events.poll(2, TimeUnit.SECONDS))
        assertEquals(SpeechEvent.Final("and more"), codex.events.poll(2, TimeUnit.SECONDS))
        // Its text still counts if it comes after all.
        codex.receive("transcript.final", "sound", "hm")
        assertEquals(SpeechEvent.Final("hm"), codex.events.poll())
        codex.client.cancel()
    }

    @Test
    fun `a Codex utterance given up on still gives its words when the stream ends`() {
        val codex = Codex(unansweredMillis = 100)
        codex.receive("speech.started", "1")
        codex.receive("speech.started", "2")
        codex.receive("transcript.segment", "1", "hello")
        codex.receive("transcript.final", "2", "and more")
        assertEquals(SpeechEvent.Partial("hello"), codex.events.poll())
        assertEquals(SpeechEvent.Final("and more"), codex.events.poll(2, TimeUnit.SECONDS))

        codex.receive("transcript.segment", "1", "hello there")
        codex.transport.server.onClosed(1000, "")
        assertEquals(
            listOf(
                SpeechEvent.Partial("hello there"),
                SpeechEvent.Final("hello there"),
                SpeechEvent.Completed,
            ),
            codex.events.toList(),
        )
        codex.client.cancel()
    }

    @Test
    fun `a Codex wait that ends as the answer arrives gives up on nothing`() {
        // The wait for the first utterance runs out while its final is being reported.
        val codex =
            Codex(unansweredMillis = 200) {
                if (it == SpeechEvent.Final("one")) Thread.sleep(400)
            }
        for (id in listOf("1", "2", "3", "4")) codex.receive("speech.started", id)
        codex.receive("transcript.final", "2", "two")
        codex.receive("transcript.final", "1", "one")
        Thread.sleep(50)
        codex.receive("transcript.final", "4", "four")
        codex.receive("transcript.final", "3", "three")
        assertEquals(
            listOf("one", "two", "three", "four").map { SpeechEvent.Final(it) },
            codex.events.toList(),
        )
        codex.client.cancel()
    }

    @Test
    fun `a Codex stream that ends gives out the words it held, in spoken order`() {
        val ends =
            listOf<Pair<(Codex) -> Unit, SpeechEvent>>(
                { codex: Codex ->
                    codex.transport.server.onClosed(1000, "")
                } to SpeechEvent.Completed,
                { codex: Codex ->
                    codex.transport.server.onClosed(1006, "")
                } to
                    SpeechEvent.Failed(
                        ProviderFailureKind.Network,
                        "closed 1006",
                        retryable = true,
                    ),
            )
        // The second utterance's words, final or not, when the stream ends.
        val lasts = listOf("transcript.final", "transcript.segment")
        for ((end, event) in ends) for (last in lasts) {
            val codex = Codex()
            codex.receive("speech.started", "1")
            codex.receive("speech.started", "2")
            codex.receive("transcript.segment", "1", "hello")
            codex.receive(last, "2", "and more")
            end(codex)

            assertEquals(
                listOf(
                    SpeechEvent.Partial("hello"),
                    SpeechEvent.Final("hello"),
                    SpeechEvent.Final("and more"),
                    event,
                ),
                codex.events.toList(),
            )
            codex.client.cancel()
        }
    }

    @Test
    fun `Codex hears a long dictation in utterances cut at a pause, at latest at 40 s`() {
        val codex = Codex()
        val voice = ByteArray(3_200) { if (it % 2 == 0) 0 else 16 }
        val quiet = ByteArray(3_200)
        // A pause at 10 s is too early to cut at, and 200 ms at 21 s too short a one.
        repeat(100) { codex.client.sendAudio(voice) }
        repeat(5) { codex.client.sendAudio(quiet) }
        repeat(105) { codex.client.sendAudio(voice) }
        repeat(2) { codex.client.sendAudio(quiet) }
        repeat(10) { codex.client.sendAudio(voice) }
        repeat(5) { codex.client.sendAudio(quiet) }
        repeat(450) { codex.client.sendAudio(voice) }

        assertEquals(
            // The third 100 ms of the pause at 22.2 s, then 40 s later.
            listOf(225, 626),
            codex.transport.sent.indices.filter {
                codex.transport.sent[it] == "{\"type\":\"audio.flush\",\"reason\":\"client\"}"
            },
        )
        codex.client.cancel()
    }

    @Test
    fun `Claude Voice connects to Claude Code's host, as claude_ai answers only browsers`() {
        var opened = ""
        val transport =
            object : FakeTransport() {
                override fun open(
                    url: String,
                    headers: Map<String, String>,
                    subprotocol: String?,
                    listener: WebSocketTransport.Listener,
                ) {
                    opened = url
                }
            }
        ClaudeVoiceClient(transport, "token", emptyList(), "en", {}).cancel()

        assertEquals(
            "https://api.anthropic.com/api/ws/speech_to_text/voice_stream",
            opened.substringBefore('?'),
        )
    }

    /**
     * A Claude stream that opened after [heldBytes] of audio were spoken and the person stopped, so
     * all of it went out at once.
     */
    private class StoppedClaude(heldBytes: Int) {
        val transport = FakeTransport()
        val events = LinkedBlockingQueue<SpeechEvent>()
        val client = ClaudeVoiceClient(transport, "token", emptyList(), "en", events::add)

        init {
            client.sendAudio(ByteArray(heldBytes))
            client.stop()
            transport.server.onOpen()
        }

        fun receive(type: String, text: String) =
            transport.server.onText("""{"type":"$type","data":"$text"}""")
    }

    @Test
    fun `a Claude sentence answers what was sent, but for the 300 ms that ended it, unless it is behind`() {
        var now = 0L
        val transport = FakeTransport()
        val answered = mutableListOf<Long>()
        lateinit var client: ClaudeVoiceClient
        client =
            ClaudeVoiceClient(
                transport,
                "token",
                emptyList(),
                "en",
                { if (it is SpeechEvent.Final) answered += client.answeredBytes },
                clock = { now },
            )
        transport.server.onOpen()
        val sentence = { transport.server.onText("""{"type":"TranscriptEndpoint","data":"a"}""") }
        // Ten seconds, as fast as a file is sent: it takes five to hear.
        client.sendAudio(ByteArray(320_000))
        sentence()
        now += 5_000_000_000
        sentence()
        assertEquals(listOf(0L, 310_400L), answered)
        client.cancel()
    }

    /** Has Codex hear 25 s that end in a pause, where the client ends the utterance. */
    private fun Codex.hearUtterance(id: String, millisPerChunk: Long = 100) {
        receive("speech.started", id)
        repeat(250) { chunk ->
            val sample: Byte = if (chunk < 247) 32 else 0
            client.sendAudio(ByteArray(3_200) { if (it % 2 == 0) 0 else sample })
            now += millisPerChunk * 1_000_000
        }
    }

    @Test
    fun `Codex has answered up to the last utterance it was asked for, once it has all their words`() {
        val answered = mutableListOf<Pair<String, Long>>()
        lateinit var codex: Codex
        codex =
            Codex(unansweredMillis = 100) {
                if (it is SpeechEvent.Final) answered += it.text to codex.client.answeredBytes
            }
        codex.hearUtterance("1")
        codex.client.sendAudio(ByteArray(3_200))
        codex.receive("transcript.final", "1", "one")
        // The second's words are late, so nobody can say how far the third's reach.
        codex.hearUtterance("2")
        codex.receive("transcript.segment", "2", "tw")
        codex.hearUtterance("3")
        codex.receive("transcript.final", "3", "three")
        while (answered.size < 2) Thread.sleep(5)
        codex.receive("transcript.final", "2", "two")
        assertEquals(
            listOf("one" to 800_000L, "three" to 0L, "two" to 2_403_200L),
            answered,
        )
        codex.client.cancel()
    }

    @Test
    fun `Codex can't tell what is answered of audio sent faster than it is spoken`() {
        val answered = mutableListOf<Pair<String, Long>>()
        lateinit var codex: Codex
        codex = Codex {
            if (it is SpeechEvent.Final) answered += it.text to codex.client.answeredBytes
        }
        // Older audio, for a stream that takes over. Word of its last utterance comes after the
        // cut.
        codex.hearUtterance("1", millisPerChunk = 12)
        codex.receive("speech.started", "2")
        codex.receive("transcript.final", "1", "one")
        // It has caught up by the next cut.
        codex.hearUtterance("3")
        codex.receive("transcript.final", "2", "two")
        codex.receive("transcript.final", "3", "three")
        assertEquals(listOf("one" to 0L, "two" to 0L, "three" to 1_600_000L), answered)
        codex.client.cancel()
    }

    @Test
    fun `Codex words past the last answered cut are never counted as answered`() {
        val answered = mutableListOf<Pair<String, Long>>()
        lateinit var codex: Codex
        codex = Codex {
            if (it is SpeechEvent.Final) answered += it.text to codex.client.answeredBytes
        }
        // A cough begins the utterance that is cut, and gets no words.
        codex.hearUtterance("cough")
        codex.receive("transcript.final", "cough")
        codex.receive("speech.started", "1")
        codex.receive("speech.started", "2")
        codex.receive("transcript.final", "1", "well")
        codex.receive("transcript.segment", "2", "hello")
        // Out with what it has, for audio that is heard again.
        codex.transport.server.onClosed(1006, "")
        assertEquals(listOf("well" to 0L, "hello" to 0L), answered)
        codex.client.cancel()
    }

    @Test
    fun `an Insert as the held audio goes out still comes after all of it, and closes once`() {
        lateinit var client: CodexDictationClient
        lateinit var insert: Thread
        val transport =
            object : FakeTransport() {
                override fun sendText(text: String): Boolean {
                    if (sent.isEmpty()) {
                        insert = Thread(client::stop).apply { start() }
                        // It may only wait for the rest of the audio.
                        insert.join(300)
                    }
                    return super.sendText(text)
                }
            }
        client = CodexDictationClient(transport, "token", "en", {})
        repeat(2) { client.sendAudio(byteArrayOf(it.toByte())) }
        transport.server.onText("""{"type":"session.started"}""")
        insert.join()
        assertEquals(
            listOf(
                """{"type":"audio.append","audio":"AA=="}""",
                """{"type":"audio.append","audio":"AQ=="}""",
                """{"type":"audio.flush","reason":"client"}""",
                """{"type":"session.close"}""",
            ),
            transport.sent,
        )
        client.cancel()
    }

    @Test
    fun `a provider that doesn't end the stream it was asked to can be tried again`() {
        val events = LinkedBlockingQueue<SpeechEvent>()
        val transport = FakeTransport()
        val client =
            CodexDictationClient(transport, "token", "en", events::add, closeTimeoutMillis = 100)
        transport.server.onText("""{"type":"session.started"}""")
        client.stop()
        assertEquals(SpeechEvent.Connected, events.poll())
        assertEquals(
            SpeechEvent.Failed(ProviderFailureKind.Timeout, "no close in 0s", retryable = true),
            events.poll(2, TimeUnit.SECONDS),
        )
        client.cancel()
    }

    @Test
    fun `Claude still behind at the stop ends once it closes or goes quiet after a sentence`() {
        for (closes in listOf(true, false)) {
            val claude = StoppedClaude(heldBytes = 320_000)
            claude.receive("TranscriptEndpoint", "first")
            claude.receive("TranscriptInterim", "sec")
            // Longer than the quiet that ends the stream, which words put off.
            if (!closes) Thread.sleep(1_700)
            claude.receive("TranscriptEndpoint", "second")
            assertEquals(
                listOf(
                    SpeechEvent.Final("first"),
                    SpeechEvent.Partial("sec"),
                    SpeechEvent.Final("second"),
                ),
                List(3) { claude.events.poll() },
            )
            assertEquals(null, claude.events.poll())
            if (closes) claude.transport.server.onClosed(1000, "")
            assertEquals(
                SpeechEvent.Completed,
                claude.events.poll(if (closes) 0 else 3_000, TimeUnit.MILLISECONDS),
            )
            claude.client.cancel()
        }
    }

    @Test
    fun `Claude that kept up ends with the first sentence after the stop`() {
        // 550 ms, a last chunk with the silence before it.
        val claude = StoppedClaude(heldBytes = 17_600)
        claude.receive("TranscriptEndpoint", "only")
        assertEquals(
            listOf(SpeechEvent.Final("only"), SpeechEvent.Completed),
            claude.events.toList(),
        )
        claude.client.cancel()
    }

    @Test
    fun `stopping a stream the provider already ended sends nothing`() {
        val transport = FakeTransport()
        val events = mutableListOf<SpeechEvent>()
        val client = CodexDictationClient(transport, "token", "en", events::add)
        transport.server.onText("""{"type":"session.started"}""")
        transport.server.onText("""{"type":"session.updated","session":{"status":"closed"}}""")

        client.stop()

        assertEquals(listOf(SpeechEvent.Connected, SpeechEvent.Completed), events)
        assertEquals(emptyList<String>(), transport.sent)
        client.cancel()
    }

    @Test
    fun `a Codex quota error is a rate limit, and not retried when it says so`() {
        val transport = FakeTransport()
        val events = mutableListOf<SpeechEvent>()
        val client = CodexDictationClient(transport, "token", "en", events::add)
        transport.server.onText("""{"type":"session.started"}""")
        transport.server.onText(
            """{"type":"session.error","fatal":true,"error":{"code":"insufficient_quota","message":"exceeded","retryable":false}}""",
        )
        assertEquals(
            SpeechEvent.Failed(ProviderFailureKind.RateLimited, "insufficient_quota exceeded"),
            events.last(),
        )
        client.cancel()
    }

    @Test
    fun `Claude authentication error is classified`() {
        MockWebServer().use { server ->
            server.enqueue(
                MockResponse.Builder()
                    .webSocketUpgrade(
                        object : WebSocketListener() {
                            override fun onOpen(webSocket: WebSocket, response: Response) {
                                webSocket.send("""{"type":"error","error":{"code":"401"}}""")
                                webSocket.close(1000, null)
                            }
                        },
                    )
                    .build(),
            )
            server.start()
            val failures = LinkedBlockingQueue<SpeechEvent.Failed>()
            val client =
                ClaudeVoiceClient(
                    webSocketTransport(server.url("/").toString()),
                    "secret",
                    emptyList(),
                    "en",
                    { if (it is SpeechEvent.Failed) failures.add(it) },
                    server.url("/voice").toString().replaceFirst("http", "ws"),
                )
            assertEquals(
                SpeechEvent.Failed(ProviderFailureKind.Authentication, "type=error code=401"),
                failures.poll(3, TimeUnit.SECONDS),
            )
            client.cancel()
        }
    }

    @Test
    fun `Codex fatal authentication error is classified`() {
        MockWebServer().use { server ->
            server.enqueue(
                MockResponse.Builder()
                    .addHeader("Sec-WebSocket-Protocol", "chatgpt-dictation")
                    .webSocketUpgrade(
                        object : WebSocketListener() {
                            override fun onOpen(webSocket: WebSocket, response: Response) {
                                webSocket.send(
                                    """{"type":"session.error","fatal":true,"error":{"code":"403","message":"forbidden"}}""",
                                )
                                webSocket.close(1000, null)
                            }
                        },
                    )
                    .build(),
            )
            server.start()
            val failures = LinkedBlockingQueue<SpeechEvent.Failed>()
            val client =
                CodexDictationClient(
                    webSocketTransport(server.url("/").toString()),
                    "secret",
                    "en",
                    { if (it is SpeechEvent.Failed) failures.add(it) },
                    server.url("/dictation").toString().replaceFirst("http", "ws"),
                )
            assertEquals(
                SpeechEvent.Failed(ProviderFailureKind.Authentication, "403 forbidden"),
                failures.poll(3, TimeUnit.SECONDS),
            )
            client.cancel()
        }
    }

    @Test
    fun `Claude sends query headers binary audio and CloseStream`() {
        val frames = LinkedBlockingQueue<String>()
        MockWebServer().use { server ->
            server.enqueue(
                MockResponse.Builder()
                    .webSocketUpgrade(
                        object : WebSocketListener() {
                            override fun onMessage(webSocket: WebSocket, bytes: ByteString) {
                                frames.add("binary:${bytes.hex()}")
                            }

                            override fun onMessage(webSocket: WebSocket, text: String) {
                                frames.add(text)
                                if (text == "{\"type\":\"CloseStream\"}") {
                                    webSocket.send(
                                        """{"type":"TranscriptEndpoint","data":"hello"}""",
                                    )
                                    webSocket.close(1000, null)
                                }
                            }
                        },
                    )
                    .build(),
            )
            server.start()
            val events = LinkedBlockingQueue<SpeechEvent>()
            val client =
                ClaudeVoiceClient(
                    webSocketTransport(server.url("/").toString()),
                    "secret",
                    listOf("Speecher", "東京"),
                    "de",
                    events::add,
                    server.url("/voice").toString().replaceFirst("http", "ws"),
                )
            // Sent while the socket is still opening: held and flushed after the handshake.
            client.sendAudio(byteArrayOf(1, 2))
            assertEquals(SpeechEvent.Connected, events.poll(3, TimeUnit.SECONDS))
            client.stop()
            val request = server.takeRequest()
            assertEquals("Bearer secret", request.headers["Authorization"])
            assertEquals("Speecher,東京", request.headers["x-config-keyterms"])
            assertEquals(
                "encoding=linear16&sample_rate=16000&channels=1&endpointing_ms=300&utterance_end_ms=1000&language=de&use_conversation_engine=true&forward_interims=typed&stt_provider=deepgram-nova3",
                request.url.encodedQuery,
            )
            assertEquals("{\"type\":\"KeepAlive\"}", frames.poll(3, TimeUnit.SECONDS))
            assertEquals("binary:0102", frames.poll(3, TimeUnit.SECONDS))
            assertEquals("{\"type\":\"CloseStream\"}", frames.poll(3, TimeUnit.SECONDS))
            assertEquals(SpeechEvent.Final("hello"), events.poll(3, TimeUnit.SECONDS))
            assertEquals(SpeechEvent.Completed, events.poll(3, TimeUnit.SECONDS))
            client.cancel()
        }
    }

    @Test
    fun `Codex leaves the language out of session start for Automatic`() {
        val transport = FakeTransport()
        CodexDictationClient(transport, "token", "auto", {}).also {
            transport.server.onOpen()
            it.cancel()
        }
        assertEquals(
            listOf(
                "{\"type\":\"session.start\",\"config\":{\"input_audio_format\":\"pcm16\",\"sample_rate_hz\":16000,\"num_channels\":1,\"max_buffer_size_bytes\":4194304,\"max_utterance_duration_ms\":30000,\"session_ttl_ms\":300000,\"provider_mode\":\"streaming_sse\",\"transcript_delivery_mode\":\"segment\",\"vad\":{\"type\":\"server_vad\",\"threshold\":0.5,\"prefix_padding_ms\":300,\"silence_duration_ms\":500}}}",
            ),
            transport.sent,
        )
    }

    @Test
    fun `Codex starts session buffers audio and closes after flush`() {
        val frames = LinkedBlockingQueue<String>()
        MockWebServer().use { server ->
            server.enqueue(
                MockResponse.Builder()
                    .addHeader("Sec-WebSocket-Protocol", "chatgpt-dictation")
                    .webSocketUpgrade(
                        object : WebSocketListener() {
                            override fun onMessage(webSocket: WebSocket, text: String) {
                                frames.add(text)
                                if (text.startsWith("{\"type\":\"session.start\""))
                                    webSocket.send("""{"type":"session.started"}""")
                                if (text == "{\"type\":\"session.close\"}") {
                                    webSocket.send(
                                        """{"type":"transcript.final","utterance_id":"1","text":"hello"}""",
                                    )
                                    webSocket.send(
                                        """{"type":"session.updated","session":{"status":"closed"}}""",
                                    )
                                    webSocket.close(1000, null)
                                }
                            }
                        },
                    )
                    .build(),
            )
            server.start()
            val events = LinkedBlockingQueue<SpeechEvent>()
            val client =
                CodexDictationClient(
                    webSocketTransport(server.url("/").toString()),
                    "secret",
                    "en",
                    events::add,
                    server.url("/dictation").toString().replaceFirst("http", "ws"),
                )
            client.sendAudio(byteArrayOf(1, 2))
            assertEquals(SpeechEvent.Connected, events.poll(3, TimeUnit.SECONDS))
            client.stop()
            val request = server.takeRequest()
            assertEquals(
                "chatgpt-dictation, openai-bearer.secret",
                request.headers["Sec-WebSocket-Protocol"],
            )
            assertEquals(
                "{\"type\":\"session.start\",\"config\":{\"input_audio_format\":\"pcm16\",\"sample_rate_hz\":16000,\"num_channels\":1,\"max_buffer_size_bytes\":4194304,\"max_utterance_duration_ms\":30000,\"session_ttl_ms\":300000,\"provider_mode\":\"streaming_sse\",\"transcript_delivery_mode\":\"segment\",\"vad\":{\"type\":\"server_vad\",\"threshold\":0.5,\"prefix_padding_ms\":300,\"silence_duration_ms\":500},\"language\":\"en\"}}",
                frames.poll(3, TimeUnit.SECONDS),
            )
            assertEquals(
                "{\"type\":\"audio.append\",\"audio\":\"AQI=\"}",
                frames.poll(3, TimeUnit.SECONDS),
            )
            assertEquals(
                "{\"type\":\"audio.flush\",\"reason\":\"client\"}",
                frames.poll(3, TimeUnit.SECONDS),
            )
            assertEquals("{\"type\":\"session.close\"}", frames.poll(3, TimeUnit.SECONDS))
            assertEquals(SpeechEvent.Final("hello"), events.poll(3, TimeUnit.SECONDS))
            assertEquals(SpeechEvent.Completed, events.poll(3, TimeUnit.SECONDS))
            client.cancel()
        }
    }
}
