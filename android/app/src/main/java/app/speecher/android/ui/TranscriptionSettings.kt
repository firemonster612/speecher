package app.speecher.android.ui

import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.ColumnScope
import androidx.compose.foundation.selection.selectableGroup
import androidx.compose.material3.Icon
import androidx.compose.material3.ListItem
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.RadioButton
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.res.painterResource
import androidx.compose.ui.tooling.preview.PreviewLightDark
import app.speecher.android.R
import app.speecher.android.dictation.advice
import app.speecher.android.dictation.spokenLanguageLabel
import app.speecher.android.dictation.spokenLanguageMismatch
import app.speecher.android.dictation.spokenLanguageName
import app.speecher.android.dictation.spokenLanguages
import app.speecher.android.provider.Provider
import app.speecher.android.provider.SpeechProvider
import app.speecher.android.provider.hasBatchTranscription
import app.speecher.android.provider.label
import app.speecher.android.provider.resolveSpeech
import app.speecher.android.settings.SpeecherSettings
import app.speecher.protocol.AUTOMATIC_LANGUAGE

/** Who transcribes, the server's details when it is the person's own, and what to listen for. */
@Composable
fun SpeechPage(
    settings: SpeecherSettings,
    signedIn: Set<Provider>,
    onChange: (SpeecherSettings) -> Unit,
    onSignIn: (Provider) -> Unit,
    onBack: () -> Unit,
) {
    val provider = resolveSpeech(settings.transcriptionProvider, signedIn)
    val mismatch = spokenLanguageMismatch(provider, settings.spokenLanguage)
    SpeecherScreen("Speech to text", onBack) {
        ProviderGroup {
            SpeechProvider.entries.forEach { option ->
                ProviderRow(
                    option.label,
                    option == provider,
                    option.account?.takeIf { it !in signedIn },
                    onSignIn,
                ) {
                    onChange(settings.copy(transcriptionProvider = option))
                }
            }
            Reveal(provider == SpeechProvider.Endpoint) {
                SpeechEndpointSettings(settings, onChange)
            }
        }
        RowGroup {
            DropdownRow(
                "Spoken language",
                spokenLanguageChoices(provider),
                settings.spokenLanguage,
                description = "The language you dictate in.",
                selectedLabel = spokenLanguageLabel(settings.spokenLanguage),
            ) {
                onChange(settings.copy(spokenLanguage = it))
            }
            Reveal(mismatch != null) { mismatch?.let { WarningRow(it.advice) } }
            Reveal(provider.hasBatchTranscription) {
                SwitchRow(
                    "Extra transcription pass",
                    settings.transcribePassEnabled,
                    "Transcribes the whole recording again before inserting. More accurate, " +
                        "slower.",
                ) {
                    onChange(settings.copy(transcribePassEnabled = it))
                }
            }
        }
    }
}

/** The [rows] of a provider picker, which a screen reader counts as one choice. */
@Composable
internal fun ProviderGroup(rows: @Composable ColumnScope.() -> Unit) {
    Column(Modifier.selectableGroup()) { RowGroup("Provider", rows) }
}

/**
 * One provider of a picker. One whose account [needsSignIn] can't be chosen, since dictation would
 * silently fall back to another, so its row signs in instead.
 */
@Composable
internal fun ProviderRow(
    label: String,
    selected: Boolean,
    needsSignIn: Provider?,
    onSignIn: (Provider) -> Unit,
    onSelect: () -> Unit,
) {
    if (needsSignIn != null) {
        SettingRow(
            label,
            leading = { RadioButton(false, onClick = null, enabled = false) },
            trailing = {
                Text(
                    "Sign in",
                    style = MaterialTheme.typography.labelLarge,
                    color = MaterialTheme.colorScheme.primary,
                )
            },
        ) {
            onSignIn(needsSignIn)
        }
        return
    }
    ListItem(
        selected,
        onSelect,
        leadingContent = { RadioButton(selected, onClick = null) },
        verticalAlignment = Alignment.CenterVertically,
        colors = rowColors(),
    ) {
        Text(label)
    }
}

/** What is wrong with the choice in the row above. */
@Composable
internal fun WarningRow(text: String) {
    val color = MaterialTheme.colorScheme.error
    ListItem(
        leadingContent = {
            Icon(painterResource(R.drawable.ic_error), contentDescription = null, tint = color)
        },
        verticalAlignment = Alignment.CenterVertically,
        colors = rowColors(),
    ) {
        Text(text, color = color, style = MaterialTheme.typography.bodyMedium)
    }
}

/** The provider's spoken languages as code to label: Automatic, then by English name. */
private fun spokenLanguageChoices(provider: SpeechProvider): Map<String, String> =
    provider.spokenLanguages
        .sortedWith(compareBy({ it != AUTOMATIC_LANGUAGE }, ::spokenLanguageName))
        .associateWith(::spokenLanguageLabel)

@Composable
private fun SpeechPagePreview(initial: SpeecherSettings, signedIn: Set<Provider>) = SpeecherTheme {
    var settings by remember { mutableStateOf(initial) }
    SpeechPage(settings, signedIn, { settings = it }, {}, {})
}

@PreviewLightDark
@Composable
internal fun SettingsTranscriptionPreview() =
    SpeechPagePreview(SpeecherSettings(), setOf(Provider.ChatGpt))

/** A saved language the provider doesn't listen for. */
@PreviewLightDark
@Composable
internal fun SettingsTranscriptionLanguagePreview() =
    SpeechPagePreview(
        SpeecherSettings(transcriptionProvider = SpeechProvider.Claude, spokenLanguage = "cy"),
        Provider.entries.toSet(),
    )

@PreviewLightDark
@Composable
internal fun SettingsTranscriptionServerPreview() =
    SpeechPagePreview(previewServerSettings, emptySet())
