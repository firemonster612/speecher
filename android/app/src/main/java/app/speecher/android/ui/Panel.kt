package app.speecher.android.ui

import androidx.compose.runtime.Composable
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.setValue
import androidx.compose.ui.tooling.preview.PreviewLightDark
import app.speecher.android.R
import app.speecher.android.settings.SpeecherSettings

// The Dictation panel and Dictation button pages.

@Composable
fun PanelPage(
    settings: SpeecherSettings,
    onChange: (SpeecherSettings) -> Unit,
    onBack: () -> Unit,
) {
    SpeecherScreen("Dictation panel", onBack) {
        Section("Panel size")
        PanelSizePicker(settings.panelSize) { onChange(settings.copy(panelSize = it)) }
        // With cleanup off the panel only offers Insert, so there is no layout to choose.
        if (settings.refinementEnabled) {
            Section("Insert buttons")
            ButtonLayoutPicker(settings.buttonLayout) { onChange(settings.copy(buttonLayout = it)) }
        }
        RowGroup {
            SwitchRow("Show live text while you speak", settings.transcriptionPreviewEnabled) {
                onChange(settings.copy(transcriptionPreviewEnabled = it))
            }
            if (settings.refinementEnabled) {
                SwitchRow("Show live text during cleanup", settings.refinementPreviewEnabled) {
                    onChange(settings.copy(refinementPreviewEnabled = it))
                }
            }
        }
    }
}

/**
 * Whether the button is on, which only Android's Accessibility settings can change, and where it
 * sits.
 */
@Composable
fun ButtonPage(
    settings: SpeecherSettings,
    chipEnabled: Boolean,
    onChange: (SpeecherSettings) -> Unit,
    onSetPosition: () -> Unit,
    onOpenAccessibility: () -> Unit,
    onBack: () -> Unit,
) {
    SpeecherScreen("Dictation button", onBack) {
        RowGroup {
            SettingRow(
                "Show on the keyboard",
                if (chipEnabled) "On. Turn it off in Accessibility settings."
                else "Off. Turn it on in Accessibility settings.",
                leading = {
                    RowIcon(
                        if (chipEnabled) R.drawable.ic_check else R.drawable.ic_button,
                        if (chipEnabled) IconTone.Primary else IconTone.Error,
                    )
                },
                onClick = onOpenAccessibility,
            )
        }
        RowGroup {
            SwitchRow(
                "Dock on the keyboard's mic key",
                settings.chipDockOnMic,
                "Dragging the button moves it until the keyboard closes.",
            ) {
                onChange(settings.copy(chipDockOnMic = it))
            }
            Reveal(!settings.chipDockOnMic) {
                SettingRow(
                    "Button position",
                    if (settings.chipOffsetX == null) "Default" else "Saved",
                    onClick = onSetPosition,
                )
            }
        }
    }
}

@PreviewLightDark
@Composable
internal fun SettingsDictationPanelPreview() = SpeecherTheme {
    var settings by remember { mutableStateOf(SpeecherSettings()) }
    PanelPage(settings, { settings = it }, {})
}

@Composable
private fun ButtonPagePreview(initial: SpeecherSettings, chipEnabled: Boolean) = SpeecherTheme {
    var settings by remember { mutableStateOf(initial) }
    ButtonPage(settings, chipEnabled, { settings = it }, {}, {}, {})
}

@PreviewLightDark
@Composable
internal fun SettingsDictationButtonPreview() =
    ButtonPagePreview(SpeecherSettings(chipDockOnMic = false), chipEnabled = true)

@PreviewLightDark
@Composable
internal fun SettingsDictationButtonOffPreview() =
    ButtonPagePreview(SpeecherSettings(), chipEnabled = false)
