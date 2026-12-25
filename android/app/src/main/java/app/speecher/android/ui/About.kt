package app.speecher.android.ui

import androidx.compose.animation.AnimatedContent
import androidx.compose.animation.core.animateFloatAsState
import androidx.compose.animation.fadeIn
import androidx.compose.animation.fadeOut
import androidx.compose.animation.togetherWith
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.text.KeyboardOptions
import androidx.compose.material3.AlertDialog
import androidx.compose.material3.Button
import androidx.compose.material3.FilledTonalButton
import androidx.compose.material3.LinearWavyProgressIndicator
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.OutlinedTextField
import androidx.compose.material3.Surface
import androidx.compose.material3.Text
import androidx.compose.material3.TextButton
import androidx.compose.runtime.Composable
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.saveable.rememberSaveable
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.text.input.KeyboardType
import androidx.compose.ui.tooling.preview.PreviewLightDark
import androidx.compose.ui.unit.dp
import app.speecher.android.BuildConfig
import app.speecher.android.R
import app.speecher.android.settings.SpeecherSettings
import app.speecher.android.update.ApkUpdate
import app.speecher.android.update.IntervalUnit
import app.speecher.android.update.UpdateChannel
import app.speecher.android.update.UpdateState
import app.speecher.android.update.fittingUnit
import app.speecher.android.update.versionDisplay

/** The menu's intervals, in minutes. */
private val updateCheckPresets =
    mapOf(
        5 to "Every 5 minutes",
        15 to "Every 15 minutes",
        30 to "Every 30 minutes",
        60 to "Every hour",
        360 to "Every 6 hours",
        720 to "Every 12 hours",
        1_440 to "Every day",
        10_080 to "Every week",
    )

/**
 * How the row shows an interval: a preset by its name, a custom one in the unit it was entered in,
 * with no number for one of it.
 */
internal fun updateCheckLabel(minutes: Int, customUnit: IntervalUnit?): String {
    if (customUnit == null)
        updateCheckPresets[minutes]?.let {
            return it
        }
    val unit = customUnit ?: fittingUnit(minutes)
    val count = minutes / unit.minutes
    val noun =
        when (unit) {
            IntervalUnit.Minutes -> "minute"
            IntervalUnit.Hours -> "hour"
            IntervalUnit.Days -> "day"
        }
    return if (count == 1) "Every $noun" else "Every $count ${noun}s"
}

/** What the Check for updates row offers and says. */
internal data class CheckRow(val caption: String, val help: String, val enabled: Boolean = true)

/** The Check for updates row in [state], worded as on the desktop. */
internal fun checkRow(state: UpdateState, channel: UpdateChannel): CheckRow =
    when (state) {
        UpdateState.Idle ->
            CheckRow("Check now", "Check the ${channel.feed} feed for a newer build.")
        UpdateState.Checking -> CheckRow("Checking…", "Checking the ${channel.feed} feed.", false)
        UpdateState.UpToDate -> CheckRow("Check again", "Speecher is up to date.")
        UpdateState.CheckFailed -> CheckRow("Try again", "Update check failed.")
        is UpdateState.Available -> CheckRow("Update now", "${availableText(state.update)}.")
        is UpdateState.Downloading -> CheckRow("Downloading…", downloadingText(state), false)
        is UpdateState.WaitingForDictation ->
            CheckRow("Installing…", INSTALLING_AFTER_DICTATION, false)
        is UpdateState.Installing -> CheckRow("Installing…", installingText(state), false)
        is UpdateState.InstallFailed -> CheckRow(retryCaption(state), state.message)
    }

internal fun availableText(update: ApkUpdate) =
    if (update.replacesNightly)
        "Switch to Stable Release ${update.version} (replaces this Nightly Build)"
    else "Speecher ${versionDisplay(update.version)} is available"

internal fun installingText(state: UpdateState.Installing) =
    "Installing Speecher ${versionDisplay(state.update.version)}…"

internal fun downloadingText(state: UpdateState.Downloading): String =
    "Downloading Speecher ${versionDisplay(state.update.version)}" +
        (state.percent?.let { " ($it%)" } ?: "…")

internal const val INSTALLING_AFTER_DICTATION = "Installing after this dictation…"

/** Trying again, or opening the release page when only installing from there can work. */
internal fun retryCaption(state: UpdateState.InstallFailed) =
    if (state.manualInstall) "Open release page" else "Try again"

/**
 * The installed version with where its update stands, then the update settings, as on the desktop:
 * the channel, and automatic checks with how often. [onCheckRow] does what the button says.
 */
@Composable
fun AboutPage(
    settings: SpeecherSettings,
    onChange: (SpeecherSettings) -> Unit,
    updateState: UpdateState,
    onCheckRow: () -> Unit,
    onOpenWhatsNew: () -> Unit,
    onBack: () -> Unit,
) {
    SpeecherScreen("About and updates", onBack) {
        VersionCard(updateState, settings.updateChannel, onCheckRow)
        RowGroup {
            SettingRow(
                "What's New",
                leading = { RowIcon(R.drawable.ic_info) },
                onClick = onOpenWhatsNew,
            )
        }
        RowGroup("Updates") {
            DropdownRow(
                "Update channel",
                UpdateChannel.entries.associateWith { it.label },
                settings.updateChannel,
                description = settings.updateChannel.description,
            ) {
                onChange(settings.copy(updateChannel = it))
            }
            SwitchRow("Check for updates automatically", settings.autoCheckUpdates) {
                onChange(settings.copy(autoCheckUpdates = it))
            }
            Reveal(settings.autoCheckUpdates) { UpdateCheckRow(settings, onChange) }
        }
    }
}

@Composable
private fun VersionCard(state: UpdateState, channel: UpdateChannel, onAction: () -> Unit) {
    val row = checkRow(state, channel)
    Surface(
        Modifier.fillMaxWidth().padding(horizontal = 16.dp, vertical = 8.dp),
        shape = MaterialTheme.shapes.extraLarge,
        color = MaterialTheme.colorScheme.surfaceBright,
    ) {
        Column(Modifier.padding(24.dp), Arrangement.spacedBy(16.dp)) {
            Row(
                horizontalArrangement = Arrangement.spacedBy(16.dp),
                verticalAlignment = Alignment.CenterVertically,
            ) {
                BrandTile(56.dp)
                Column {
                    Text("Speecher", style = MaterialTheme.typography.headlineSmall)
                    Text(
                        BuildConfig.VERSION_NAME,
                        color = MaterialTheme.colorScheme.onSurfaceVariant,
                    )
                }
            }
            UpdateStatus(state, channel)
            val button = Modifier.fillMaxWidth()
            if (state.update == null) {
                FilledTonalButton(onAction, button, enabled = row.enabled) { Text(row.caption) }
            } else Button(onAction, button, enabled = row.enabled) { Text(row.caption) }
        }
    }
}

/** Where the update stands, with the download's progress; a new state fades in over the last. */
@Composable
private fun UpdateStatus(state: UpdateState, channel: UpdateChannel) {
    val fade = MaterialTheme.motionScheme.defaultEffectsSpec<Float>()
    AnimatedContent(
        state,
        transitionSpec = { fadeIn(fade) togetherWith fadeOut(fade) },
        // A download's percentage counts up in place.
        contentKey = { it::class },
    ) { shown ->
        Column(Modifier.fillMaxWidth(), Arrangement.spacedBy(16.dp)) {
            val failed = shown is UpdateState.CheckFailed || shown is UpdateState.InstallFailed
            Text(
                checkRow(shown, channel).help,
                color =
                    if (failed) MaterialTheme.colorScheme.error
                    else MaterialTheme.colorScheme.onSurfaceVariant,
            )
            if (shown is UpdateState.Downloading) {
                val percent = shown.percent
                if (percent == null) LinearWavyProgressIndicator(Modifier.fillMaxWidth())
                else {
                    val progress by animateFloatAsState(percent / 100f, fade)
                    LinearWavyProgressIndicator({ progress }, Modifier.fillMaxWidth())
                }
            }
        }
    }
}

/** How often automatic checks run: a preset from the menu, or Custom… to enter any interval. */
@Composable
private fun UpdateCheckRow(settings: SpeecherSettings, onChange: (SpeecherSettings) -> Unit) {
    var editing by rememberSaveable { mutableStateOf(false) }
    val minutes = settings.updateCheckMinutes
    val customUnit = settings.updateCheckUnit
    DropdownRow<Int?>(
        "Check frequency",
        updateCheckPresets + (null to "Custom…"),
        minutes,
        selectedLabel = updateCheckLabel(minutes, customUnit),
    ) { chosen ->
        if (chosen == null) editing = true
        else onChange(settings.copy(updateCheckMinutes = chosen, updateCheckUnit = null))
    }
    if (editing) {
        CustomIntervalDialog(
            minutes,
            customUnit ?: fittingUnit(minutes),
            onDismiss = { editing = false },
            onSave = { chosenMinutes, unit ->
                onChange(settings.copy(updateCheckMinutes = chosenMinutes, updateCheckUnit = unit))
                editing = false
            },
        )
    }
}

/**
 * A count and a unit, opened at [minutes] in [unit]; OK stays off while the count is out of range.
 */
@Composable
private fun CustomIntervalDialog(
    minutes: Int,
    unit: IntervalUnit,
    onDismiss: () -> Unit,
    onSave: (minutes: Int, unit: IntervalUnit) -> Unit,
) {
    var text by rememberSaveable { mutableStateOf((minutes / unit.minutes).toString()) }
    var chosen by rememberSaveable { mutableStateOf(unit) }
    val count = text.toIntOrNull()?.takeIf { it in chosen.counts }
    AlertDialog(
        onDismissRequest = onDismiss,
        confirmButton = {
            TextButton(
                { count?.let { onSave(it * chosen.minutes, chosen) } },
                enabled = count != null,
            ) {
                Text("OK")
            }
        },
        dismissButton = { TextButton(onDismiss) { Text("Cancel") } },
        title = { Text("Custom interval") },
        text = {
            Column(verticalArrangement = Arrangement.spacedBy(16.dp)) {
                OutlinedTextField(
                    text,
                    { text = it },
                    Modifier.fillMaxWidth(),
                    label = { Text("Every") },
                    supportingText = { Text("Between 5 minutes and 30 days.") },
                    keyboardOptions = KeyboardOptions(keyboardType = KeyboardType.Number),
                    singleLine = true,
                )
                ConnectedChoice(IntervalUnit.entries.associateWith { it.name }, chosen) {
                    chosen = it
                }
            }
        },
    )
}

@PreviewLightDark
@Composable
internal fun CustomIntervalDialogPreview() = SpeecherTheme {
    CustomIntervalDialog(480, IntervalUnit.Hours, {}) { _, _ -> }
}

@Composable
private fun AboutPreview(settings: SpeecherSettings, updateState: UpdateState) = SpeecherTheme {
    AboutPage(settings, {}, updateState, {}, {}, {})
}

@PreviewLightDark
@Composable
internal fun AboutPreview() = AboutPreview(SpeecherSettings(), UpdateState.UpToDate)

@PreviewLightDark
@Composable
internal fun AboutAvailablePreview() =
    AboutPreview(SpeecherSettings(), UpdateState.Available(previewUpdate))

@PreviewLightDark
@Composable
internal fun AboutDownloadingPreview() =
    AboutPreview(
        SpeecherSettings(updateChannel = UpdateChannel.Nightly),
        UpdateState.Downloading(previewUpdate.copy(version = "0.2.1-nightly.57+g1a2b3c4"), 42),
    )

@PreviewLightDark
@Composable
internal fun AboutCheckFailedPreview() =
    AboutPreview(SpeecherSettings(autoCheckUpdates = false), UpdateState.CheckFailed)

internal val previewUpdate =
    ApkUpdate("0.3.0", "https://example.com/speecher.apk", "https://example.com/release")
