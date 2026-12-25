package app.speecher.android.ui

import androidx.compose.animation.Crossfade
import androidx.compose.foundation.background
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.ColumnScope
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.selection.selectableGroup
import androidx.compose.foundation.text.KeyboardActions
import androidx.compose.foundation.text.KeyboardOptions
import androidx.compose.material3.DropdownMenuItem
import androidx.compose.material3.ExperimentalMaterial3Api
import androidx.compose.material3.ExposedDropdownMenu
import androidx.compose.material3.ExposedDropdownMenuAnchorType
import androidx.compose.material3.ExposedDropdownMenuBox
import androidx.compose.material3.ExposedDropdownMenuDefaults
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.OutlinedTextField
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.saveable.rememberSaveable
import androidx.compose.runtime.setValue
import androidx.compose.ui.Modifier
import androidx.compose.ui.focus.onFocusChanged
import androidx.compose.ui.platform.LocalFocusManager
import androidx.compose.ui.text.input.ImeAction
import androidx.compose.ui.tooling.preview.PreviewLightDark
import androidx.compose.ui.unit.dp
import app.speecher.android.provider.OpenAiSpeed
import app.speecher.android.provider.Provider
import app.speecher.android.provider.RefinementChoice
import app.speecher.android.provider.cleanup
import app.speecher.android.provider.defaultRefinement
import app.speecher.android.provider.label
import app.speecher.android.provider.providerOrder
import app.speecher.android.provider.refinementEfforts
import app.speecher.android.provider.refinementModels
import app.speecher.android.provider.resolveSignedIn
import app.speecher.android.settings.SpeecherSettings
import app.speecher.protocol.modelRefusesNoEffort
import app.speecher.protocol.modelSupportsFastMode
import app.speecher.protocol.modelSupportsUltrafast

/** Who cleans up the transcript, and that provider's model, thinking and speed. */
@Composable
fun CleanupPage(
    settings: SpeecherSettings,
    signedIn: Set<Provider>,
    onChange: (SpeecherSettings) -> Unit,
    onSignIn: (Provider) -> Unit,
    onBack: () -> Unit,
) {
    val provider = resolveSignedIn(settings.refinementProvider.account, signedIn)
    SpeecherScreen("Cleanup model", onBack) {
        if (!settings.refinementEnabled) Note("Cleanup is off. Turn it on in the Writing tab.")
        RowGroup("Provider", Modifier.selectableGroup()) {
            providerOrder.forEach { option ->
                ProviderRow(
                    option.label,
                    option == provider,
                    option.takeIf { it !in signedIn },
                    onSignIn,
                ) {
                    onChange(settings.copy(refinementProvider = option.cleanup))
                }
            }
        }
        Crossfade(
            provider,
            animationSpec = MaterialTheme.motionScheme.defaultEffectsSpec(),
        ) { shown ->
            RowGroup { ModelRows(shown, settings, onChange) }
        }
    }
}

/** What [provider] refines with. Each provider keeps its own choices. */
@Composable
private fun ColumnScope.ModelRows(
    provider: Provider,
    settings: SpeecherSettings,
    onChange: (SpeecherSettings) -> Unit,
) {
    val choice = settings.refinement(provider)
    ModelField(provider.refinementModels, choice.model, provider.defaultRefinement.model) {
        onChange(settings.withRefinement(provider, choice.copy(model = it)))
    }
    val refusesNone = provider == Provider.ChatGpt && modelRefusesNoEffort(choice.model)
    DropdownRow(
        "Thinking",
        if (refusesNone) provider.refinementEfforts - "none" else provider.refinementEfforts,
        if (refusesNone && choice.effort == "none") "low" else choice.effort,
        description = "More thinking follows instructions more closely but takes longer.",
    ) {
        onChange(settings.withRefinement(provider, choice.copy(effort = it)))
    }
    if (provider == Provider.Claude) {
        SwitchRow(
            "Fast mode",
            settings.claudeFastMode,
            if (modelSupportsFastMode(choice.model)) "Faster refinement for a little more usage."
            else "Only works with Opus models.",
        ) {
            onChange(settings.copy(claudeFastMode = it))
        }
        return
    }
    val ultrafast = modelSupportsUltrafast(choice.model)
    val speed = settings.chatGptSpeed
    SettingRow(
        "Speed",
        supportingContent = {
            Column(verticalArrangement = Arrangement.spacedBy(8.dp)) {
                Text(
                    if (ultrafast) "Faster tiers use more of your plan."
                    else
                        "Faster tiers use more of your plan. Ultrafast needs GPT-6 Astra or " +
                            "GPT-6.1 Sol.",
                )
                ConnectedChoice(
                    OpenAiSpeed.entries.associateWith { it.label },
                    // A model without Ultrafast runs at Fast instead.
                    if (speed == OpenAiSpeed.Ultrafast && !ultrafast) OpenAiSpeed.Fast else speed,
                    enabled = { ultrafast || it != OpenAiSpeed.Ultrafast },
                ) {
                    onChange(settings.copy(chatGptSpeed = it))
                }
            }
        },
    )
    // Other plans take an Ultrafast request at Standard without complaint.
    Reveal(ultrafast && speed == OpenAiSpeed.Ultrafast) {
        WarningRow(
            "Ultrafast only works on ChatGPT Pro \$500 and eligible Enterprise and Edu plans. " +
                "Other plans run it at Standard, which is slower than Fast.",
        )
    }
}

/**
 * The refinement model as free text whose menu suggests [models], as the desktop's editable combo
 * does: a suggested model shows by name and saves as its id, any other id as typed. A cleared field
 * saves [default], since every request needs a model, and shows it once the field is left.
 */
@OptIn(ExperimentalMaterial3Api::class)
@Composable
private fun ModelField(
    models: Map<String, String>,
    model: String,
    default: String,
    onChange: (String) -> Unit,
) {
    val saved = models[model] ?: model
    var text by rememberSaveable { mutableStateOf(saved) }
    var expanded by remember { mutableStateOf(false) }
    val focus = LocalFocusManager.current
    fun edit(value: String) {
        text = value
        val typed = value.trim()
        onChange(
            if (typed.isEmpty()) default
            else models.entries.firstOrNull { it.value == typed }?.key ?: typed,
        )
    }
    ExposedDropdownMenuBox(
        expanded,
        { expanded = it },
        Modifier.background(MaterialTheme.colorScheme.surfaceBright).padding(16.dp),
    ) {
        OutlinedTextField(
            text,
            ::edit,
            Modifier.fillMaxWidth()
                .menuAnchor(ExposedDropdownMenuAnchorType.PrimaryEditable)
                .onFocusChanged { if (!it.isFocused) text = saved },
            label = { Text("Model") },
            supportingText = { Text("Select a model or type another model ID.") },
            trailingIcon = { ExposedDropdownMenuDefaults.TrailingIcon(expanded) },
            keyboardOptions = KeyboardOptions(imeAction = ImeAction.Done),
            keyboardActions =
                KeyboardActions(
                    onDone = {
                        expanded = false
                        focus.clearFocus()
                    },
                ),
            singleLine = true,
        )
        ExposedDropdownMenu(expanded, { expanded = false }) {
            models.values.forEach { label ->
                DropdownMenuItem(
                    text = { Text(label) },
                    onClick = {
                        expanded = false
                        edit(label)
                    },
                )
            }
        }
    }
}

@Composable
private fun CleanupPagePreview(initial: SpeecherSettings) = SpeecherTheme {
    var settings by remember { mutableStateOf(initial) }
    CleanupPage(settings, setOf(Provider.ChatGpt), { settings = it }, {}, {})
}

@PreviewLightDark
@Composable
internal fun SettingsRefinementPreview() = CleanupPagePreview(SpeecherSettings())

@PreviewLightDark
@Composable
internal fun SettingsRefinementOffPreview() =
    CleanupPagePreview(SpeecherSettings(refinementEnabled = false))

@PreviewLightDark
@Composable
internal fun SettingsRefinementUltrafastPreview() =
    CleanupPagePreview(
        SpeecherSettings(
            chatGptRefinement = RefinementChoice("gpt-6.1-sol", "low"),
            chatGptSpeed = OpenAiSpeed.Ultrafast,
        ),
    )
