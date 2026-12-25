package app.speecher.android.ui

import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.setValue
import androidx.compose.ui.test.junit4.v2.createComposeRule
import androidx.compose.ui.test.onNodeWithText
import androidx.compose.ui.test.performClick
import androidx.compose.ui.test.performScrollTo
import app.speecher.android.history.HistoryKeep
import app.speecher.android.history.HistorySettings
import org.junit.Assert.assertEquals
import org.junit.Rule
import org.junit.Test
import org.junit.runner.RunWith
import org.robolectric.RobolectricTestRunner

@RunWith(RobolectricTestRunner::class)
class PrivacyPageTest {
    @get:Rule val compose = createComposeRule()

    private var settings by mutableStateOf(HistorySettings())
    private var deleted = 0

    private fun show(kept: Int) = compose.setContent {
        PrivacyPage(settings, kept, { settings = it }, { deleted++ }, {}, false, {})
    }

    private fun choose(label: String) =
        compose.onNodeWithText(label).performScrollTo().performClick()

    private fun answer(label: String) = compose.onNodeWithText(label).performClick()

    @Test
    fun `keeping less than text asks about the text already kept`() {
        show(kept = 3)
        choose("Stats")
        compose
            .onNodeWithText(
                "3 dictations hold text or audio. Keep it and it goes when its days are up.",
            )
            .assertExists()
        assertEquals(HistoryKeep.Text, settings.keeps)
        answer("Keep it")
        assertEquals(HistoryKeep.Stats to 0, settings.keeps to deleted)

        // Nothing to ask between two levels without text.
        choose("Nothing")
        assertEquals(HistoryKeep.Nothing, settings.keeps)
        choose("Text")
        choose("Nothing")
        answer("Delete")
        assertEquals(HistoryKeep.Nothing to 1, settings.keeps to deleted)
    }

    @Test
    fun `how long shows for what is kept`() {
        show(kept = 0)
        compose.onNodeWithText("Keep text for").assertExists()
        compose.onNodeWithText("Keep audio for").assertDoesNotExist()
        choose("Text and audio")
        compose.onNodeWithText("Keep audio for").assertExists()
        choose("Stats")
        compose.onNodeWithText("Keep text for").assertDoesNotExist()
    }
}
