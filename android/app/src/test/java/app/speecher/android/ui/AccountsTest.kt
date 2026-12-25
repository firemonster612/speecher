package app.speecher.android.ui

import androidx.compose.ui.test.hasText
import androidx.compose.ui.test.junit4.v2.createComposeRule
import androidx.compose.ui.test.onNodeWithText
import androidx.compose.ui.test.performClick
import app.speecher.android.provider.Provider
import app.speecher.android.settings.SpeecherSettings
import app.speecher.android.update.UpdateState
import org.junit.Assert.assertEquals
import org.junit.Rule
import org.junit.Test
import org.junit.runner.RunWith
import org.robolectric.RobolectricTestRunner

@RunWith(RobolectricTestRunner::class)
class AccountsTest {
    @get:Rule val compose = createComposeRule()

    private val ended =
        SetupStatus(setOf(Provider.Claude), true, true, true, sessionEnded = setOf(Provider.Claude))

    @Test
    fun `signing in again after a session ended offers the paste fallback`() {
        compose.setContent { AccountsPage(ended, {}, {}, {}, signingIn = Provider.Claude) }
        compose.onNodeWithText("Pasted link or code").assertExists()
    }

    @Test
    fun `an ended session can still be signed out and is named as ended`() {
        var signedOut: Provider? = null
        compose.setContent { AccountsPage(ended, {}, { signedOut = it }, {}) }
        compose.onNodeWithText("Session ended").assertExists()
        compose.onNodeWithText("Sign in again").assertExists()
        compose.onNodeWithText("Sign out").performClick()
        assertEquals(Provider.Claude, signedOut)
    }

    @Test
    fun `Settings names an ended session on its Accounts row`() {
        compose.setContent { SettingsHome(SpeecherSettings(), ended, UpdateState.Idle, {}, {}) }
        compose.onNode(hasText("Accounts") and hasText("Claude (session ended)")).assertExists()
    }
}
