package app.speecher.android.dictation

import app.speecher.android.provider.CleanupProvider
import app.speecher.android.provider.SpeechProvider
import app.speecher.protocol.CodexDictationClient
import app.speecher.protocol.ProviderFailure
import app.speecher.protocol.ProviderFailureKind
import app.speecher.protocol.SpeechClient
import app.speecher.protocol.SpeechEvent
import app.speecher.protocol.WebSocketTransport
import java.io.IOException
import java.util.Base64
import org.junit.Assert.assertEquals
import org.junit.Assert.assertTrue
import org.junit.Test

/** Every word once, however often the service's stream ends. */
class SpeechStreamsTest {
    /** Each service hears "1 2 3", a word for each second of audio, which its samples number. */
    private abstract inner class Service : SpeechClient {
        var heardBytes = 0L
        override var answeredBytes = 0L
        private val seconds = linkedSetOf<Int>()

        fun words() = seconds.joinToString(" ").also { seconds.clear() }

        fun take(pcm: ByteArray) {
            heardBytes += pcm.size
            val second = (pcm[0].toInt() and 255) or (pcm[1].toInt() shl 8)
            if (second > 0) seconds += second
        }

        override fun cancel() {}
    }

    /** Finishes a sentence each full second, as Claude at a pause. */
    private inner class Live(val events: (SpeechEvent) -> Unit) : Service() {
        /** Once asked to stop, it says nothing more. */
        var stuck = false

        init {
            services += this
        }

        override fun sendAudio(pcm: ByteArray) {
            take(pcm)
            if (heardBytes % 32_000 != 0L) return
            answeredBytes = heardBytes
            events(SpeechEvent.Final(words()))
        }

        override fun stop() {
            if (stuck) return
            words().takeIf(String::isNotEmpty)?.let { events(SpeechEvent.Final(it)) }
            events(SpeechEvent.Completed)
        }
    }

    private val services = mutableListOf<Service>()
    private var spoken = 0
    private val dropped =
        SpeechEvent.Failed(ProviderFailureKind.Network, "closed 1006", retryable = true)

    private fun dictation(
        again: (ByteArray) -> String = { throw IOException("offline") },
        refine: (String) -> String = { it },
        provider: SpeechProvider = SpeechProvider.Claude,
        service: ((SpeechEvent) -> Unit) -> SpeechClient = ::Live,
    ) =
        TestDictation(
                refine = { _, raw, _, _ -> refine(raw) },
                speechClient = { events ->
                    service(events).also { events(SpeechEvent.Connected) }
                },
                transcribeAgain = again,
            )
            .apply { engine.start(provider) }

    /** Speaks for [tenths] of a second, on from what was said. Each ten seconds end in a pause. */
    private fun TestDictation.say(tenths: Int) =
        repeat(tenths) {
            val second = spoken / 10 + 1
            val sample = if (spoken % 100 >= 97) 0 else second
            hear(
                *ByteArray(3_200) { (if (it % 2 == 0) sample else sample shr 8).toByte() },
                level = 0.5f,
            )
            spoken++
            if (spoken % 10 == 0) seconds++
        }

    private fun drop(by: SpeechEvent = dropped) = (services.last() as Live).events(by)

    private fun seconds(count: Int) = (1..count).joinToString(" ")

    /** What Insert commits, how much audio was sent more than once, and how long Insert waited. */
    private fun TestDictation.insert(): Triple<String?, Double, Long> {
        val before = pauses.sum()
        engine.insert()
        val again = (services.sumOf { it.heardBytes } - spoken * 3_200) / 32_000.0
        return Triple(commits.lastOrNull(), again, pauses.sum() - before)
    }

    @Test
    fun `a drop in the first minute of ten costs half a second of audio, and Insert no wait`() {
        val t = dictation()
        t.say(305)
        drop()
        t.say(5_695)
        assertEquals(Triple(seconds(600), 0.5, 0L), t.insert())
        assertEquals(false, t.inserted.single().wordsMissing)
    }

    @Test
    fun `two drops, one while the last one's audio is heard again, lose and double nothing`() {
        val t = dictation()
        t.say(305)
        drop()
        t.say(3)
        drop()
        t.say(292)
        assertEquals(seconds(60) to false, t.insert().first to t.inserted.single().wordsMissing)
        assertEquals(listOf(1_000L, 3_000L), t.pauses)
    }

    @Test
    fun `a drop during a pause is made up for before the resume's words`() {
        val t = dictation()
        t.say(205)
        (services.last() as Live).stuck = true
        t.engine.pause()
        t.engine.resume()
        t.say(195)
        drop()
        assertEquals(seconds(40), t.insert().first)
    }

    /** ChatGPT's side of a session, which ends by itself after [lastsTenths], if ever. */
    private inner class ChatGpt(private val lastsTenths: Int = Int.MAX_VALUE) :
        Service(), WebSocketTransport {
        private lateinit var server: WebSocketTransport.Listener
        private var utterance = 0
        private var begun = false
        var closes = true

        init {
            services += this
        }

        private fun say(type: String, text: String = "") =
            server.onText("""{"type":"$type","utterance_id":"$utterance","text":"$text"}""")

        fun goLive() = say("session.started")

        override fun open(
            url: String,
            headers: Map<String, String>,
            subprotocol: String?,
            listener: WebSocketTransport.Listener,
        ) {
            server = listener
        }

        override fun sendText(text: String): Boolean {
            when {
                "audio.append" in text -> {
                    if (!begun) say("speech.started")
                    begun = true
                    take(Base64.getDecoder().decode(text.substringAfter("audio\":\"").dropLast(2)))
                    if (heardBytes == lastsTenths * 3_200L) server.onClosed(1000, "")
                }
                "audio.flush" in text && begun -> {
                    val words = words()
                    say("transcript.final", words)
                    utterance++
                    begun = false
                }
                "session.close" in text && closes ->
                    server.onText("""{"type":"session.updated","session":{"status":"closed"}}""")
            }
            return true
        }

        override fun sendBinary(bytes: ByteArray) = true

        override fun close(code: Int, reason: String?) {}

        override fun cancel() {}

        override fun sendAudio(pcm: ByteArray) = error("Not a client")

        override fun stop() = error("Not a client")
    }

    @Test
    fun `ChatGPT ending its session at 5 minutes costs only what it hadn't answered`() {
        val t =
            dictation(provider = SpeechProvider.ChatGpt) { events ->
                val chatGpt = ChatGpt(lastsTenths = 2_950)
                CodexDictationClient(
                        chatGpt,
                        "token",
                        "en",
                        events,
                        clock = { spoken * 100_000_000L },
                    )
                    .also { chatGpt.goLive() }
            }
        t.say(2_949)
        // Fifteen seconds since the last utterance ended, sent on while the person talks.
        t.say(651)
        assertEquals(Triple(seconds(360), 15.0, 0L), t.insert())
        assertEquals(
            listOf(360_000L to false),
            t.inserted.map { it.audioMillis to it.wordsMissing },
        )
    }

    @Test
    fun `a service that never ends its stream after Insert still leaves every word delivered`() {
        val claude = dictation()
        claude.say(305)
        (services.last() as Live).stuck = true
        claude.engine.insert()
        assertEquals(emptyList<String>(), claude.commits)
        // Its timeout; the next stream gets the half second it never answered.
        drop(SpeechEvent.Failed(ProviderFailureKind.Timeout, "no close in 5s", retryable = true))
        assertEquals(
            listOf(seconds(31) to false),
            claude.inserted.map { it.text to it.wordsMissing },
        )

        services.clear()
        spoken = 0
        val chatGpt =
            dictation(provider = SpeechProvider.ChatGpt) { events ->
                val service = ChatGpt().apply { closes = false }
                CodexDictationClient(service, "token", "en", events, closeTimeoutMillis = 50).also {
                    service.goLive()
                }
            }
        chatGpt.say(305)
        chatGpt.engine.insert()
        val deadline = System.nanoTime() + 5_000_000_000
        while (chatGpt.commits.isEmpty() && System.nanoTime() < deadline) Thread.sleep(5)
        // It never does, so the third stream's words are all there will be.
        assertEquals(listOf(seconds(31)), chatGpt.commits)
    }

    @Test
    fun `audio a resume heard while the paused stream couldn't open is sent, in order`() {
        val tasks = ManualExecutor()
        val t =
            TestDictation(
                executor = tasks,
                speechClient = { events -> Live(events).also { events(SpeechEvent.Connected) } },
            )
        t.engine.start(SpeechProvider.Claude)
        tasks.runAll()
        t.say(10)
        t.engine.pause()
        // Its connection is still opening through a pause, a resume and another pause.
        t.connectFailure = IOException("offline")
        t.engine.resume()
        val connection = tasks.takeFirst()
        tasks.runNext() // The microphone.
        t.say(10)
        t.engine.pause()
        t.engine.resume()
        tasks.runNext()
        t.say(10)
        t.engine.pause()
        connection.run()
        t.connectFailure = null
        t.engine.resume()
        tasks.runAll()
        t.say(10)
        t.engine.insert()
        assertEquals(listOf("1 2 3 4"), t.commits)
    }

    @Test
    fun `a service that ends its stream at once is not opened for ever, and a lasting one is`() {
        val refusing = dictation { events ->
            Live(events).also { events(SpeechEvent.Connected) }
        }
        repeat(3) {
            refusing.say(1)
            drop(SpeechEvent.Completed)
        }
        assertEquals(listOf(1_000L, 3_000L), refusing.pauses)
        assertEquals(
            ListeningNotice.OnlyRecording,
            (refusing.engine.state as DictationState.Listening).notice,
        )

        services.clear()
        spoken = 0
        // Three drops ten minutes apart are no reason to give up on it.
        val lasting = dictation()
        repeat(3) {
            lasting.say(6_005)
            drop()
        }
        assertEquals(seconds(1_802), lasting.insert().first)
    }

    @Test
    fun `when nobody hears the end, the words so far go in as tapped, and the recording waits`() {
        val t =
            dictation(
                again = { throw ProviderFailure(ProviderFailureKind.Server, "HTTP 500") },
                refine = { "$it, refined" },
            )
        t.say(20)
        // Out of tries, then with no service at all.
        drop(SpeechEvent.Failed(ProviderFailureKind.RateLimited))
        t.say(20)
        t.engine.insertRefined(CleanupProvider.Claude)
        assertEquals(listOf("1 2, refined"), t.commits)
        assertEquals(true, t.inserted.single().wordsMissing)
        assertEquals(128_044L, t.file.length())
    }

    @Test
    fun `the words so far can be taken while the service hears the rest again`() {
        // While the whole recording is sent, and while a stream hears the end again.
        for (whole in listOf(true, false)) {
            services.clear()
            spoken = 0
            val tasks = ManualExecutor()
            val t =
                TestDictation(
                    executor = tasks,
                    speechClient = { events ->
                        Live(events).also { events(SpeechEvent.Connected) }
                    },
                )
            t.engine.start(SpeechProvider.Claude)
            tasks.runAll()
            t.say(25)
            if (whole) drop(SpeechEvent.Failed(ProviderFailureKind.RateLimited))
            (services.last() as Live).stuck = true
            t.engine.insert()
            if (!whole) drop()
            assertTrue(t.engine.state.offersInsert)
            assertEquals(false, t.engine.insert())
            assertEquals(listOf("1 2"), t.commits)
            assertEquals(true, t.inserted.single().wordsMissing)
            tasks.runAll()
            assertEquals(1, t.commits.size)
        }
    }

    @Test
    fun `a microphone gone for good lets the last words in, and Insert takes them as all of them`() {
        val t = dictation()
        t.say(25)
        // It fails each time it is opened again.
        t.microphoneFailure = IllegalStateException("Microphone unavailable")
        t.engine.pause()
        t.engine.resume()
        val failed = t.engine.state as DictationState.Failed
        assertEquals(
            FailureReason.MicrophoneUnavailable to "1 2 3",
            failed.run { reason to transcript },
        )
        assertEquals(emptyList<String>(), t.commits)
        t.engine.insert()
        assertEquals(listOf("1 2 3" to false), t.inserted.map { it.text to it.wordsMissing })
    }

    @Test
    fun `Insert after a failed cleanup still says that words are missing`() {
        val t = dictation(refine = { throw IOException("offline") })
        t.say(20)
        drop(SpeechEvent.Failed(ProviderFailureKind.RateLimited))
        t.say(20)
        t.engine.insertRefined(CleanupProvider.Claude)
        assertTrue((t.engine.state as DictationState.Failed).reason is FailureReason.Cleanup)
        t.engine.insert()
        assertEquals(listOf("1 2" to true), t.inserted.map { it.text to it.wordsMissing })
    }

    /** A dictation of a second, whose streams say only what the test has them say. */
    private fun scripted(secrecy: FieldSecrecy = FieldSecrecy(false).apply { sees(false) }) =
        TestDictation(secrecy = secrecy).apply {
            engine.start(SpeechProvider.Claude)
            speak(SpeechEvent.Connected)
            say(10)
        }

    @Test
    fun `the words of the stream that heard it again go in, though the lost one had more`() {
        val t = scripted()
        t.speak(SpeechEvent.Partial("send it to the the store"))
        t.engine.insert()
        t.speak(dropped)
        // As Claude says it, less the silence that ended the sentence.
        t.client.answeredBytes = 22_400
        t.speak(SpeechEvent.Final("send it to the store"))
        t.speak(SpeechEvent.Completed)
        assertEquals(
            listOf("send it to the store" to false),
            t.inserted.map { it.text to it.wordsMissing },
        )
    }

    @Test
    fun `lost words aren't put back over those a later stream finished for part of that audio`() {
        val t = scripted()
        t.speak(SpeechEvent.Partial("send it to the the store on on Monday"))
        t.engine.insert()
        t.speak(dropped)
        t.client.answeredBytes = 16_000
        t.speak(SpeechEvent.Final("send it to the store"))
        t.speak(dropped)
        t.speak(SpeechEvent.Completed)
        assertEquals(
            listOf("send it to the store" to true),
            t.inserted.map { it.text to it.wordsMissing },
        )
    }

    @Test
    fun `a pause whose stream had to be opened again doesn't stay reconnecting`() {
        val t = scripted()
        t.engine.pause()
        t.speak(dropped)
        assertTrue((t.engine.state as DictationState.Listening).reconnecting)
        // Told to end before it was live, it never says it connected.
        t.speak(SpeechEvent.Completed)
        assertEquals(DictationState.Listening(paused = true), t.engine.state)
    }

    @Test
    fun `a service that can't be reached is given up on, however long each try hangs`() {
        val t = scripted()
        t.speak(dropped)
        repeat(2) {
            assertTrue((t.engine.state as DictationState.Listening).reconnecting)
            t.say(110)
            t.speak(
                SpeechEvent.Failed(ProviderFailureKind.Timeout, "no connect", retryable = true),
            )
        }
        val state = t.engine.state as DictationState.Listening
        assertEquals(ListeningNotice.OnlyRecording, state.notice)
    }

    @Test
    fun `words put back for a stream that heard none stay on the panel where nothing is saved`() {
        val t = scripted(FieldSecrecy(true))
        t.speak(SpeechEvent.Partial("correct horse"))
        t.engine.insert()
        t.speak(dropped)
        // Its Insert says what it costs while the audio is heard again.
        val listening = t.engine.state as DictationState.Listening
        assertEquals(
            true to ListeningNotice.RestUnsaved,
            listening.run { offersInsert to notice },
        )
        t.speak(SpeechEvent.Completed)
        assertEquals(emptyList<String>(), t.commits)
        val failed = t.engine.state as DictationState.Failed
        assertEquals("correct horse" to true, failed.run { transcript to unsaved })
    }
}
