package app.speecher.android.ui

import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.ColumnScope
import androidx.compose.foundation.selection.selectableGroup
import androidx.compose.material3.Icon
import androidx.compose.material3.IconButton
import androidx.compose.material3.ListItem
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.RadioButton
import androidx.compose.material3.Text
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
import app.speecher.android.R
import app.speecher.android.dictation.advice
import app.speecher.android.dictation.spokenLanguageLabel
import app.speecher.android.dictation.spokenLanguageMismatch
import app.speecher.android.dictation.spokenLanguageName
import app.speecher.android.dictation.spokenLanguages
import app.speecher.android.provider.Provider
import app.speecher.android.provider.SpeechProvider
import app.speecher.android.provider.chatGptSpeechModels
import app.speecher.android.provider.cloudSpeechByLabel
import app.speecher.android.provider.hasBatchTranscription
import app.speecher.android.provider.label
import app.speecher.android.provider.providerOrder
import app.speecher.android.provider.resolveSpeech
import app.speecher.android.provider.speech
import app.speecher.android.provider.transcribesAfterStop
import app.speecher.android.settings.SpeecherSettings
import app.speecher.protocol.AUTOMATIC_LANGUAGE
import app.speecher.protocol.CloudSpeechService
import app.speecher.protocol.cloudSpeechService

/**
 * Who transcribes, the server's details when it is the person's own, and what to listen for. Of the
 * cloud services, only those added are listed: the [keyed] ones, with a saved key, and the one
 * chosen. The rest wait in a list to add from.
 */
@Composable
fun SpeechPage(
    settings: SpeecherSettings,
    signedIn: Set<Provider>,
    keyed: Set<CloudSpeechService>,
    onChange: (SpeecherSettings) -> Unit,
    onSignIn: (Provider) -> Unit,
    onOpenService: (CloudSpeechService) -> Unit,
    onBack: () -> Unit,
) {
    val provider = resolveSpeech(settings.transcriptionProvider, signedIn)
    val mismatch = spokenLanguageMismatch(provider, settings.spokenLanguage)
    val (added, rest) =
        cloudSpeechByLabel.partition { it in keyed || provider == SpeechProvider.Cloud(it) }
    var adding by rememberSaveable { mutableStateOf(false) }
    fun choose(option: SpeechProvider) = onChange(settings.copy(transcriptionProvider = option))
    SpeecherScreen("Speech to text", onBack) {
        ProviderGroup {
            providerOrder.forEach { account ->
                ProviderRow(
                    account.label,
                    account == provider.account,
                    account.takeIf { it !in signedIn },
                    onSignIn,
                ) {
                    // Another account may stand in for the one chosen, so compare with the choice.
                    if (account != settings.transcriptionProvider.account) choose(account.speech)
                }
                Reveal(
                    provider.takeIf { account == Provider.ChatGpt && it in chatGptSpeechModels },
                ) {
                    DropdownRow(
                        "Model",
                        chatGptSpeechModels,
                        it,
                        if (it.transcribesAfterStop) "Transcribes after you stop."
                        else "Shows words as you speak.",
                        onSelect = ::choose,
                    )
                }
            }
            added.forEach { service ->
                val option = SpeechProvider.Cloud(service)
                PickerRow(
                    service.label,
                    option == provider,
                    fix = if (settings.cloudSpeechReady(service, keyed)) null else "Set up",
                    onFix = { onOpenService(service) },
                    trailing = {
                        IconButton({ onOpenService(service) }) {
                            Icon(
                                painterResource(R.drawable.ic_settings),
                                contentDescription = "${service.label} settings",
                            )
                        }
                    },
                ) {
                    choose(option)
                }
            }
            PickerRow(SpeechProvider.Endpoint.label, provider == SpeechProvider.Endpoint) {
                choose(SpeechProvider.Endpoint)
            }
            Reveal(provider == SpeechProvider.Endpoint) {
                SpeechEndpointSettings(settings, onChange)
            }
            if (rest.isNotEmpty()) {
                SettingRow(
                    "Add a service",
                    leading = {
                        Icon(painterResource(R.drawable.ic_add), contentDescription = null)
                    },
                    trailing = {},
                ) {
                    adding = true
                }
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
            Reveal(mismatch) { WarningRow(it.advice) }
            Reveal(provider.hasBatchTranscription) {
                SwitchRow(
                    "Extra transcription pass",
                    settings.transcribePassEnabled,
                    "GPT Transcribe hears the whole recording again before inserting. More " +
                        "accurate, slower.",
                ) {
                    onChange(settings.copy(transcribePassEnabled = it))
                }
            }
        }
    }
    if (adding) {
        AddServiceSheet(rest, { adding = false }) {
            adding = false
            onOpenService(it)
        }
    }
}

@Composable
private fun AddServiceSheet(
    services: List<CloudSpeechService>,
    onDismiss: () -> Unit,
    onAdd: (CloudSpeechService) -> Unit,
) =
    ChoiceSheet(
        "Add a service",
        services.associateWith { it.label },
        null,
        onDismiss,
        searchWords = { it.searchWords },
        onSelect = onAdd,
    )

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
) =
    PickerRow(
        label,
        selected,
        fix = needsSignIn?.let { "Sign in" },
        onFix = { needsSignIn?.let(onSignIn) },
        onSelect = onSelect,
    )

/** One option of a picker. While it needs a [fix], its row does that instead of choosing it. */
@Composable
private fun PickerRow(
    label: String,
    selected: Boolean,
    fix: String? = null,
    onFix: () -> Unit = {},
    trailing: (@Composable () -> Unit)? = null,
    onSelect: () -> Unit,
) {
    if (fix != null) {
        SettingRow(
            label,
            leading = { RadioButton(selected, onClick = null, enabled = false) },
            trailing = {
                Text(
                    fix,
                    style = MaterialTheme.typography.labelLarge,
                    color = MaterialTheme.colorScheme.primary,
                )
            },
            onClick = onFix,
        )
        return
    }
    ListItem(
        selected,
        onSelect,
        leadingContent = { RadioButton(selected, onClick = null) },
        trailingContent = trailing,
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
private fun SpeechPagePreview(
    initial: SpeecherSettings,
    signedIn: Set<Provider>,
    keyed: Set<CloudSpeechService> = emptySet(),
) = SpeecherTheme {
    var settings by remember { mutableStateOf(initial) }
    SpeechPage(settings, signedIn, keyed, { settings = it }, {}, {}, {})
}

/** Two services added and in order, and Azure Speech without its address. */
@PreviewLightDark
@Composable
internal fun SettingsTranscriptionServicesPreview() {
    val added = listOf("groq", "deepgram", "azure-speech").map { cloudSpeechService(it)!! }
    SpeechPagePreview(
        SpeecherSettings(transcriptionProvider = SpeechProvider.Cloud(added.first())),
        setOf(Provider.ChatGpt),
        added.toSet(),
    )
}

@PreviewLightDark
@Composable
internal fun AddSpeechServicePreview() = SpeecherTheme {
    AddServiceSheet(cloudSpeechByLabel, {}, {})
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
