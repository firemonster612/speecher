package app.speecher.android.ui

import androidx.compose.ui.text.SpanStyle
import androidx.compose.ui.text.font.FontWeight
import app.speecher.android.history.HistoryDates
import app.speecher.android.history.HistoryKeep
import app.speecher.android.history.HistorySettings
import java.time.LocalDate
import java.time.LocalDateTime
import java.util.Locale
import org.junit.After
import org.junit.Assert.assertEquals
import org.junit.Before
import org.junit.Test
import org.junit.runner.RunWith
import org.robolectric.RobolectricTestRunner
import org.robolectric.RuntimeEnvironment

@RunWith(RobolectricTestRunner::class)
class HistoryWordsTest {
    private val locale = Locale.getDefault()

    @Before fun pinLocale() = Locale.setDefault(Locale.US)

    @After fun restoreLocale() = Locale.setDefault(locale)

    @Test
    fun `a day is named by how long ago it was`() {
        val today = LocalDate.of(2026, 10, 5) // A Monday.
        val words = dateWords(RuntimeEnvironment.getApplication())
        assertEquals(
            listOf("Today", "Yesterday", "Tuesday", "September 28", "December 31, 2025"),
            listOf(0L, 1, 6, 7, 278).map { words.day(today.minusDays(it), today) },
        )
    }

    @Test
    fun `a length is short, in the units that matter`() {
        assertEquals(
            listOf("6 s", "1 min 20 s", "2 min", "28 min", "1 h 4 min"),
            listOf(6_000L, 80_000, 120_000, 1_700_000, 3_840_000).map(::durationText),
        )
    }

    @Test
    fun `a clear takes the desktop's spans`() {
        val now = LocalDateTime.of(2026, 10, 5, 14, 30)
        assertEquals(
            listOf(
                HistoryDates(LocalDateTime.of(2026, 10, 5, 13, 30)),
                HistoryDates(LocalDateTime.of(2026, 10, 5, 0, 0)),
                HistoryDates(LocalDateTime.of(2026, 9, 29, 0, 0)),
                HistoryDates(),
            ),
            ClearRange.entries.map { it.dates(now) },
        )
        assertEquals(
            listOf(
                "Nothing to clear",
                "Delete the text and audio of 1 dictation from today?",
                "Delete the text, audio and stats of 2,300 dictations?",
            ),
            listOf(
                clearQuestion(0, ClearRange.Hour, false),
                clearQuestion(1, ClearRange.Today, false),
                clearQuestion(2_300, ClearRange.All, true),
            ),
        )
    }

    @Test
    fun `a filter by yesterday ends at midnight`() {
        assertEquals(
            HistoryDates(LocalDateTime.of(2026, 10, 4, 0, 0), LocalDateTime.of(2026, 10, 5, 0, 0)),
            HistoryWhen.Yesterday.dates(LocalDate.of(2026, 10, 5)),
        )
    }

    @Test
    fun `a match past what a row shows brings its part of the text into view, marked`() {
        val mark = SpanStyle(fontWeight = FontWeight.Bold)
        val long = "word ".repeat(100) + "the needle is here"
        val shown = rowText(long, listOf("needle"), mark)
        assertEquals("…word word word the needle is here", shown.text)
        assertEquals(
            "needle",
            shown.spanStyles.single().let { shown.text.substring(it.start, it.end) },
        )
        assertEquals("Needle first", rowText("Needle first", listOf("needle"), mark).text)
        assertEquals(400, rowText("a".repeat(9_000), emptyList(), mark).text.length)
    }

    @Test
    fun `Setup and Settings say what is kept`() {
        assertEquals(
            listOf(
                "Speecher keeps nothing about what you dictate.",
                "Speecher counts your dictations for Insights, and never keeps your words.",
                "Speecher keeps what you dictate on this phone for 90 days, so you can find it in " +
                    "History.",
                "Speecher keeps what you dictate on this phone for 90 days, with its audio, so " +
                    "you can find it in History.",
            ),
            HistoryKeep.entries.map { firstRunKeeps(HistorySettings(it)) },
        )
        assertEquals(
            "Keeps your text until you delete it",
            keepsSummary(HistorySettings(textDays = 0)),
        )
    }
}
