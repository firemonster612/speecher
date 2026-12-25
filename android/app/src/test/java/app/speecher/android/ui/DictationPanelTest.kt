package app.speecher.android.ui

import androidx.compose.ui.test.junit4.v2.createComposeRule
import androidx.compose.ui.test.onNodeWithText
import app.speecher.android.dictation.DictationState
import app.speecher.android.dictation.FailureReason
import app.speecher.android.dictation.ListeningNotice
import app.speecher.android.provider.CleanupProvider
import app.speecher.android.provider.SpeechProvider
import app.speecher.android.settings.ButtonLayout
import app.speecher.android.settings.PanelSize
import app.speecher.protocol.ProviderFailureKind
import app.speecher.protocol.cloudSpeechService
import org.junit.Rule
import org.junit.Test
import org.junit.runner.RunWith
import org.robolectric.RobolectricTestRunner

@RunWith(RobolectricTestRunner::class)
class DictationPanelTest {
    @get:Rule val compose = createComposeRule()

    private fun show(reason: FailureReason, transcript: String = "", savedMillis: Long? = null) =
        show(DictationState.Failed(reason, "", transcript, savedMillis = savedMillis))

    private fun show(state: DictationState) = compose.setContent {
        DictationPanel(
            state,
            ButtonLayout.RefinedPrimary,
            PanelSize.Full,
            {},
            {},
            {},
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
    fun `the panel says it hears nothing while it listens`() {
        show(DictationState.Listening(notice = ListeningNotice.NotHearing))
        compose
            .onNodeWithText("Not hearing you. Check that your microphone isn't muted.")
            .assertExists()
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
