package app.speecher.android.dictation

import android.os.Looper
import android.view.View
import android.view.inputmethod.BaseInputConnection
import android.view.inputmethod.SurroundingText
import app.speecher.android.history.HistoryKeep
import app.speecher.android.history.HistorySettings
import app.speecher.android.settings.SettingsStore
import app.speecher.android.settings.SpeecherSettings
import app.speecher.protocol.CorrectionWindow
import org.junit.Assert.assertEquals
import org.junit.Assert.assertSame
import org.junit.Test
import org.junit.runner.RunWith
import org.robolectric.RobolectricTestRunner
import org.robolectric.RuntimeEnvironment
import org.robolectric.Shadows.shadowOf

@RunWith(RobolectricTestRunner::class)
class CommitToFieldTest {
    private val context = RuntimeEnvironment.getApplication()

    /**
     * Whether "hello" went into Example's field, "Hi " before its caret, what Home can copy again
     * and what was watched: the field takes it when it [accepts]; the person may [leave] the field
     * after tapping Insert, and the chip service may be [gone] before the watch starts.
     */
    private fun commit(
        accepts: Boolean = true,
        leave: Boolean = false,
        gone: Boolean = false,
        secure: Boolean = false,
        keeps: HistoryKeep = HistoryKeep.Stats,
    ) =
        mutableListOf<Pair<CorrectionWindow, String>>().let { watched ->
            ActiveDictation.watchCorrections = { window, app -> watched += window to app }
            latestTranscript = null
            SettingsStore(context).save(SpeecherSettings(history = HistorySettings(keeps)))
            val target = TargetApp("com.example", "Example", null, secure)
            val session = DictationSession(context, target, { _, _ -> }, {})
            val field =
                object : BaseInputConnection(View(context), true) {
                    override fun getSurroundingText(before: Int, after: Int, flags: Int) =
                        SurroundingText("Hi ", 3, 3, 0)

                    override fun commitText(text: CharSequence?, cursor: Int) = accepts
                }
            session.startInput(field, restarting = false)
            session.bindField()
            if (leave) {
                val other = BaseInputConnection(View(context), true)
                session.startInput(other, restarting = false)
                // The new field's connection is never seen with the old field's binding.
                assertSame(other, session.connection)
            }
            val committed = commitToField(context, session, "hello")
            if (gone) ActiveDictation.watchCorrections = null
            shadowOf(Looper.getMainLooper()).idle()
            session.end("Canceled.")
            ActiveDictation.watchCorrections = null
            listOf(committed, latestTranscript?.run { "$text, $app" }, watched).also {
                latestTranscript = null
            }
        }

    @Test
    fun `words can be copied again whether or not they go in, and only words that go in are watched`() {
        val watch = listOf(CorrectionWindow("hello", "Hi ", "") to "com.example")
        assertEquals(listOf(true, "hello, Example", watch), commit())
        assertEquals(listOf(false, "hello, Example", emptyList<Any>()), commit(accepts = false))
        assertEquals(listOf(false, "hello, Example", emptyList<Any>()), commit(leave = true))
        assertEquals(listOf(true, "hello, Example", emptyList<Any>()), commit(gone = true))
        // History has them, or a password field had a part in them.
        assertEquals(listOf(true, null, watch), commit(keeps = HistoryKeep.Text))
        assertEquals(listOf(true, null, emptyList<Any>()), commit(secure = true))
    }
}
