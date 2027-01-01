package app.speecher.android.ui

import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.setValue
import androidx.compose.ui.test.assertIsDisplayed
import androidx.compose.ui.test.hasSetTextAction
import androidx.compose.ui.test.junit4.v2.createComposeRule
import androidx.compose.ui.test.onNodeWithText
import androidx.compose.ui.test.performClick
import androidx.compose.ui.test.performImeAction
import androidx.compose.ui.test.performTextReplacement
import app.speecher.android.provider.CleanupProvider
import app.speecher.android.provider.Provider
import app.speecher.android.provider.RefinementChoice
import app.speecher.android.settings.SpeecherSettings
import app.speecher.protocol.GeminiModel
import org.junit.Assert.assertEquals
import org.junit.Rule
import org.junit.Test
import org.junit.runner.RunWith
import org.robolectric.RobolectricTestRunner

@RunWith(RobolectricTestRunner::class)
class ModelFieldTest {
    @get:Rule val compose = createComposeRule()

    private var settings by
        mutableStateOf(
            SpeecherSettings(
                refinementProvider = CleanupProvider.Claude,
                claudeRefinement = RefinementChoice("claude-haiku-5-5", "low"),
            ),
        )

    private fun show() = compose.setContent {
        CleanupPage(settings, setOf(Provider.Claude), { settings = it }, {}, {})
    }

    private fun click(text: String) = compose.onNodeWithText(text).performClick()

    @Test
    fun `a picked model saves its id and shows its name, with no keyboard`() {
        show()
        compose.onNode(hasSetTextAction()).assertDoesNotExist()
        click("Claude Haiku 5.5")
        click("Claude Sonnet 5.5")
        assertEquals("claude-sonnet-5-5", settings.claudeRefinement.model)
        compose.onNodeWithText("Claude Sonnet 5.5").assertIsDisplayed()
    }

    @Test
    fun `another model ID saves as typed, a typed name as its id, and a cleared one as the default`() {
        show()
        click("Claude Haiku 5.5")
        click("Other model ID")
        val field = compose.onNode(hasSetTextAction())
        field.performTextReplacement("Claude Opus 5.5")
        assertEquals("claude-opus-5-5", settings.claudeRefinement.model)
        field.performTextReplacement("claude-opus-9 ")
        assertEquals("claude-opus-9", settings.claudeRefinement.model)
        field.performTextReplacement("")
        assertEquals("claude-sonnet-5-5", settings.claudeRefinement.model)
        // Leaving it with Done.
        field.performImeAction()
        compose.onNodeWithText("Claude Sonnet 5.5").assertIsDisplayed()
        compose.onNode(hasSetTextAction()).assertDoesNotExist()
    }

    @Test
    fun `typing a Gemini model ID goes on past one that stands for another`() {
        settings = SpeecherSettings(refinementProvider = CleanupProvider.Gemini)
        val models =
            listOf(
                GeminiModel("gemini-helium-high", "Helium High"),
                GeminiModel("gemini-helium-low", "Helium Low"),
            )
        compose.setContent {
            CleanupPage(settings, setOf(Provider.Gemini), { settings = it }, {}, {}, models)
        }
        // The default, by the model the account runs it on.
        click("Helium Low")
        click("Other model ID")
        val field = compose.onNode(hasSetTextAction())
        field.performTextReplacement("gemini-helium")
        field.performTextReplacement("gemini-helium-high")
        assertEquals("gemini-helium-high", settings.geminiRefinement.model)
        field.performImeAction()
        compose.onNodeWithText("Helium High").assertIsDisplayed()
    }

    @Test
    fun `a model picked elsewhere while typing shows instead of the draft`() {
        var model by mutableStateOf("old-model")
        compose.setContent {
            ModelField(mapOf("picked-model" to "Picked"), model, "") { model = it }
        }
        click("old-model")
        click("Other model ID")
        val field = compose.onNode(hasSetTextAction())
        field.performTextReplacement("x")
        field.performTextReplacement("")
        assertEquals("", model)
        // A connection test that lists the same models picks the first.
        model = "picked-model"
        compose.onNodeWithText("Picked").assertIsDisplayed()
        compose.onNode(hasSetTextAction()).assertDoesNotExist()
    }
}
