package app.speecher.android

import android.content.Intent
import android.database.DatabaseUtils
import android.database.sqlite.SQLiteDatabase
import android.os.Bundle
import android.os.Parcel
import androidx.compose.ui.semantics.SemanticsActions
import androidx.compose.ui.test.junit4.v2.createAndroidComposeRule
import androidx.compose.ui.test.junit4.v2.createEmptyComposeRule
import androidx.compose.ui.test.onAllNodesWithContentDescription
import androidx.compose.ui.test.onAllNodesWithText
import androidx.compose.ui.test.onNodeWithContentDescription
import androidx.compose.ui.test.onNodeWithText
import androidx.compose.ui.test.performClick
import androidx.compose.ui.test.performSemanticsAction
import androidx.lifecycle.ViewModelProvider
import androidx.test.core.app.ActivityScenario
import app.speecher.android.dictation.DictationRecord
import app.speecher.android.dictation.LatestTranscript
import app.speecher.android.dictation.Recovery
import app.speecher.android.dictation.latestTranscript
import app.speecher.android.history.HistoryEntry
import app.speecher.android.history.HistoryKeep
import app.speecher.android.history.HistoryOutcome
import app.speecher.android.history.HistorySettings
import app.speecher.android.provider.Provider
import app.speecher.android.settings.SettingsStore
import app.speecher.android.settings.SpeecherSettings
import app.speecher.android.ui.ComputerImportViewModel
import java.time.LocalDateTime
import kotlinx.coroutines.runBlocking
import org.junit.Rule
import org.junit.Test
import org.junit.runner.RunWith
import org.robolectric.Robolectric
import org.robolectric.RobolectricTestRunner
import org.robolectric.RuntimeEnvironment

@RunWith(RobolectricTestRunner::class)
class MainActivityTest {
    @get:Rule val compose = createAndroidComposeRule<MainActivity>()

    @Test
    fun `a scan that finishes after the activity is recreated shows its import page`() {
        compose.activityRule.scenario.recreate()
        compose.activityRule.scenario.onActivity {
            ViewModelProvider(it)[ComputerImportViewModel::class.java].importFrom("not a code")
        }
        compose.onNodeWithText("That isn't a Speecher code").assertExists()
    }
}

/** The import page over Setup, which a fresh install opens on. */
@RunWith(RobolectricTestRunner::class)
class MainActivityPagesTest {
    @get:Rule val compose = createEmptyComposeRule()

    private fun showImport(activity: MainActivity) =
        ViewModelProvider(activity)[ComputerImportViewModel::class.java].importFrom("not a code")

    @Test
    fun `an import that died with the process doesn't leave its empty page`() {
        val saved = Bundle()
        Robolectric.buildActivity(MainActivity::class.java).use {
            showImport(it.setup().get())
            compose.onNodeWithText("That isn't a Speecher code").assertExists()
            it.saveInstanceState(saved)
        }
        Robolectric.buildActivity(MainActivity::class.java).use {
            it.setup(saved)
            compose.onNodeWithText("Set up Speecher").assertExists()
        }
    }

    @Test
    fun `tapping Back twice closes only the page it is on`() {
        ActivityScenario.launch(MainActivity::class.java).use { scenario ->
            scenario.onActivity(::showImport)
            compose.waitForIdle()
            compose.mainClock.autoAdvance = false
            val back = compose.onNodeWithContentDescription("Back")
            back.performClick()
            compose.mainClock.advanceTimeByFrame()
            back.performClick()
            compose.mainClock.autoAdvance = true
            compose.onNodeWithText("Set up Speecher").assertExists()
        }
    }
}

/** A panel failure's recovery, delivered the way the IME sends it. */
@RunWith(RobolectricTestRunner::class)
class MainActivityRecoveryTest {
    @get:Rule val compose = createEmptyComposeRule()

    private fun open(recovery: Recovery): ActivityScenario<MainActivity> =
        ActivityScenario.launch(sent(recovery))

    // Extras cross processes as a Parcel, so the recovery is read back from one.
    private fun sent(recovery: Recovery): Intent {
        val sent =
            Intent(RuntimeEnvironment.getApplication(), MainActivity::class.java)
                .putExtra(RECOVERY, recovery)
        val parcel = Parcel.obtain()
        sent.writeToParcel(parcel, 0)
        parcel.setDataPosition(0)
        val received = Intent.CREATOR.createFromParcel(parcel)
        parcel.recycle()
        return received
    }

    @Test
    fun `a spoken language recovery opens the Speech to text page`() {
        open(Recovery.ChooseSpokenLanguage).use {
            compose.onNodeWithText("The language you dictate in.").assertExists()
        }
    }

    @Test
    fun `a recreated activity shows the page it had open`() {
        open(Recovery.ChooseSpokenLanguage).use {
            it.recreate()
            compose.onNodeWithText("The language you dictate in.").assertExists()
        }
    }

    @Test
    fun `a sign-in recovery starts that account's sign-in`() {
        open(Recovery.SignIn(Provider.ChatGpt)).use {
            compose
                .onNodeWithText("A browser opens to ChatGPT's sign-in page", substring = true)
                .assertExists()
            // Under the sheet, for the paste fallback and any error.
            compose.onNodeWithText("Accounts").assertExists()
        }
    }

    @Test
    fun `leaving a sign-in returns to its page, though Accounts was already open under it`() {
        val signIn = sent(Recovery.SignIn(Provider.ChatGpt))
        Robolectric.buildActivity(MainActivity::class.java, signIn).use {
            it.setup()
            compose.waitForIdle()
            it.newIntent(sent(Recovery.ChooseSpokenLanguage))
            it.newIntent(sent(Recovery.SignIn(Provider.Claude)))
            compose.onNodeWithText("Cancel").performClick()
            compose.onNodeWithText("The language you dictate in.").assertExists()
        }
    }
}

/** Home and History over the same store. */
@RunWith(RobolectricTestRunner::class)
class MainActivityHistoryTest {
    @get:Rule val compose = createEmptyComposeRule()

    private val app = RuntimeEnvironment.getApplication()

    private fun put(entry: HistoryEntry) = runBlocking { app.speecher.history.use { put(entry) } }

    private fun entry(text: String, outcome: HistoryOutcome = HistoryOutcome.Delivered) =
        HistoryEntry(
            outcome = outcome,
            stats = DictationRecord(LocalDateTime.now(), 1_000, 2, "Slack", "work"),
            kept = HistoryKeep.Text,
            text = text.takeIf { outcome == HistoryOutcome.Delivered },
        )

    /** Opens the app on Home, past Setup, and does [test] there. */
    private fun onHome(test: (ActivityScenario<MainActivity>) -> Unit) =
        ActivityScenario.launch(MainActivity::class.java).use { scenario ->
            scenario.onActivity { it.onBackPressedDispatcher.onBackPressed() }
            compose.waitForIdle()
            test(scenario)
        }

    private fun awaitText(text: String, there: Boolean = true, substring: Boolean = false) =
        compose.waitUntil(10_000) {
            compose.onAllNodesWithText(text, substring).fetchSemanticsNodes().isNotEmpty() == there
        }

    @Test
    fun `Home still has the last transcript to copy when History keeps none`() {
        for (keeps in listOf(HistoryKeep.Nothing, HistoryKeep.Stats)) {
            SettingsStore(app).save(SpeecherSettings(history = HistorySettings(keeps)))
            latestTranscript = LatestTranscript("Ship it today", "Slack", LocalDateTime.now())
            onHome {
                awaitText("Ship it today")
                compose.onNodeWithText("3 words, Slack").assertExists()
                compose.onNodeWithContentDescription("Copy transcript").assertExists()
            }
        }
        latestTranscript = null
    }

    @Test
    fun `Home says when the last transcript is only a part, wherever it has it from`() {
        val part = "Only part of it was transcribed."
        put(entry("Ship it").copy(problem = part))
        onHome { awaitText("$part 2 words, Slack") }
        SettingsStore(app).save(SpeecherSettings(history = HistorySettings(HistoryKeep.Stats)))
        latestTranscript = LatestTranscript("Ship it today", "Slack", LocalDateTime.now(), part)
        onHome { awaitText("$part 3 words, Slack") }
        latestTranscript = null
    }

    @Test
    fun `Home shows the latest transcript, whose page deletes it until Undo`() {
        put(entry("Ship it"))
        onHome {
            awaitText("Ship it")
            // By its action, as what setup still needs can push the card under the tab bar.
            compose
                .onNodeWithText("2 words, Slack")
                .performSemanticsAction(SemanticsActions.OnClick)
            compose.waitUntil(10_000) {
                compose
                    .onAllNodesWithContentDescription("Delete")
                    .fetchSemanticsNodes()
                    .isNotEmpty()
            }
            compose.onNodeWithContentDescription("Delete").performClick()
            awaitText("Undo")
            awaitText("Ship it", there = false)
            compose.onNodeWithText("Undo").performClick()
            awaitText("Ship it")
        }
    }

    @Test
    fun `a deleted entry is gone for good once its Undo can't be answered`() {
        put(entry("Ship it"))
        onHome { scenario ->
            awaitText("Ship it")
            compose
                .onNodeWithText("2 words, Slack")
                .performSemanticsAction(SemanticsActions.OnClick)
            compose.waitUntil(10_000) {
                compose
                    .onAllNodesWithContentDescription("Delete")
                    .fetchSemanticsNodes()
                    .isNotEmpty()
            }
            compose.onNodeWithContentDescription("Delete").performClick()
            awaitText("Undo")
            scenario.recreate()
            compose.waitForIdle()
            val database = app.getDatabasePath("history.sqlite3").path
            fun rows() =
                SQLiteDatabase.openDatabase(database, null, SQLiteDatabase.OPEN_READONLY).use {
                    DatabaseUtils.queryNumEntries(it, "entries")
                }
            compose.waitUntil(5_000) { rows() == 0L }
        }
    }

    @Test
    fun `a page restored for an entry since deleted closes to the one under it`() {
        val id = put(entry("Ship it"))
        val saved = Bundle()
        Robolectric.buildActivity(MainActivity::class.java).use {
            it.setup().get().onBackPressedDispatcher.onBackPressed()
            awaitText("Ship it")
            compose
                .onNodeWithText("2 words, Slack")
                .performSemanticsAction(SemanticsActions.OnClick)
            awaitText("2 words · ", substring = true)
            it.saveInstanceState(saved)
        }
        runBlocking { app.speecher.history.use { remove(id) } }
        Robolectric.buildActivity(MainActivity::class.java).use {
            it.setup(saved)
            awaitText("Try it")
        }
    }

    @Test
    fun `an unfinished newest dictation shows on Home, and only that where no text is kept`() {
        SettingsStore(app).save(SpeecherSettings(history = HistorySettings(HistoryKeep.Stats)))
        put(entry("Kept before"))
        onHome {
            compose.onNodeWithText("Kept before").assertDoesNotExist()
            compose.onNodeWithText("Latest transcript").assertDoesNotExist()
            put(entry("", HistoryOutcome.Unfinished))
            awaitText("Not transcribed yet")
            compose.onNodeWithText("Speecher closed before it was finished.").assertExists()
            compose.onNodeWithText("Try again").assertExists()
        }
    }
}
