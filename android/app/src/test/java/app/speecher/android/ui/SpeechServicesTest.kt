package app.speecher.android.ui

import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.setValue
import androidx.compose.ui.test.assertIsEnabled
import androidx.compose.ui.test.assertIsNotEnabled
import androidx.compose.ui.test.assertIsSelected
import androidx.compose.ui.test.hasSetTextAction
import androidx.compose.ui.test.hasText
import androidx.compose.ui.test.junit4.v2.createComposeRule
import androidx.compose.ui.test.onNodeWithContentDescription
import androidx.compose.ui.test.onNodeWithText
import androidx.compose.ui.test.performClick
import androidx.compose.ui.test.performScrollTo
import androidx.compose.ui.test.performTextInput
import androidx.compose.ui.test.performTextReplacement
import app.speecher.android.provider.Provider
import app.speecher.android.provider.SpeechProvider
import app.speecher.android.settings.SpeecherSettings
import app.speecher.protocol.CloudSpeechChoice
import app.speecher.protocol.CloudSpeechService
import app.speecher.protocol.cloudSpeechService
import org.junit.Assert.assertEquals
import org.junit.Rule
import org.junit.Test
import org.junit.runner.RunWith
import org.robolectric.RobolectricTestRunner
import org.robolectric.annotation.Config

// A phone's height, so the page's button doesn't cover the row a click scrolls to.
@Config(qualifiers = "w411dp-h891dp")
@RunWith(RobolectricTestRunner::class)
class SpeechServicesTest {
    @get:Rule val compose = createComposeRule()

    private val groq = cloudSpeechService("groq")!!
    private val azure = cloudSpeechService("azure-speech")!!
    private var settings by mutableStateOf(SpeecherSettings())
    private val opened = mutableListOf<CloudSpeechService>()

    private fun click(text: String) = compose.onNodeWithText(text).performScrollTo().performClick()

    @Test
    fun `the page lists only added services, and the rest are found in Add a service`() {
        compose.setContent {
            SpeechPage(
                settings,
                emptySet(),
                setOf(groq, azure),
                { settings = it },
                {},
                opened::add,
            ) {}
        }
        compose.onNodeWithText("Deepgram").assertDoesNotExist()
        click("Groq")
        assertEquals(SpeechProvider.Cloud(groq), settings.transcriptionProvider)
        compose.onNodeWithText("Groq").assertIsSelected()
        compose.onNodeWithContentDescription("Groq settings").performClick()
        // Without its address it can't be chosen, so its row opens its page.
        click("Azure Speech")
        assertEquals(SpeechProvider.Cloud(groq), settings.transcriptionProvider)

        click("Add a service")
        // A service is also found by its company or a model it runs.
        compose.onNodeWithText("Search").performTextInput("grok")
        compose.onNodeWithText("xAI").assertExists()
        compose.onNodeWithText("grok").performTextReplacement("deepg")
        compose.onNodeWithText("Mistral").assertDoesNotExist()
        compose.onNodeWithText("Deepgram").performClick()
        assertEquals(listOf(groq, azure, cloudSpeechService("deepgram")), opened)
    }

    private fun showPage(service: CloudSpeechService, onRemove: () -> Unit = {}) =
        compose.setContent {
            SpeechServicePage(service, settings, "", { settings = it }, {}, {}, onRemove, {})
        }

    private fun field(label: String) = compose.onNode(hasText(label) and hasSetTextAction())

    @Test
    fun `a service can be used once it has a key and an address that keeps it safe`() {
        showPage(azure)
        val use = compose.onNodeWithText("Use for dictation")
        compose.onNodeWithText("Remove service").assertDoesNotExist()
        field("API key").performTextInput("az")
        use.assertIsNotEnabled()
        field("Address").performTextInput("http://mine.example.com")
        compose
            .onNodeWithText("Use an https:// address, so your key is sent encrypted.")
            .assertExists()
        use.assertIsNotEnabled()
        field("Address").performTextReplacement("mine.example.com")
        use.assertIsEnabled().performClick()
        assertEquals(SpeechProvider.Cloud(azure), settings.transcriptionProvider)
        compose.onNodeWithText("Used for dictation").assertIsNotEnabled()
    }

    @Test
    fun `a chosen model is kept by its id, and the default as no choice`() {
        showPage(groq)
        click("Whisper Large v3 Turbo")
        compose.onNodeWithText("Whisper Large v3").performClick()
        assertEquals(CloudSpeechChoice(model = "whisper-large-v3"), settings.cloudSpeech(groq))
        click("Whisper Large v3")
        compose.onNodeWithText("Whisper Large v3 Turbo").performClick()
        assertEquals(CloudSpeechChoice(), settings.cloudSpeech(groq))
    }

    @Test
    fun `removing a service asks first, and dictation goes back to an account`() {
        settings =
            settings
                .withCloudSpeech(groq, CloudSpeechChoice(model = "whisper-large-v3"))
                .copy(transcriptionProvider = SpeechProvider.Cloud(groq))
        showPage(groq) {
            settings = settings.withoutCloudSpeech(groq, setOf(Provider.Claude), setOf(groq))
        }
        click("Remove service")
        assertEquals(SpeechProvider.Cloud(groq), settings.transcriptionProvider)
        compose.onNodeWithText("Remove").performClick()
        assertEquals(
            SpeecherSettings(transcriptionProvider = SpeechProvider.Claude),
            settings,
        )
    }
}
