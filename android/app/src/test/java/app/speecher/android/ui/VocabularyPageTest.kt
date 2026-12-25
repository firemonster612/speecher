package app.speecher.android.ui

import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.setValue
import androidx.compose.ui.test.hasSetTextAction
import androidx.compose.ui.test.junit4.v2.createComposeRule
import androidx.compose.ui.test.onFirst
import androidx.compose.ui.test.onNodeWithContentDescription
import androidx.compose.ui.test.onNodeWithText
import androidx.compose.ui.test.performClick
import androidx.compose.ui.test.performScrollTo
import androidx.compose.ui.test.performTextInput
import app.speecher.android.settings.SpeecherSettings
import org.junit.Assert.assertEquals
import org.junit.Rule
import org.junit.Test
import org.junit.runner.RunWith
import org.robolectric.RobolectricTestRunner

@RunWith(RobolectricTestRunner::class)
class VocabularyPageTest {
    @get:Rule val compose = createComposeRule()

    @Test
    fun `a term is added and deleted in its sheet`() {
        var settings by mutableStateOf(SpeecherSettings())
        compose.setContent { VocabularyHome(settings, { settings = it }, true, {}) }

        compose.onNodeWithContentDescription("Add term").performClick()
        compose.onAllNodes(hasSetTextAction()).onFirst().performTextInput("Kirigami")
        compose.onNodeWithText("Save").performScrollTo().performClick()
        compose.waitForIdle()
        assertEquals(listOf("Kirigami"), settings.vocabulary.map { it.term })

        compose.onNodeWithText("Kirigami").performClick()
        compose.onNodeWithContentDescription("Delete").performClick()
        compose.waitForIdle()
        assertEquals(emptyList<String>(), settings.vocabulary.map { it.term })
    }
}
