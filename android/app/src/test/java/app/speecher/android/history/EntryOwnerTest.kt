package app.speecher.android.history

import android.database.sqlite.SQLiteDatabase
import app.speecher.android.dictation.ActiveDictation
import app.speecher.android.dictation.FieldSecrecy
import app.speecher.android.dictation.Recording
import kotlinx.coroutines.flow.first
import kotlinx.coroutines.runBlocking
import kotlinx.coroutines.withTimeout
import kotlinx.coroutines.withTimeoutOrNull
import org.junit.Assert.assertEquals
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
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
        val crashes = mutableListOf<Throwable>()
        Thread.setDefaultUncaughtExceptionHandler { _, error -> crashes += error }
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
        assertEquals(emptyList<Throwable>(), crashes)
        assertEquals(HistoryOutcome.Unfinished, entries().single().outcome)
        assertEquals(1, audioFiles.size)
    }

    @Test
    fun `a database that won't open crashes nothing, and its recordings turn up once it does`() {
        val database = app.getDatabasePath("history.sqlite3")
        store.close()
        app.deleteDatabase("history.sqlite3")
        // A folder in its place, so SQLite can't open it.
        database.mkdirs()
        store = HistoryStore(app)
        assertNull(
            runBlocking {
                withTimeoutOrNull(500) {
                    store.observe(emptyList()) { records() }.first { it.isNotEmpty() }
                }
            },
        )
        val file = store.audioFile("orphan.wav")
        val ordinary = FieldSecrecy(false).apply { sees(password = false) }
        Recording(file, ordinary) {}
            .run {
                hear(ByteArray(64_000) { 1 })
                close()
            }
        file.setLastModified(System.currentTimeMillis() - 3_600_000)
        store.close()
        database.delete()
        store = HistoryStore(app)
        store.applyRetention()
        val found = entries().single()
        assertEquals(HistoryOutcome.Unfinished to "orphan.wav", found.outcome to found.audio)
        assertTrue(found.stats.audioMillis == 2_000L)
    }
}
