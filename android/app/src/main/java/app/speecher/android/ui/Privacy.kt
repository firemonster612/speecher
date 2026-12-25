package app.speecher.android.ui

import androidx.compose.material3.AlertDialog
import androidx.compose.material3.ButtonDefaults
import androidx.compose.material3.Icon
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.Text
import androidx.compose.material3.TextButton
import androidx.compose.runtime.Composable
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.saveable.rememberSaveable
import androidx.compose.runtime.setValue
import androidx.compose.ui.res.painterResource
import androidx.compose.ui.tooling.preview.PreviewLightDark
import app.speecher.android.R
import app.speecher.android.history.HistoryKeep
import app.speecher.android.settings.SpeecherSettings

/**
 * Whether insights are kept, and deleting those there are. [onClear] deletes them; [clearFailed]
 * says the last attempt could not.
 */
@Composable
fun PrivacyPage(
    settings: SpeecherSettings,
    onChange: (SpeecherSettings) -> Unit,
    onClear: () -> Unit,
    clearFailed: Boolean,
    onBack: () -> Unit,
) {
    var confirming by rememberSaveable { mutableStateOf(false) }
    SpeecherScreen("Privacy and data", onBack) {
        RowGroup("Insights") {
            SwitchRow(
                "Keep insights about your dictation",
                settings.insightsEnabled,
                "Word counts, times and app names, never text or audio. Stays on this phone.",
                leading = { RowIcon(R.drawable.ic_insights) },
            ) {
                val keeps = if (it) HistoryKeep.Stats else HistoryKeep.Nothing
                onChange(settings.copy(history = settings.history.copy(keeps = keeps)))
            }
            SettingRow(
                "Clear insights history",
                leading = { RowIcon(R.drawable.ic_delete, IconTone.Error) },
                supportingContent = {
                    if (clearFailed) {
                        Text(
                            "Speecher couldn't delete the insights history. Try again.",
                            color = MaterialTheme.colorScheme.error,
                        )
                    } else Text("Delete every recorded dictation from this phone.")
                },
                // It opens no page, so no chevron.
                trailing = {},
            ) {
                confirming = true
            }
        }
    }
    if (confirming) {
        ClearHistoryDialog({ confirming = false }) {
            confirming = false
            onClear()
        }
    }
}

@Composable
private fun ClearHistoryDialog(onDismiss: () -> Unit, onClear: () -> Unit) {
    AlertDialog(
        onDismissRequest = onDismiss,
        confirmButton = {
            TextButton(
                onClear,
                colors =
                    ButtonDefaults.textButtonColors(contentColor = MaterialTheme.colorScheme.error),
            ) {
                Text("Delete history")
            }
        },
        dismissButton = { TextButton(onDismiss) { Text("Cancel") } },
        icon = { Icon(painterResource(R.drawable.ic_delete), contentDescription = null) },
        title = { Text("Delete all insights history?") },
        text = { Text("Your stats are erased from this phone. This can't be undone.") },
    )
}

@Composable
private fun PrivacyPreview(clearFailed: Boolean) = SpeecherTheme {
    PrivacyPage(SpeecherSettings(), {}, {}, clearFailed, {})
}

@PreviewLightDark @Composable internal fun PrivacyPreview() = PrivacyPreview(clearFailed = false)

/** The last clear failed. */
@PreviewLightDark
@Composable
internal fun InsightsClearFailsPreview() = PrivacyPreview(clearFailed = true)

@PreviewLightDark
@Composable
internal fun ClearHistoryDialogPreview() = SpeecherTheme { ClearHistoryDialog({}, {}) }
