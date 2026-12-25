package app.speecher.android.history

import app.speecher.android.dictation.ActiveDictation
import app.speecher.android.dictation.DictationState
import kotlinx.coroutines.runBlocking
import mockwebserver3.MockResponse
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertTrue
import org.junit.Test

/** Passwords through a service that transcribes uploads, in each order a field can turn up. */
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
}
