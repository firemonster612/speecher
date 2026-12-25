package app.speecher.android.history

import app.speecher.android.dictation.ActiveDictation
import app.speecher.android.dictation.DictationState
import app.speecher.android.dictation.latestTranscript
import kotlinx.coroutines.flow.first
import kotlinx.coroutines.runBlocking
import kotlinx.coroutines.withTimeoutOrNull
import org.junit.Assert.assertEquals
import org.junit.Assert.assertNull
import org.junit.Test

/** Dictations while the History database can't be opened. */
class BrokenHistoryTest : DictationRig() {
    private val database = app.getDatabasePath("history.sqlite3")

    init {
        // A folder in its place, so SQLite can't open it.
        database.mkdirs()
    }

    /** The app starts again an hour later, with a database that opens. */
    private fun mend() {
        ActiveDictation.end()
        store.close()
        database.delete()
        audioFiles.forEach { it.setLastModified(System.currentTimeMillis() - 3_600_000) }
        store = HistoryStore(app)
        store.applyRetention()
    }

    @Test
    fun `a dictation that failed is there once the database opens, and nothing crashes`() {
        assertNull(
            runBlocking {
                withTimeoutOrNull(200) {
                    store.observe(emptyList()) { records() }.first { it.isNotEmpty() }
                }
            },
        )
        refuse(500)
        val session = dictate()
        speak(2_000)
        session.engine.insert()
        session.awaitFailure()
        mend()
        val found = entries().single()
        assertEquals(HistoryOutcome.Unfinished to 1, found.outcome to audioFiles.size)
    }

    @Test
    fun `a delivered dictation leaves no audio, and its words to copy`() {
        for (keeps in listOf(HistoryKeep.Nothing, HistoryKeep.Stats, HistoryKeep.Text)) {
            keep(keeps)
            answer("hello there")
            val session = dictate()
            speak(1_500)
            session.engine.insert()
            waitUntil { committed.isNotEmpty() }
            waitUntil { audioFiles.isEmpty() }
            assertEquals(keeps.name, "hello there", latestTranscript?.text)
            ActiveDictation.end()
            committed.clear()
        }
        mend()
        assertEquals(emptyList<HistoryEntry>(), entries())
    }

    @Test
    fun `words the field refused are said to be unsaved, and can be copied`() {
        answer("hello there")
        val session = dictate()
        session.engine.insert()
        session.focus(messages.copy(packageName = "org.example.other"))
        waitUntil { (session.engine.state as? DictationState.Failed)?.unsaved == true }
        assertEquals("hello there", latestTranscript?.text)
        assertEquals(1, audioFiles.size)
    }
}
