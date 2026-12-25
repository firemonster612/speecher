package app.speecher.android.ui

import androidx.activity.ComponentActivity
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.setValue
import androidx.compose.ui.test.junit4.v2.createAndroidComposeRule
import androidx.compose.ui.test.onNodeWithText
import androidx.compose.ui.test.performClick
import androidx.compose.ui.test.performScrollTo
import app.speecher.android.settings.SpeecherSettings
import app.speecher.protocol.WritingProfile
import app.speecher.protocol.WritingProfileSettings
import app.speecher.protocol.builtInRefinementRules
import org.junit.Assert.assertEquals
import org.junit.Rule
import org.junit.Test
import org.junit.runner.RunWith
import org.robolectric.RobolectricTestRunner

@RunWith(RobolectricTestRunner::class)
class ProfileChoicesTest {
    @get:Rule val compose = createAndroidComposeRule<ComponentActivity>()

    private val standup = WritingProfile("custom_standup")
    private val withStandup =
        SpeecherSettings(
            writingProfiles =
                SpeecherSettings().writingProfiles +
                    (standup to WritingProfileSettings(name = "Standup")),
        )

    @Test
    fun `every built-in rule has a label, in the rules' order`() {
        assertEquals(builtInRefinementRules.map { it.id }, builtInRuleLabels.keys.toList())
    }

    @Test
    fun `profile choices list the built-ins, then the custom profiles`() {
        assertEquals(
            listOf("Work", "Email", "Personal", "AI coding", "Other", "Standup"),
            profileChoices(withStandup).values.toList(),
        )
    }

    @Test
    fun `deleting a profile asks first, then closes its page, which stays drawn meanwhile`() {
        var settings by mutableStateOf(withStandup)
        var closed = 0
        compose.setContent { ProfilePage(standup, settings, { settings = it }, { closed++ }) }

        compose.onNodeWithText("Delete profile").performScrollTo().performClick()
        assertEquals(withStandup, settings)
        compose.onNodeWithText("Delete").performClick()
        compose.waitForIdle()

        assertEquals(WritingProfile.entries, settings.writingProfiles.keys.toList())
        assertEquals(1, closed)
        compose.onNodeWithText("Delete profile").assertExists()
    }
}
