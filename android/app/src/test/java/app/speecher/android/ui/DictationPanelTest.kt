package app.speecher.android.ui

import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.setValue
import androidx.compose.ui.test.assertIsNotEnabled
import androidx.compose.ui.test.junit4.v2.createComposeRule
import androidx.compose.ui.test.onNodeWithText
import androidx.compose.ui.test.performClick
import app.speecher.android.dictation.DictationState
import app.speecher.android.dictation.FailureReason
import app.speecher.android.dictation.ListeningNotice
import app.speecher.android.provider.CleanupProvider
import app.speecher.android.provider.SpeechProvider
import app.speecher.android.settings.ButtonLayout
import app.speecher.android.settings.PanelSize
import app.speecher.protocol.ProviderFailureKind
import app.speecher.protocol.cloudSpeechService
import org.junit.Assert.assertEquals
import org.junit.Rule
import org.junit.Test
import org.junit.runner.RunWith
import org.robolectric.RobolectricTestRunner

@RunWith(RobolectricTestRunner::class)
class DictationPanelTest {
    @get:Rule val compose = createComposeRule()

    private fun show(reason: FailureReason, transcript: String = "", savedMillis: Long? = null) =
        show(DictationState.Failed(reason, "", transcript, savedMillis = savedMillis))

    private var inserts = 0

    private fun show(state: DictationState) = show { state }

    private fun show(state: () -> DictationState) = compose.setContent {
        DictationPanel(
            state(),
            ButtonLayout.RefinedPrimary,
            PanelSize.Full,
            {},
            {},
            { inserts++ },
            {},
            {},
        )
    }

    @Test
    fun `a cleanup failure says cleanup failed and why, and keeps the words to insert`() {
        show(
            FailureReason.Cleanup(CleanupProvider.Claude, ProviderFailureKind.RateLimited),
            "heard words",
        )
        compose.onNodeWithText("Cleanup failed").assertExists()
        compose.onNodeWithText("Transcription failed").assertDoesNotExist()
        compose.onNodeWithText("Claude hit a usage limit. Try again later.").assertExists()
        compose.onNodeWithText("Insert").assertExists()
        compose.onNodeWithText("Retry").assertExists()
    }

    @Test
    fun `a saved dictation says why, how much is safe and offers Retry`() {
        show(
            FailureReason.Speech(SpeechProvider.ChatGpt, ProviderFailureKind.RateLimited),
            savedMillis = 252_900,
        )
        compose.onNodeWithText("Saved, not transcribed yet").assertExists()
        compose
            .onNodeWithText(
                "ChatGPT hit a usage limit. Try again later. Your 4 min 12 s are safe in History.",
            )
            .assertExists()
        compose.onNodeWithText("Try again").assertExists()
    }

    @Test
    fun `a saved dictation is called not transcribed only when it has no words`() {
        val gone = FailureReason.MicrophoneUnavailable
        val saved = DictationState.Failed(gone, "", "", savedMillis = 3_000)
        var state by mutableStateOf(saved)
        show { state }
        compose.onNodeWithText("Saved, not transcribed yet").assertExists()
        state = saved.copy(transcript = "hello there")
        compose.onNodeWithText("Microphone unavailable").assertExists()
        state = saved.copy(transcript = "make it shorter", editsSelection = true)
        compose.onNodeWithText("Saved, edit not made").assertExists()
    }

    @Test
    fun `the panel says it hears nothing while it listens`() {
        show(DictationState.Listening(notice = ListeningNotice.NotHearing))
        compose
            .onNodeWithText("Not hearing you. Check that your microphone isn't muted.")
            .assertExists()
    }

    @Test
    fun `Insert waits for the last words, but not while the service hears audio again`() {
        var state by mutableStateOf(DictationState.Listening("hello there", stopping = true))
        show { state }
        compose.onNodeWithText("Insert").assertIsNotEnabled()
        state = state.copy(hearsAgain = true, notice = ListeningNotice.RestUnsaved)
        compose.onNodeWithText("Insert now and you lose the rest. It isn't saved.").assertExists()
        compose.onNodeWithText("Insert").performClick()
        assertEquals(1, inserts)
    }

    @Test
    fun `a rejected speech sign-in names the account and offers to sign in`() {
        show(FailureReason.Speech(SpeechProvider.ChatGpt, ProviderFailureKind.Authentication))
        compose.onNodeWithText("Transcription failed").assertExists()
        compose
            .onNodeWithText("Your ChatGPT sign-in has expired. Sign in again to keep dictating.")
            .assertExists()
        compose.onNodeWithText("Sign in").assertExists()
    }

    @Test
    fun `a recording too long for its service says so`() {
        val groq = SpeechProvider.Cloud(cloudSpeechService("groq")!!)
        show(FailureReason.Speech(groq, ProviderFailureKind.TooLong))
        compose
            .onNodeWithText("That recording is too long for Groq. Choose another speech service.")
            .assertExists()
        compose.onNodeWithText("Open Speecher").assertExists()
    }

    @Test
    fun `a server that turns down its key sends you to its settings, not to sign in`() {
        show(FailureReason.Speech(SpeechProvider.Endpoint, ProviderFailureKind.Authentication))
        compose
            .onNodeWithText("Custom Endpoint turned down its key. Check the key in Speecher.")
            .assertExists()
        compose.onNodeWithText("Open Speecher").assertExists()
    }
}
