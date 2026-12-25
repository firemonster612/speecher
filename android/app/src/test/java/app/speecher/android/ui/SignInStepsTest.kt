package app.speecher.android.ui

import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.setValue
import androidx.compose.ui.test.junit4.v2.createComposeRule
import androidx.compose.ui.test.onNodeWithText
import androidx.compose.ui.test.performClick
import androidx.compose.ui.test.performScrollTo
import app.speecher.android.provider.Provider
import org.junit.Assert.assertEquals
import org.junit.Rule
import org.junit.Test
import org.junit.runner.RunWith
import org.robolectric.RobolectricTestRunner

@RunWith(RobolectricTestRunner::class)
class SignInStepsTest {
    @get:Rule val compose = createComposeRule()

    @Test
    fun `the browser opens on the first tap, with the paste fallback on screen`() {
        var opened = 0
        compose.setContent { SignInSteps(Provider.Claude, { opened++ }, {}) }
        compose.onNodeWithText("http://localhost", substring = true).assertExists()
        compose.onNodeWithText("Open Claude sign-in").performClick()
        assertEquals(1, opened)
    }

    @Test
    fun `setup steps open in any order, and finishing one moves on to the next`() {
        var status by mutableStateOf(SetupStatus(emptySet(), false, false, false))
        compose.setContent { Onboarding(status, {}, {}, {}, {}, {}, {}) }
        compose.onNodeWithText("Sign in to Claude").assertExists()
        compose.onNodeWithText("Turn on the Speecher keyboard").performScrollTo().performClick()
        compose.onNodeWithText("Open settings").assertExists()
        compose.onNodeWithText("Sign in to Claude").assertDoesNotExist()
        status = status.copy(keyboardEnabled = true)
        compose.onNodeWithText("1 of 4 done").assertExists()
        compose.onNodeWithText("Sign in to Claude").assertExists()
    }

    @Test
    fun `adding a second account moves setup on to the next step`() {
        var status by mutableStateOf(SetupStatus(setOf(Provider.Claude), false, false, false))
        compose.setContent { Onboarding(status, {}, {}, {}, {}, {}, {}) }
        compose.onNodeWithText("Add account").performScrollTo().performClick()
        compose.onNodeWithText("Add ChatGPT for a choice of provider").assertExists()
        status = status.copy(signedIn = setOf(Provider.Claude, Provider.ChatGpt))
        compose.onNodeWithText("Allow").assertExists()
    }
}
