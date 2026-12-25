package app.speecher.protocol

import org.junit.jupiter.api.Assertions.assertEquals
import org.junit.jupiter.api.Assertions.assertTrue
import org.junit.jupiter.api.Test
import org.junit.jupiter.api.assertThrows

class RecordedSpeechTest {
    /** A speech service that answers each piece of audio, and its end, as a test says. */
    private class Service(
        private val events: (SpeechEvent) -> Unit,
        private val onAudio: Service.() -> Unit = {},
        private val onStop: Service.() -> Unit,
    ) : SpeechClient {
        val heard = mutableListOf<Byte>()
        var cancelled = false

        fun say(event: SpeechEvent) = events(event)

        override fun sendAudio(pcm: ByteArray) {
            heard += pcm.toList()
            onAudio()
        }

        override fun stop() = onStop()

        override fun cancel() {
            cancelled = true
        }
    }

    // 250 ms, so three pieces: 100, 100 and 50 ms.
    private val recording = ByteArray(8_000) { (it % 100).toByte() }
    private val pauses = mutableListOf<Long>()
    private val services = mutableListOf<Service>()

    private fun transcribe(
        cancellation: Cancellation = Cancellation(),
        atOnce: Boolean = false,
        service: ((SpeechEvent) -> Unit) -> Service,
    ) =
        transcribeRecording(recording::inputStream, atOnce, cancellation, pauses::add) {
            service(it).also(services::add)
        }

    @Test
    fun `a recording goes to a live stream whole, paced, and its sentences come back joined`() {
        val text = transcribe { events ->
            Service(events) {
                say(SpeechEvent.Final("Hello there."))
                say(SpeechEvent.Final("How are you?"))
                say(SpeechEvent.Completed)
            }
        }
        assertEquals("Hello there. How are you?", text)
        assertEquals(recording.toList(), services.single().heard)
        assertEquals(listOf(12L, 12L, 12L), pauses)
        assertTrue(services.single().cancelled)
    }

    @Test
    fun `a stream that drops or ends early starts over from the beginning, without its words`() {
        val text = transcribe { events ->
            when (services.size) {
                0 ->
                    Service(events) {
                        say(SpeechEvent.Final("Half of"))
                        say(SpeechEvent.Failed(ProviderFailureKind.Network, "closed", true))
                    }
                1 -> Service(events, onAudio = { say(SpeechEvent.Completed) }) {}
                else ->
                    Service(events) {
                        say(SpeechEvent.Final("All of it."))
                        say(SpeechEvent.Completed)
                    }
            }
        }
        assertEquals("All of it.", text)
        assertEquals(recording.toList(), services.last().heard)
        assertEquals(listOf(1_000L, 3_000L), pauses.filter { it != 12L })
    }

    @Test
    fun `a service that turns the recording away is asked once, and one that keeps dropping thrice`() {
        fun failure(retryable: Boolean): Pair<ProviderFailureKind, Int> {
            services.clear()
            val failure =
                assertThrows<ProviderFailure> {
                    transcribe(atOnce = true) { events ->
                        Service(events) {
                            say(
                                SpeechEvent.Failed(ProviderFailureKind.RateLimited, "", retryable),
                            )
                        }
                    }
                }
            return failure.kind to services.size
        }
        assertEquals(ProviderFailureKind.RateLimited to 1, failure(retryable = false))
        assertEquals(ProviderFailureKind.RateLimited to 3, failure(retryable = true))
    }

    @Test
    fun `cancelling ends the wait for the service's answer`() {
        val cancellation = Cancellation()
        val failure =
            assertThrows<ProviderFailure> {
                transcribe(cancellation) { events -> Service(events) { cancellation.cancel() } }
            }
        assertEquals(ProviderFailureKind.Cancelled, failure.kind)
        assertEquals(1, services.size)
    }
}
