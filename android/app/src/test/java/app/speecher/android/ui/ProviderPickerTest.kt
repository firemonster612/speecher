package app.speecher.android.ui

import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.setValue
import androidx.compose.ui.test.assert
import androidx.compose.ui.test.assertCountEquals
import androidx.compose.ui.test.assertIsSelected
import androidx.compose.ui.test.assertTextContains
import androidx.compose.ui.test.isSelectable
import androidx.compose.ui.test.junit4.v2.createComposeRule
import androidx.compose.ui.test.onAllNodesWithText
import androidx.compose.ui.test.onNodeWithText
import androidx.compose.ui.test.performClick
import androidx.compose.ui.test.performScrollTo
import app.speecher.android.provider.CleanupProvider
import app.speecher.android.provider.Provider
import app.speecher.android.provider.SpeechProvider
import app.speecher.android.settings.SpeecherSettings
import org.junit.Assert.assertEquals
import org.junit.Rule
import org.junit.Test
import org.junit.runner.RunWith
import org.robolectric.RobolectricTestRunner

@RunWith(RobolectricTestRunner::class)
class ProviderPickerTest {
    @get:Rule val compose = createComposeRule()

    @Test
    fun `a provider you aren't signed into can't be chosen and offers sign-in`() {
        var signIn: Provider? = null
        compose.setContent {
            CleanupPage(
                SpeecherSettings(refinementProvider = CleanupProvider.Claude),
                setOf(Provider.ChatGpt),
                {},
                { signIn = it },
                {},
            )
        }
        compose.onNodeWithText("ChatGPT").assertIsSelected()
        compose.onNodeWithText("Claude").assert(!isSelectable()).assertTextContains("Sign in")
        compose.onNodeWithText("Claude").performScrollTo().performClick()
        assertEquals(Provider.Claude, signIn)
    }

    @Test
    fun `ChatGPT offers its speech models and keeps the one chosen`() {
        var settings by
            mutableStateOf(SpeecherSettings(transcriptionProvider = SpeechProvider.Claude))
        compose.setContent {
            SpeechPage(
                settings,
                setOf(Provider.ChatGpt, Provider.Claude),
                emptySet(),
                { settings = it },
                {},
                {},
                {},
            )
        }
        compose.onNodeWithText("Model").assertDoesNotExist()
        compose.onNodeWithText("ChatGPT").performClick()
        compose.onNodeWithText("GPT Live Transcribe").performClick()
        compose.onNodeWithText("GPT-6.3 Astra").performClick()
        assertEquals(SpeechProvider.ChatGptAstra, settings.transcriptionProvider)
        // Astra transcribes the whole recording already.
        compose.onNodeWithText("Extra transcription pass").assertDoesNotExist()
        // Tapping the account again changes nothing.
        compose.onNodeWithText("ChatGPT").assertIsSelected().performClick()
        assertEquals(SpeechProvider.ChatGptAstra, settings.transcriptionProvider)
    }

    @Test
    fun `tapping the account standing in for a signed-out one chooses it`() {
        var settings by
            mutableStateOf(SpeecherSettings(transcriptionProvider = SpeechProvider.ChatGptAstra))
        compose.setContent {
            SpeechPage(
                settings,
                setOf(Provider.Claude),
                emptySet(),
                { settings = it },
                {},
                {},
                {},
            )
        }
        compose.onNodeWithText("Claude").assertIsSelected().performClick()
        assertEquals(SpeechProvider.Claude, settings.transcriptionProvider)
    }

    @Test
    fun `without an account, transcription offers only your own server`() {
        var settings by mutableStateOf(SpeecherSettings())
        compose.setContent {
            SpeechPage(settings, emptySet(), emptySet(), { settings = it }, {}, {}, {})
        }
        compose.onAllNodesWithText("Sign in").assertCountEquals(2)
        compose.onNodeWithText("Server URL").assertDoesNotExist()
        compose.onNodeWithText("Custom Endpoint").performScrollTo().performClick()
        assertEquals(SpeechProvider.Endpoint, settings.transcriptionProvider)
        compose.onNodeWithText("Custom Endpoint").assertIsSelected()
        compose.onNodeWithText("Server URL").assertExists()
    }
}
