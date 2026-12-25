package app.speecher.android.history

import app.speecher.android.TestSpeecherApplication
import app.speecher.android.dictation.DictationRecord
import app.speecher.android.dictation.FieldSecrecy
import app.speecher.android.dictation.Recording
import app.speecher.android.speecher
import java.io.File
import java.time.LocalDate
import java.time.LocalDateTime
import kotlinx.coroutines.async
import kotlinx.coroutines.flow.first
import kotlinx.coroutines.flow.take
import kotlinx.coroutines.flow.toList
import kotlinx.coroutines.runBlocking
import kotlinx.coroutines.yield
import org.junit.After
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Test
import org.junit.runner.RunWith
import org.robolectric.RobolectricTestRunner
import org.robolectric.RuntimeEnvironment

@RunWith(RobolectricTestRunner::class)
class HistoryStoreTest {
    private val app = RuntimeEnvironment.getApplication()
    private var store = HistoryStore(app)

    @After fun close() = store.close()

    private fun <T> ask(block: History.() -> T): T = runBlocking { store.use(block) }

    /** The process starts anew. */
    private fun restart() {
        store.close()
        store = HistoryStore(app)
    }

    private val noon = LocalDateTime.of(2026, 12, 20, 12, 0)

    private fun entry(
        text: String,
        app: String = "Messages",
        at: LocalDateTime = noon,
        kept: HistoryKeep = HistoryKeep.TextAndAudio,
        audio: String? = null,
        rawText: String = text,
    ) =
        HistoryEntry(
            outcome = HistoryOutcome.Delivered,
            stats =
                DictationRecord(
                    at,
                    1_500,
                    2,
                    app,
                    "personal",
                    "",
                    listOf("Claude"),
                    listOf("ChatGpt", "Claude"),
                ),
            kept = kept,
            packageName = "org.example.app",
            text = text,
            rawText = rawText,
            audio = audio,
        )

    private fun unfinished(audio: String, outcome: HistoryOutcome = HistoryOutcome.Unfinished) =
        entry("", audio = audio).copy(outcome = outcome, text = null, rawText = null)

    /** An audio file of [millis] as a process that died leaves it: its header says 0. */
    private fun audio(name: String, millis: Int = 1_000): File {
        val ordinary = FieldSecrecy(false).apply { sees(password = false) }
        Recording(store.audioFile(name), ordinary) {}
            .run {
                hear(ByteArray(millis * 32) { 1 })
                settle()
            }
        return store.audioFile(name)
    }

    private fun texts(query: HistoryQuery = HistoryQuery()) = ask { entries(query) }.map { it.text }

    @Test
    fun `an entry comes back as it was put, without what its level doesn't keep`() {
        val full = entry("Hello there.", rawText = "hello there", audio = "a.wav")
        val ids = ask {
            listOf(
                put(full),
                put(full.copy(kept = HistoryKeep.Text)),
                put(full.copy(kept = HistoryKeep.Stats)),
            )
        }
        assertEquals(
            listOf(
                full.copy(id = ids[0]),
                full.copy(id = ids[1], kept = HistoryKeep.Text, audio = null),
                full.copy(
                    id = ids[2],
                    kept = HistoryKeep.Stats,
                    audio = null,
                    text = null,
                    rawText = null,
                    packageName = "",
                ),
            ),
            ask { ids.map(::entry) },
        )
        // The list has no use for one without words; Insights counts it all the same.
        assertEquals(listOf(ids[1], ids[0]), ask { entries(HistoryQuery()) }.map { it.id })
        assertEquals(3, ask { records() }.size)
    }

    @Test
    fun `a search finds every word anywhere, in any case and order, and a quoted phrase as written`() {
        ask {
            put(entry("Meet Priya on Thursday"))
            put(entry("Priya said on Monday", "Mail"))
            put(entry("ÜBER die Brücke", rawText = "uber the bridge"))
            put(entry("100% sure_thing"))
        }
        val found =
            listOf(
                    "priya",
                    "THURS priya",
                    "\"priya on\"",
                    "mail priya",
                    "über",
                    "bridge",
                    "0% _",
                    "priya nobody",
                    "\"on",
                )
                .associateWith { search -> texts(HistoryQuery(search)).map { it!!.take(5) } }
        assertEquals(
            mapOf(
                "priya" to listOf("Priya", "Meet "),
                "THURS priya" to listOf("Meet "),
                "\"priya on\"" to listOf("Meet "),
                "mail priya" to listOf("Priya"),
                "über" to listOf("ÜBER "),
                "bridge" to listOf("ÜBER "),
                "0% _" to listOf("100% "),
                "priya nobody" to emptyList(),
                "\"on" to listOf("Priya", "Meet "),
            ),
            found,
        )
    }

    @Test
    fun `filters and the page narrow the list, newest first`() {
        ask {
            put(entry("one", "Mail", LocalDateTime.of(2026, 12, 18, 23, 59, 59)))
            put(entry("two", "Mail", LocalDateTime.of(2026, 12, 19, 0, 0)))
            put(entry("three", "Chat", LocalDateTime.of(2026, 12, 20, 23, 59)))
        }
        val nineteenth = LocalDateTime.of(2026, 12, 19, 0, 0)
        assertEquals(listOf("two", "one"), texts(HistoryQuery(app = "Mail")))
        assertEquals(listOf("three", "two"), texts(HistoryQuery(limit = 2)))
        assertEquals(
            listOf("two"),
            texts(HistoryQuery(dates = HistoryDates(nineteenth, nineteenth.plusDays(1)))),
        )
        assertEquals(emptyList<String>(), texts(HistoryQuery(profile = "work")))
        assertEquals(listOf("Mail", "Chat"), ask { apps() })
        assertEquals(listOf("personal"), ask { profiles() })
    }

    @Test
    fun `the list follows each change`() = runBlocking {
        val seen = async {
            store.observe(emptyList()) { entries(HistoryQuery()).map { it.text } }.take(2).toList()
        }
        store.observe(emptyList()) { entries(HistoryQuery()) }.first()
        yield()
        ask { put(entry("new")) }
        assertEquals(listOf(emptyList(), listOf("new")), seen.await())
    }

    @Test
    fun `a deleted entry can be restored until Speecher starts again`() {
        val file = audio("a.wav")
        val id = ask { put(entry("oops", audio = "a.wav")) }
        ask { delete(id) }
        assertEquals(emptyList<String>(), texts())
        assertEquals(0, ask { records() }.size)
        ask { restore(id) }
        assertEquals(listOf("oops"), texts())
        ask { delete(id) }
        restart()
        ask { restore(id) }
        assertEquals(emptyList<String>(), texts())
        assertFalse(file.exists())
    }

    @Test
    fun `a dictation the process died in waits with its audio, and one that heard nothing goes`() {
        val file = audio("cut-off.wav", 2_500)
        // Starting again applies retention as of today.
        val yesterday = LocalDate.now().minusDays(1)
        val id = ask {
            val running = unfinished("cut-off.wav", HistoryOutcome.Running)
            put(running.copy(stats = running.stats.copy(yesterday.atTime(12, 0), audioMillis = 0)))
        }
        ask { put(unfinished("nothing.wav", HistoryOutcome.Running)) }
        assertEquals(0, ask { entries(HistoryQuery()) }.size)
        restart()
        val found = ask { entries(HistoryQuery()) }.single()
        assertEquals(id, found.id)
        assertEquals(HistoryOutcome.Unfinished, found.outcome)
        assertNull(found.problem)
        assertEquals(2_500, found.stats.audioMillis)
        assertEquals(yesterday.atTime(12, 0, 2), found.stats.finishedAt)
        // The header now says how much audio follows, for players: 80,000 bytes, little-endian.
        assertEquals(
            listOf(0x80, 0x38, 0x01, 0x00),
            file.readBytes().slice(40..43).map { it.toInt() and 0xff },
        )
        assertEquals(0, ask { records() }.size)
    }

    @Test
    fun `retention takes audio, then text, and an unfinished one after 7 days whatever the settings`() {
        fun daysAgo(days: Long) = noon.minusDays(days)
        val files = listOf("8", "2", "unfinished-8", "unfinished-6").map(::audio)
        ask {
            put(entry("91 days", at = daysAgo(91)))
            put(entry("8 days", at = daysAgo(8), audio = "8"))
            put(entry("2 days", at = daysAgo(2), audio = "2"))
            put(unfinished("unfinished-8").let { it.copy(stats = it.stats.copy(daysAgo(8))) })
            put(unfinished("unfinished-6").let { it.copy(stats = it.stats.copy(daysAgo(6))) })
            prune(HistorySettings(HistoryKeep.TextAndAudio), noon)
        }
        assertEquals(listOf(null, "2 days", "8 days"), texts())
        assertEquals(listOf(false, true, false, true), files.map(File::exists))
        assertEquals(3, ask { records() }.size)
        // Until deleted, but for the unfinished one.
        ask { prune(HistorySettings(textDays = 0, audioDays = 0), noon.plusYears(5)) }
        assertEquals(listOf("2 days", "8 days"), texts())
        assertTrue(files[1].exists())
    }

    @Test
    fun `retention runs as the process starts, whatever it starts for`() {
        val file = audio("old.wav")
        val old = LocalDateTime.now().minusDays(8)
        ask { put(unfinished("old.wav").let { it.copy(stats = it.stats.copy(old)) }) }
        (app as TestSpeecherApplication).start()
        val deadline = System.nanoTime() + 5_000_000_000
        while (file.exists() && System.nanoTime() < deadline) Thread.sleep(5)
        assertFalse(file.exists())
        app.speecher.history.close()
    }

    @Test
    fun `clearing takes the words and audio of its days, and the stats when asked`() {
        val files = listOf("a", "b", "waiting").map(::audio)
        ask {
            put(entry("older", at = noon.minusDays(3), audio = "a"))
            put(entry("newer", audio = "b"))
            put(entry("counted", kept = HistoryKeep.Stats))
            put(unfinished("waiting"))
        }
        val twentieth = HistoryDates(from = LocalDateTime.of(2026, 12, 20, 0, 0))
        assertEquals(2 to 3, ask { count(twentieth, false) to count(twentieth, true) })
        ask { clear(twentieth, withStats = false) }
        assertEquals(listOf("older"), texts())
        assertEquals(listOf(true, false, false), files.map(File::exists))
        assertEquals(3, ask { records() }.size)
        ask { clear(HistoryDates(), withStats = true) }
        assertEquals(0, ask { records() }.size)
        assertFalse(files[0].exists())
        restart()
        val database = app.getDatabasePath("history.sqlite3").readBytes().decodeToString()
        assertFalse("older" in database || "newer" in database)
    }

    @Test
    fun `the insights log comes in once, oldest first, as stats`() {
        store.close()
        app.deleteDatabase("history.sqlite3")
        val log = File(app.filesDir, "insights.jsonl")
        val lines =
            """
            {"finishedAt":"2026-10-04T10:00:00","audioMs":38000,"words":90,"app":"Mail","profile":"custom_notes","profileName":"Notes","speechProviders":["ChatGpt"],"refinementProviders":["Claude"]}
            {"finishedAt":"2026-10
            {"finishedAt":"2026-10-03T09:55:00","audioMs":1000,"words":2,"app":"Chat","profile":"personal"}

            """
                .trimIndent()
        log.writeText(lines)
        store = HistoryStore(app)
        val imported =
            listOf(
                DictationRecord(
                    LocalDateTime.of(2026, 10, 3, 9, 55),
                    1_000,
                    2,
                    "Chat",
                    "personal",
                ),
                DictationRecord(
                    LocalDateTime.of(2026, 10, 4, 10, 0),
                    38_000,
                    90,
                    "Mail",
                    "custom_notes",
                    "Notes",
                    listOf("ChatGpt"),
                    listOf("Claude"),
                ),
            )
        assertEquals(imported, ask { records() })
        assertFalse(log.exists())
        // As if the process died before the log was deleted.
        store.close()
        log.writeText(lines)
        store = HistoryStore(app)
        assertEquals(imported, ask { records() })
    }

    /** Prints how long the list and a search take; the limit only catches a runaway. */
    @Test
    fun `10,000 entries list and search quickly`() {
        val words =
            "meeting budget Thursday coffee review Priya onboarding shipping garden".split(' ')
        ask {
            repeat(10_000) { i ->
                val text = List(40) { words[(i * 7 + it * it) % words.size] }.joinToString(" ")
                put(entry(if (i == 5) "$text needle" else text, rawText = text.uppercase()))
            }
        }
        fun millis(query: HistoryQuery): Double {
            val runs =
                List(15) {
                    val start = System.nanoTime()
                    ask { entries(query) }
                    (System.nanoTime() - start) / 1e6
                }
            return runs.sorted()[7]
        }
        val list = millis(HistoryQuery())
        val common = millis(HistoryQuery("budget"))
        val rare = millis(HistoryQuery("needle"))
        val none = millis(HistoryQuery("nowhere at all"))
        println("history 10k ms: list=$list common=$common rare=$rare none=$none")
        assertTrue(maxOf(list, common, rare, none) < 1_000)
    }
}
