package app.speecher.android.ui

import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.selection.selectableGroup
import androidx.compose.material3.AlertDialog
import androidx.compose.material3.ButtonDefaults
import androidx.compose.material3.Icon
import androidx.compose.material3.ListItem
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.RadioButton
import androidx.compose.material3.Text
import androidx.compose.material3.TextButton
import androidx.compose.runtime.Composable
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.saveable.rememberSaveable
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.res.painterResource
import androidx.compose.ui.tooling.preview.PreviewLightDark
import androidx.lifecycle.compose.collectAsStateWithLifecycle
import app.speecher.android.R
import app.speecher.android.history.HistoryDates
import app.speecher.android.history.HistoryKeep
import app.speecher.android.history.HistorySettings
import app.speecher.android.history.HistoryStore
import java.time.LocalDateTime

/** Each level's name and what it keeps besides the one before, in the desktop's words. */
private val keepChoices =
    mapOf(
        HistoryKeep.Nothing to
            ("Nothing" to "Insights counts nothing, and History keeps no dictations."),
        HistoryKeep.Stats to
            ("Stats" to "Word counts, times and app names for Insights, never your words."),
        HistoryKeep.Text to ("Text" to "Also what you said, so you can find it in History."),
        HistoryKeep.TextAndAudio to
            ("Text and audio" to "Also the sound of each dictation, to play it back."),
    )

private val textDayChoices =
    mapOf(
        7 to "7 days",
        30 to "30 days",
        90 to "90 days",
        365 to "A year",
        0 to "Until I delete it",
    )

private val audioDayChoices =
    mapOf(1 to "A day", 7 to "7 days", 30 to "30 days", -1 to "As long as text")

/** What Speecher keeps of each dictation and for how long, and clearing it. */
@Composable
internal fun PrivacyHome(
    history: HistoryStore,
    settings: HistorySettings,
    onChange: (HistorySettings) -> Unit,
    onClear: (ClearRange, Boolean) -> Unit,
    clearFailed: Boolean,
    onBack: () -> Unit,
) {
    val kept by remember {
        history.observe(0) { count(HistoryDates(), withStats = false) }
    }
        .collectAsStateWithLifecycle(0)
    var clearing by rememberSaveable { mutableStateOf(false) }
    PrivacyPage(
        settings,
        kept,
        onChange,
        { onClear(ClearRange.All, false) },
        { clearing = true },
        clearFailed,
        onBack,
    )
    if (clearing) ClearHistorySheet(history, { clearing = false }, onClear)
}

/** [kept] dictations have text or audio, which [onDeleteKept] deletes. */
@Composable
internal fun PrivacyPage(
    settings: HistorySettings,
    kept: Int,
    onChange: (HistorySettings) -> Unit,
    onDeleteKept: () -> Unit,
    onClear: () -> Unit,
    clearFailed: Boolean,
    onBack: () -> Unit,
) {
    // The level What Speecher keeps is lowered to while it asks about the text already kept.
    var lowerTo by rememberSaveable { mutableStateOf<HistoryKeep?>(null) }
    SpeecherScreen("Privacy and data", onBack) {
        if (clearFailed) ClearFailedCard()
        Column(Modifier.selectableGroup()) {
            RowGroup("What Speecher keeps of your dictations") {
                keepChoices.forEach { (keeps, choice) ->
                    val (label, help) = choice
                    ListItem(
                        keeps == settings.keeps,
                        onClick = {
                            val asks =
                                keeps < HistoryKeep.Text &&
                                    settings.keeps >= HistoryKeep.Text &&
                                    kept > 0
                            if (asks) lowerTo = keeps else onChange(settings.copy(keeps = keeps))
                        },
                        leadingContent = { RadioButton(keeps == settings.keeps, onClick = null) },
                        supportingContent = { Text(help) },
                        verticalAlignment = Alignment.CenterVertically,
                        colors = rowColors(),
                    ) {
                        Text(label)
                    }
                }
            }
        }
        Note(
            "It stays on this phone. A dictation that couldn't be transcribed keeps its audio for " +
                "7 days, so you can try again. What you say into a password field is never kept.",
        )
        Reveal(settings.keeps >= HistoryKeep.Text) {
            RowGroup("How long") {
                DropdownRow(
                    "Keep text for",
                    dayChoices(textDayChoices, settings.textDays),
                    settings.textDays,
                    "After that, only its stats stay.",
                ) {
                    onChange(settings.copy(textDays = it))
                }
                Reveal(settings.keeps == HistoryKeep.TextAndAudio) {
                    DropdownRow(
                        "Keep audio for",
                        dayChoices(audioDayChoices, settings.audioDays),
                        settings.audioDays,
                        "About 2 MB a minute. Never longer than text.",
                    ) {
                        onChange(settings.copy(audioDays = it))
                    }
                }
            }
        }
        RowGroup {
            SettingRow(
                "Clear history…",
                "Delete the text, audio and stats of your dictations.",
                leading = { RowIcon(R.drawable.ic_delete, IconTone.Error) },
                // It opens no page, so no chevron.
                trailing = {},
                onClick = onClear,
            )
        }
    }
    lowerTo?.let { keeps ->
        fun lower(delete: Boolean) {
            lowerTo = null
            onChange(settings.copy(keeps = keeps))
            if (delete) onDeleteKept()
        }
        DeleteKeptDialog(
            kept,
            settings.textDays,
            { lowerTo = null },
            { lower(delete = false) },
            { lower(delete = true) },
        )
    }
}

/** Keeping less than text: what is kept goes now, or when its days are up. */
@Composable
private fun DeleteKeptDialog(
    kept: Int,
    textDays: Int,
    onDismiss: () -> Unit,
    onKeep: () -> Unit,
    onDelete: () -> Unit,
) {
    AlertDialog(
        onDismissRequest = onDismiss,
        confirmButton = {
            TextButton(
                onDelete,
                colors =
                    ButtonDefaults.textButtonColors(contentColor = MaterialTheme.colorScheme.error),
            ) {
                Text("Delete")
            }
        },
        dismissButton = { TextButton(onKeep) { Text("Keep it") } },
        icon = { Icon(painterResource(R.drawable.ic_delete), contentDescription = null) },
        title = { Text("Delete the text you've kept?") },
        text = {
            Text(
                count(kept, "dictation holds", "dictations hold") +
                    " text or audio. Keep it and it " +
                    if (textDays > 0) "goes when its days are up."
                    else "stays until you delete it.",
            )
        },
    )
}

/** The last clear could not be done. */
@Composable
internal fun ClearFailedCard() {
    RowGroup {
        SettingRow(
            "Speecher couldn't finish clearing History",
            "Try again.",
            leading = { RowIcon(R.drawable.ic_error, IconTone.Error) },
        )
    }
}

/** Asks how much of History to delete. */
@Composable
internal fun ClearHistorySheet(
    history: HistoryStore,
    onClosed: () -> Unit,
    onClear: (ClearRange, Boolean) -> Unit,
) {
    var range by rememberSaveable { mutableStateOf(ClearRange.Hour) }
    var withStats by rememberSaveable { mutableStateOf(false) }
    val count by
        remember(range, withStats) {
                history.observe(0) { count(range.dates(LocalDateTime.now()), withStats) }
            }
            .collectAsStateWithLifecycle(0)
    ClearHistoryForm(range, { range = it }, withStats, { withStats = it }, count, onClosed) {
        onClear(range, withStats)
    }
}

@Composable
private fun ClearHistoryForm(
    range: ClearRange,
    onRange: (ClearRange) -> Unit,
    withStats: Boolean,
    onWithStats: (Boolean) -> Unit,
    count: Int,
    onClosed: () -> Unit,
    onClear: () -> Unit,
) {
    FormSheet("Clear history", onClosed) { close ->
        RowGroup {
            DropdownRow("Clear", ClearRange.entries.associateWith { it.label }, range) {
                onRange(it)
            }
            SwitchRow(
                "Also delete their stats",
                withStats,
                "Otherwise Insights goes on counting them.",
                onCheckedChange = onWithStats,
            )
        }
        Note(clearQuestion(count, range, withStats))
        SheetActions(count > 0, { close {} }, "Delete") { close(onClear) }
    }
}

@Composable
private fun PrivacyPreview(settings: HistorySettings, clearFailed: Boolean = false) =
    SpeecherTheme {
        PrivacyPage(settings, 42, {}, {}, {}, clearFailed, {})
    }

@PreviewLightDark @Composable internal fun PrivacyPreview() = PrivacyPreview(HistorySettings())

@PreviewLightDark
@Composable
internal fun PrivacyAudioPreview() = PrivacyPreview(HistorySettings(HistoryKeep.TextAndAudio))

/** Stats only, and the last clear failed. */
@PreviewLightDark
@Composable
internal fun PrivacyClearFailsPreview() =
    PrivacyPreview(HistorySettings(HistoryKeep.Stats), clearFailed = true)

@PreviewLightDark
@Composable
internal fun DeleteKeptDialogPreview() = SpeecherTheme { DeleteKeptDialog(42, 90, {}, {}, {}) }

@PreviewLightDark
@Composable
internal fun ClearHistoryPreview() = SpeecherTheme {
    ClearHistoryForm(ClearRange.Today, {}, false, {}, 23, {}, {})
}
