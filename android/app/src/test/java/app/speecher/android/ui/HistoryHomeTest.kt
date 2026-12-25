package app.speecher.android.ui

import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.setValue
import androidx.compose.ui.test.hasScrollToIndexAction
import androidx.compose.ui.test.junit4.v2.createComposeRule
import androidx.compose.ui.test.onAllNodesWithText
import androidx.compose.ui.test.onNodeWithContentDescription
import androidx.compose.ui.test.onNodeWithText
import androidx.compose.ui.test.performClick
import androidx.compose.ui.test.performScrollToIndex
import androidx.compose.ui.test.performTextInput
import app.speecher.android.history.HistoryKeep
import app.speecher.android.history.HistoryOutcome
import app.speecher.android.history.HistorySettings
import app.speecher.android.settings.SpeecherSettings
import app.speecher.android.speecher
import java.time.LocalDateTime
import kotlinx.coroutines.runBlocking
import org.junit.Assert.assertEquals
import org.junit.Assert.assertTrue
import org.junit.Rule
import org.junit.Test
import org.junit.runner.RunWith
import org.robolectric.RobolectricTestRunner
import org.robolectric.RuntimeEnvironment

/** The History tab over a real store. */
@RunWith(RobolectricTestRunner::class)
class HistoryHomeTest {
    @get:Rule val compose = createComposeRule()

    private val history = RuntimeEnvironment.getApplication().speecher.history
    private val noon = LocalDateTime.now().withHour(12).withMinute(0)
    private val opened = mutableListOf<Long>()
    private val tried = mutableListOf<Long>()
    private var chose = 0
    private val cleared = mutableListOf<Pair<ClearRange, Boolean>>()
    private var settings by mutableStateOf(SpeecherSettings())

    private fun add(text: String, app: String = "Slack", at: LocalDateTime = noon) = runBlocking {
        history.use { put(previewEntry(0, text, app, at, "work")) }
    }

    private fun show() {
        compose.setContent {
            HistoryHome(
                history,
                settings,
                EntryActions(
                    speech = "groq",
                    onOpen = opened::add,
                    onTryAgain = tried::add,
                    onChooseService = { chose++ },
                ),
                { settings = settings.copy(history = HistorySettings(HistoryKeep.Text)) },
                {},
                { range, withStats -> cleared += range to withStats },
                clearFailed = false,
                snackbarHost = {},
            )
        }
    }

    /** Waits for [text], which the store's thread brings. */
    private fun awaitText(text: String) =
        compose.waitUntil(10_000) {
            compose.onAllNodesWithText(text).fetchSemanticsNodes().isNotEmpty()
        }

    @Test
    fun `10,000 entries compose only the rows on screen, and scrolling reaches the oldest`() {
        runBlocking {
            history.use {
                repeat(10_000) {
                    put(previewEntry(0, "dictation $it", "Slack", noon.minusMinutes(1), "work"))
                }
            }
        }
        show()
        awaitText("dictation 9999")
        fun rows() =
            compose.onAllNodesWithText("dictation ", substring = true).fetchSemanticsNodes().size
        val composed = mutableListOf(rows())
        var last = 0
        // Each page asks for the next as its end shows: 50, 100, 200 and so on.
        for (page in generateSequence(50) { it * 2 }) {
            last = minOf(page, 10_000)
            // The search and the day come before the entries.
            compose.waitUntil(10_000) {
                runCatching {
                    compose.onNode(hasScrollToIndexAction()).performScrollToIndex(last + 1)
                }
                    .isSuccess
            }
            composed += rows()
            if (last == 10_000) break
        }
        awaitText("dictation 0")
        assertTrue("composed $composed", composed.all { it in 1..30 })
    }

    @Test
    fun `days head the entries, and a row says where it went and opens`() {
        val id = add("Ship it today")
        add("Older words", "Gmail", noon.minusDays(1))
        show()
        awaitText("Ship it today")
        compose.onNodeWithText("Today").assertExists()
        compose.onNodeWithText("Yesterday").assertExists()
        compose.onNodeWithText("Gmail · ", substring = true).assertExists()
        compose.onNodeWithText("Ship it today").performClick()
        assertEquals(listOf(id), opened)
    }

    @Test
    fun `search and the filter narrow the list, and Clear filters widens it again`() {
        add("Ship it today")
        add("Ship it tomorrow", "Gmail")
        add("Lunch", "Gmail")
        show()
        awaitText("Lunch")
        compose.onNodeWithText("Search").performTextInput("ship")
        compose.waitUntil(10_000) {
            compose.onAllNodesWithText("Lunch").fetchSemanticsNodes().isEmpty()
        }
        compose.onNodeWithContentDescription("Filter").performClick()
        compose.onNodeWithText("App").performClick()
        // The menu's item, under the rows that say Gmail too.
        compose
            .onAllNodesWithText("Gmail")
            .let { it[it.fetchSemanticsNodes().size - 1] }
            .performClick()
        compose.onNodeWithText("Apply").performClick()
        compose.waitUntil(10_000) {
            compose.onAllNodesWithText("Ship it today").fetchSemanticsNodes().isEmpty()
        }
        compose.onNodeWithText("Ship it tomorrow").assertExists()
        compose.onNodeWithText("Clear filters").performClick()
        awaitText("Ship it today")
    }

    @Test
    fun `an unfinished dictation says why and can be tried again`() {
        val id = runBlocking {
            history.use {
                put(
                    previewTranscripts[1].copy(id = 0, outcome = HistoryOutcome.Unfinished),
                )
            }
        }
        show()
        awaitText("Not transcribed yet")
        compose.onNodeWithText("ChatGPT hit a usage limit. Try again later.").assertExists()
        compose.onNodeWithText("Try again").performClick()
        assertEquals(listOf(id), tried)
    }

    @Test
    fun `one too long for the chosen service asks for another instead of trying it again`() {
        runBlocking {
            history.use { put(previewTranscripts[1].copy(id = 0, tooLongFor = setOf("groq"))) }
        }
        show()
        awaitText("Choose a service")
        compose.onNodeWithText("Try again").assertDoesNotExist()
        compose.onNodeWithText("Choose a service").performClick()
        assertEquals(1 to emptyList<Long>(), chose to tried)
    }

    @Test
    fun `with stats only, the empty page offers to keep text`() {
        settings = SpeecherSettings(history = HistorySettings(HistoryKeep.Stats))
        show()
        awaitText("Speecher keeps stats, not words")
        compose.onNodeWithText("Keep text").performClick()
        awaitText("Nothing here yet")
    }

    @Test
    fun `clearing asks about what the span holds first`() {
        add("Ship it today")
        add("Older words", at = noon.minusDays(3))
        show()
        awaitText("Ship it today")
        compose.onNodeWithText("Clear…").performClick()
        compose.onNodeWithText("Last hour").performClick()
        compose.onNodeWithText("Last 7 days").performClick()
        awaitText("Delete the text and audio of 2 dictations from the last 7 days?")
        compose.onNodeWithText("Delete").performClick()
        compose.waitForIdle()
        assertEquals(listOf(ClearRange.Week to false), cleared)
    }
}
