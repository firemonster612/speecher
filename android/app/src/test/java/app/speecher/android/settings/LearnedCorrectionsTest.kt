package app.speecher.android.settings

import android.content.Context
import androidx.core.content.edit
import app.speecher.protocol.CorrectionEvidence
import app.speecher.protocol.LearnedCorrection
import app.speecher.protocol.VocabularyWord
import org.junit.Assert.assertEquals
import org.junit.Test
import org.junit.runner.RunWith
import org.robolectric.RobolectricTestRunner
import org.robolectric.RuntimeEnvironment

/** The cases of the desktop's test_vocabulary.cpp that an edit in the field can reach. */
@RunWith(RobolectricTestRunner::class)
class LearnedCorrectionsTest {
    private val store = SettingsStore(RuntimeEnvironment.getApplication())

    private fun learn(
        original: String,
        corrected: String,
        confidence: Double,
        app: String = "com.Slack",
        nowMs: Long = 100,
    ) = store.recordCorrection(CorrectionEvidence(original, corrected, confidence), app, nowMs)

    private val terms
        get() = store.load().vocabulary.map { it.term }

    @Test
    fun `an edit teaches a spelling for every app, never a replacement`() {
        learn("speaker", "Speecher", 0.9)
        assertEquals(
            listOf(
                VocabularyWord(
                    "Speecher",
                    source = "learned",
                    createdAtMs = 100,
                    evidenceCount = 1,
                    confidence = 0.9,
                ),
            ),
            store.load().vocabulary,
        )
        // However often it is seen.
        repeat(3) { learn("speaker", "Speecher", 0.98) }
        assertEquals(listOf("Speecher"), terms)
        assertEquals(emptyList<LearnedCorrection>(), store.load().learnedCorrections)
    }

    @Test
    fun `an uncertain edit is learned the second time, in whichever app`() {
        learn("githab", "GitHub", 0.65, "editor")
        assertEquals(emptyList<String>(), terms)
        learn("githab", "GitHub", 0.65, "browser")
        assertEquals(listOf("GitHub"), terms)
    }

    @Test
    fun `evidence that is too unsure, too long or has no word teaches nothing`() {
        repeat(2) {
            learn("cute", "Qt", 0.64)
            learn("a".repeat(65), "Qt", 0.98)
            learn("cute", "?!", 0.98)
        }
        assertEquals(emptyList<String>(), terms)
    }

    @Test
    fun `a spelling like one already listed is not learned`() {
        store.save(
            SpeecherSettings(
                vocabulary = listOf("Speecher", "Git", "React", "C").map { VocabularyWord(it) },
            ),
        )
        listOf("SPEECHER", "Speech er", "Speecher’s", "Speecherr", "Speehcer", "Speacher").forEach {
            learn("speaker", it, 0.99)
        }
        assertEquals(listOf("C", "Git", "React", "Speecher"), terms)

        learn("get hub", "GitHub", 0.99)
        learn("react native", "React Native", 0.99)
        learn("cee plus plus", "C++", 0.99)
        // A repeated letter is the same short name; other letters make another.
        learn("fox", "Foxx", 0.97)
        learn("fox", "Foxxx", 0.97)
        learn("fox", "FoxPro", 0.97)
        assertEquals(
            listOf(
                "C",
                "C++",
                "FoxPro",
                "Foxx",
                "Git",
                "GitHub",
                "React",
                "React Native",
                "Speecher",
            ),
            terms,
        )
    }

    @Test
    fun `only the 128 most recent uncertain edits wait to be seen again`() {
        repeat(150) { learn("spoken $it", "Project$it", 0.65, nowMs = it.toLong()) }
        learn("spoken 0", "Project0", 0.65, nowMs = 150)
        learn("spoken 149", "Project149", 0.65, nowMs = 151)
        assertEquals(listOf("Project149"), terms)
    }

    @Test
    fun `a replacement learned by an earlier release counts its edits and teaches no spelling`() {
        val kept = LearnedCorrection("a1", "githab", "GitHub", "com.Slack", 1, 0.75, true, 2, 2)
        RuntimeEnvironment.getApplication()
            .getSharedPreferences("speecher-settings", Context.MODE_PRIVATE)
            .edit(commit = true) {
                putString(
                    "learnedCorrections",
                    """[{"id":"a1","original":"githab","corrected":"GitHub",""" +
                        """"applicationId":"com.Slack","createdAtMs":1,"confidence":0.75,""" +
                        """"enabled":true,"evidenceCount":2,"lastObservedAtMs":2}]""",
                )
            }
        val loaded = store.load()
        assertEquals(listOf(kept), loaded.learnedCorrections)

        learn("githab", "GitHub", 0.98, "com.Slack", 300)
        // In another app it neither counts nor widens the replacement.
        learn("githab", "GitHub", 0.98, "org.mozilla.firefox", 400)
        // A screen saving the settings it loaded earlier leaves the count.
        store.save(loaded)
        assertEquals(
            listOf(kept.copy(confidence = 0.98, evidenceCount = 3, lastObservedAtMs = 300)),
            store.load().learnedCorrections,
        )
        assertEquals(emptyList<String>(), terms)
    }

    @Test
    fun `undo removes the newest thing learned, a word or an earlier release's replacement`() {
        val github = LearnedCorrection("a1", "githab", "GitHub", "", 200, 0.98)
        store.save(SpeecherSettings(vocabulary = listOf(VocabularyWord("Mine"))))
        learn("speaker", "Speecher", 0.98, nowMs = 100)
        learn("cute", "Qt", 0.98, nowMs = 300)
        store.editCorrections { listOf(github) }
        val left =
            List(4) {
                store.undoLastCorrection()
                terms to store.load().learnedCorrections
            }
        assertEquals(
            listOf(
                listOf("Mine", "Speecher") to listOf(github),
                listOf("Mine", "Speecher") to emptyList(),
                listOf("Mine") to emptyList(),
                listOf("Mine") to emptyList(),
            ),
            left,
        )
    }

    @Test
    fun `undo takes the replacement learned last, not the one whose edit was seen last`() {
        // As an earlier release stored them: Qt first seen at 100 and learned after OpenAI.
        val openAi = LearnedCorrection("a1", "open ai", "OpenAI", "", 200, 0.98)
        val qt = LearnedCorrection("a2", "cute", "Qt", "", 100, 0.75, evidenceCount = 2)
        store.editCorrections { listOf(qt, openAi) }
        store.undoLastCorrection()
        assertEquals(listOf(openAi), store.load().learnedCorrections)
    }

    @Test
    fun `a learned word keeps how many edits taught it and how sure they make it`() {
        learn("cute", "Qt", 0.75, nowMs = 100)
        learn("cute", "Qt", 0.65, nowMs = 200)
        val qt =
            VocabularyWord(
                "Qt",
                source = "learned",
                createdAtMs = 200,
                evidenceCount = 2,
                confidence = 0.75,
            )
        assertEquals(listOf(qt), store.load().vocabulary)

        learn("cutie", "Qt", 0.98, nowMs = 300)
        assertEquals(
            listOf(qt.copy(evidenceCount = 3, confidence = 0.98)),
            store.load().vocabulary,
        )
    }

    @Test
    fun `with learning off nothing is recorded`() {
        store.save(SpeecherSettings(correctionLearningEnabled = false))
        learn("github", "GitHub", 0.98)
        // A spelling fix would be learned at once with learning on.
        assertEquals(emptyList<String>(), terms)
    }
}
