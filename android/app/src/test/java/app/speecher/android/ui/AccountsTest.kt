package app.speecher.android.ui

import androidx.compose.ui.test.hasText
import androidx.compose.ui.test.junit4.v2.createComposeRule
import androidx.compose.ui.test.onNodeWithText
import androidx.compose.ui.test.performClick
import androidx.compose.ui.test.performScrollTo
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
        compose.onNodeWithText("Sign out").performClick()
        assertEquals(Provider.Claude, signedOut)
    }

    @Test
    fun `an account that isn't signed in offers a browser sign-in, and any account an import`() {
        val asked = mutableListOf<String>()
        compose.setContent {
            AccountsPage(
                SetupStatus(setOf(Provider.ChatGpt, Provider.Claude), true, true, true),
                { asked += "sign in to $it" },
                {},
                {},
                onImport = { asked += "import" },
            )
        }
        compose.onNodeWithText("Sign in").performScrollTo().performClick()
        compose.onNodeWithText("Import CLI Proxy API account").performScrollTo().performClick()
        assertEquals(listOf("sign in to Gemini", "import"), asked)
    }

    @Test
    fun `setup offers an account import beside the browser sign-ins`() {
        var imports = 0
        compose.setContent {
            Onboarding(
                SetupStatus(emptySet(), false, false, false),
                {},
                {},
                {},
                {},
                {},
                {},
                onImport = { imports++ },
            )
        }
        compose.onNodeWithText("Import CLI Proxy API account").performScrollTo().performClick()
        assertEquals(1, imports)
    }

    @Test
    fun `Settings names an ended session on its Accounts row`() {
        compose.setContent { SettingsHome(SpeecherSettings(), ended, UpdateState.Idle, {}, {}) }
        compose.onNode(hasText("Accounts") and hasText("Claude (session ended)")).assertExists()
    }
}
