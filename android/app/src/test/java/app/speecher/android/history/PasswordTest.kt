package app.speecher.android.history

import app.speecher.android.dictation.ActiveDictation
import app.speecher.android.dictation.DictationKeeper
import app.speecher.android.dictation.DictationState
import app.speecher.android.dictation.FieldSecrecy
import app.speecher.android.dictation.TargetApp
import app.speecher.android.dictation.TestDictation
import app.speecher.android.provider.SpeechProvider
import app.speecher.android.settings.SpeecherSettings
import app.speecher.protocol.ProviderFailureKind
import app.speecher.protocol.SpeechEvent
import kotlinx.coroutines.runBlocking
import mockwebserver3.MockResponse
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertTrue
import org.junit.Test

/** Passwords through services of both kinds, in each order a field can turn up. */
class PasswordTest : DictationRig() {
    @Test
    fun `a password left before its words arrive is stored nowhere`() {
        for (reached in listOf("at the tap", "mid-dictation")) {
            server.enqueue(
                MockResponse.Builder()
                    .body("{\"text\":\"hunter2\"}")
                    .headersDelay(300, java.util.concurrent.TimeUnit.MILLISECONDS)
                    .build(),
            )
            val session = dictate(if (reached == "at the tap") password else messages)
            session.focus(password)
            session.engine.insert()
            session.focus(messages)
            assertEquals(reached, "hunter2", session.awaitFailure().transcript)
            assertEquals(reached, emptyList<String?>(), entries().map { it.text })
            ActiveDictation.end()
            assertFalse(reached, onDisk("hunter2"))
        }
    }

    @Test
    fun `what is said once a password field has the focus never reaches the disk`() {
        val session = dictate()
        speak(3_000)
        voice = SECRET
        session.focus(password)
        speak(3_000)
        assertFalse(onDisk(SECRET))
        answer("my hunter2")
        session.engine.insert()
        waitUntil { committed.isNotEmpty() }
        assertEquals(listOf("my hunter2"), committed)
        waitUntil { runBlocking { store.use { records() } }.size == 1 }
        assertEquals(emptyList<HistoryEntry>(), entries())
        assertFalse(onDisk(SECRET))
    }

    @Test
    fun `a dictation that failed into a password field keeps what came before it, and says so`() {
        val session = dictate()
        speak(3_000)
        voice = SECRET
        session.focus(password)
        speak(2_000)
        refuse(500)
        session.engine.insert()
        assertEquals(null, session.awaitFailure().savedMillis)
        ActiveDictation.end("Canceled.")
        val entry = entries().single()
        assertTrue("${entry.stats.audioMillis}", entry.stats.audioMillis in 1_500..4_000)
        assertTrue(entry.problem!!.endsWith("What you said into a password field isn't saved."))
        assertFalse(onDisk(SECRET))
    }

    @Test
    fun `focusing a password field after a failure leaves its recording to try again`() {
        val session = dictate()
        speak(2_000)
        refuse(500)
        session.engine.insert()
        val saved = session.awaitFailure().savedMillis!!
        session.focus(password)
        assertEquals(1, audioFiles.size)
        assertTrue(onDisk(ORDINARY))
        answer("hello there")
        session.engine.retry()
        waitUntil { session.engine.state !is DictationState.Failed || committed.isNotEmpty() }
        waitUntil { committed.isNotEmpty() }
        assertEquals(listOf("hello there"), committed)
        assertTrue(saved >= 2_000)
        assertFalse(onDisk("hello there"))
    }

    @Test
    fun `with no service, Insert into a password field still sends all of it, from memory`() {
        // Its upload fails while paused, so from then on the dictation is only recorded.
        val session = dictate()
        speak(2_000)
        refuse(500)
        session.engine.pause()
        waitUntil { server.requestCount == 1 }
        session.engine.resume()
        voice = SECRET
        session.focus(password)
        speak(2_000)
        answer("all of it")
        session.engine.insert()
        waitUntil { committed.isNotEmpty() }
        assertEquals(listOf("all of it"), committed)
        server.takeRequest()
        // Four seconds of 16 kHz PCM16 are 128,000 bytes.
        assertTrue(server.takeRequest().bodySize > 120_000)
        assertFalse(onDisk(SECRET))
    }

    /** A dictation from [target] through a live service, which the test speaks for. */
    private fun live(target: TargetApp): TestDictation {
        val secrecy = FieldSecrecy(target.secure).apply { sees(target.secure) }
        val keeper =
            DictationKeeper(store, SpeecherSettings(), { target }, secrecy) {
                HistoryKeep.TextAndAudio
            }
        return TestDictation(
                secrecy = secrecy,
                transcribeAgain = { "my hunter2" },
                history = keeper,
            )
            .apply { engine.start(SpeechProvider.Claude) }
    }

    /** The microphone hears [sample] for three seconds. */
    private fun TestDictation.say(sample: Short) =
        repeat(30) {
            hear(
                *ByteArray(3_200) {
                    (if (it % 2 == 0) sample.toInt() else sample.toInt() shr 8).toByte()
                },
                level = 0.5f,
            )
        }

    private fun TestDictation.finish(words: String) {
        engine.insert()
        speak(SpeechEvent.Final(words))
        speak(SpeechEvent.Completed)
    }

    @Test
    fun `a live service's words from a password field tapped in are stored nowhere`() {
        val t = live(password)
        t.say(SECRET)
        t.finish("my hunter2")
        assertEquals(listOf("my hunter2"), t.commits)
        assertEquals(1, runBlocking { store.use { records() } }.size)
        assertEquals(emptyList<HistoryEntry>(), entries())
        assertFalse(onDisk(SECRET) || onDisk("hunter2"))
    }

    @Test
    fun `a password field reached and left before a live service's words arrive keeps them out`() {
        val t = live(messages)
        t.say(ORDINARY)
        t.secrecy.sees(password = true)
        t.say(SECRET)
        t.secrecy.sees(password = false)
        t.fieldTakesText = false
        t.finish("my hunter2")
        assertTrue((t.engine.state as DictationState.Failed).unsaved)
        t.engine.cancel()
        // What was said before it is still there to try again.
        assertEquals(HistoryOutcome.Unfinished, entries().single().outcome)
        assertTrue(onDisk(ORDINARY))
        assertFalse(onDisk(SECRET) || onDisk("hunter2"))
    }

    @Test
    fun `a password field focused after a live service failed leaves the recording, and gets the words`() {
        val t = live(messages)
        t.say(ORDINARY)
        t.engine.insert()
        t.speak(SpeechEvent.Failed(ProviderFailureKind.Server))
        t.secrecy.sees(password = true)
        assertEquals(3_000L, (t.engine.state as DictationState.Failed).savedMillis)
        assertEquals(1, audioFiles.size)
        t.engine.retry()
        assertEquals(listOf("my hunter2"), t.commits)
        assertEquals(emptyList<HistoryEntry>(), entries())
        assertFalse(onDisk("hunter2"))
    }
}
