package app.speecher.android.history

import android.database.sqlite.SQLiteDatabase
import app.speecher.android.dictation.ActiveDictation
import kotlinx.coroutines.flow.first
import kotlinx.coroutines.runBlocking
import kotlinx.coroutines.withTimeout
import org.junit.Assert.assertEquals
import org.junit.Test

/** Who may write an entry: its panel until the session ends, then History. */
class EntryOwnerTest : DictationRig() {
    @Test
    fun `an entry is the panel's until its session ends, so both can't try it again`() {
        refuse(500)
        val session = dictate()
        speak(2_000)
        session.engine.insert()
        session.awaitFailure()
        assertEquals(emptyList<HistoryEntry>(), entries())
        answer("from the panel")
        session.engine.retry()
        waitUntil { entries().isNotEmpty() }
        assertEquals("from the panel", entries().single().text)
        ActiveDictation.end()
        assertEquals("from the panel", entries().single().text)
    }

    @Test
    fun `words the field refused belong to History once the panel is gone`() {
        answer("hello there")
        val session = dictate()
        session.engine.insert()
        session.focus(messages.copy(packageName = "org.example.other"))
        session.awaitFailure()
        ActiveDictation.end()
        val entry = entries().single()
        assertEquals(HistoryOutcome.Undelivered to "hello there", entry.outcome to entry.text)
    }

    @Test
    fun `a write that fails as History tries again crashes nothing and keeps the recording`() {
        refuse(500)
        val session = dictate()
        speak(2_000)
        session.engine.insert()
        session.awaitFailure()
        ActiveDictation.end()
        val id = entries().single().id
        // Stands for a full disk: SQLite refuses each update.
        val other =
            SQLiteDatabase.openDatabase(
                app.getDatabasePath("history.sqlite3").path,
                null,
                SQLiteDatabase.OPEN_READWRITE,
            )
        other.execSQL(
            "CREATE TRIGGER full BEFORE UPDATE ON entries BEGIN SELECT RAISE(ABORT, 'full'); END",
        )
        answer("found again")
        val again = TranscribeSaved(app, store)
        again.transcribe(id)
        runBlocking { withTimeout(10_000) { again.running.first { it.isEmpty() } } }
        Thread.sleep(100)
        other.execSQL("DROP TRIGGER full")
        other.close()
        assertEquals(HistoryOutcome.Unfinished, entries().single().outcome)
        assertEquals(1, audioFiles.size)
    }
}
