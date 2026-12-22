package app.speecher.android.ui

import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.setValue
import androidx.compose.ui.semantics.SemanticsProperties
import androidx.compose.ui.test.SemanticsMatcher.Companion.expectValue
import androidx.compose.ui.test.assert
import androidx.compose.ui.test.hasSetTextAction
import androidx.compose.ui.test.junit4.v2.createComposeRule
import androidx.compose.ui.test.performTextClearance
import androidx.compose.ui.test.performTextInput
import androidx.compose.ui.text.AnnotatedString
import app.speecher.android.auth.ApiKey
import org.junit.Assert.assertEquals
import org.junit.Rule
import org.junit.Test
import org.junit.runner.RunWith
import org.robolectric.RobolectricTestRunner

@RunWith(RobolectricTestRunner::class)
class ApiKeyFieldTest {
    @get:Rule val compose = createComposeRule()

    @Test
    fun `reports each edit and shows accessibility services only dots`() {
        var key by mutableStateOf("saved")
        compose.setContent { ApiKeyField(ApiKey.SpeechEndpoint, key) { key = it } }
        val field = compose.onNode(hasSetTextAction())

        field.performTextInput("-more")
        compose.runOnIdle { assertEquals("saved-more", key) }
        field.assert(expectValue(SemanticsProperties.EditableText, AnnotatedString("••••••••••")))

        field.performTextClearance()
        compose.runOnIdle { assertEquals("", key) }
    }
}
