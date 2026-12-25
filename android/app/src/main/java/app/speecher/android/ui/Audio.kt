package app.speecher.android.ui

import androidx.compose.runtime.Composable
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.setValue
import androidx.compose.ui.tooling.preview.PreviewLightDark
import app.speecher.android.settings.SpeecherSettings

/** What the phone does while you dictate, and a test of its microphone. */
@Composable
fun AudioPage(
    settings: SpeecherSettings,
    onChange: (SpeecherSettings) -> Unit,
    onBack: () -> Unit,
) {
    SpeecherScreen("Sound and microphone", onBack) {
        RowGroup {
            SwitchRow(
                "Pause media while dictating",
                settings.pauseMedia,
                "Asks apps playing audio to pause until you insert or cancel.",
            ) {
                onChange(settings.copy(pauseMedia = it))
            }
            SwitchRow(
                "Vibrate when dictation starts and stops",
                settings.vibrationEnabled,
                "Follows your phone's touch feedback setting.",
            ) {
                onChange(settings.copy(vibrationEnabled = it))
            }
            SwitchRow(
                "Keep screen on",
                settings.keepScreenOn,
                "Stops the screen turning off while you dictate.",
            ) {
                onChange(settings.copy(keepScreenOn = it))
            }
        }
        RowGroup { MicrophoneTestRow() }
    }
}

@PreviewLightDark
@Composable
internal fun SettingsAudioPreview() = SpeecherTheme {
    var settings by remember { mutableStateOf(SpeecherSettings()) }
    AudioPage(settings, { settings = it }, {})
}
