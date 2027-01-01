package app.speecher.android.ui

import androidx.compose.animation.Crossfade
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.ColumnScope
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.text.KeyboardActions
import androidx.compose.foundation.text.KeyboardOptions
import androidx.compose.material3.DropdownMenuItem
import androidx.compose.material3.ExperimentalMaterial3Api
import androidx.compose.material3.ExposedDropdownMenu
import androidx.compose.material3.ExposedDropdownMenuAnchorType
import androidx.compose.material3.ExposedDropdownMenuBox
import androidx.compose.material3.ExposedDropdownMenuDefaults
import androidx.compose.material3.IconButton
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.OutlinedTextField
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.setValue
import androidx.compose.ui.Modifier
import androidx.compose.ui.focus.onFocusChanged
import androidx.compose.ui.platform.LocalFocusManager
import androidx.compose.ui.semantics.contentDescription
import androidx.compose.ui.semantics.semantics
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
import app.speecher.protocol.GeminiModel
import app.speecher.protocol.modelRefusesNoEffort
import app.speecher.protocol.modelSupportsFastMode
import app.speecher.protocol.modelSupportsUltrafast
import app.speecher.protocol.sentEffort

/** Who cleans up the transcript, and that provider's model, thinking and speed. */
@Composable
fun CleanupPage(
    settings: SpeecherSettings,
    signedIn: Set<Provider>,
    onChange: (SpeecherSettings) -> Unit,
    onSignIn: (Provider) -> Unit,
    onBack: () -> Unit,
    geminiModels: List<GeminiModel> = emptyList(),
) {
    val provider = resolveSignedIn(settings.refinementProvider.account, signedIn)
    SpeecherScreen("Cleanup model", onBack) {
        if (!settings.refinementEnabled) Note("Cleanup is off. Turn it on in the Writing tab.")
        ProviderGroup {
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
            RowGroup { ModelRows(shown, settings, geminiModels, onChange) }
        }
    }
}

/** What [provider] refines with. Each provider keeps its own choices. */
@Composable
private fun ColumnScope.ModelRows(
    provider: Provider,
    settings: SpeecherSettings,
    geminiModels: List<GeminiModel>,
    onChange: (SpeecherSettings) -> Unit,
) {
    val choice = settings.refinement(provider)
    val models = provider.refinementModels(geminiModels)
    val used = settings.refinementModel(provider, geminiModels)
    FormRow {
        ModelField(
            models,
            choice.model,
            provider.defaultRefinement.model,
            shown = models[used] ?: used,
        ) {
            onChange(settings.withRefinement(provider, choice.copy(model = it)))
        }
    }
    if (provider == Provider.Gemini) return
    val refusesNone = provider == Provider.ChatGpt && modelRefusesNoEffort(choice.model)
    DropdownRow(
        "Thinking",
        if (refusesNone) provider.refinementEfforts - "none" else provider.refinementEfforts,
        if (provider == Provider.ChatGpt) sentEffort(choice.model, choice.effort)
        else choice.effort,
        description = "More thinking follows instructions more closely but takes longer.",
    ) {
        onChange(settings.withRefinement(provider, choice.copy(effort = it)))
    }
    if (provider == Provider.Claude) {
        SwitchRow(
            "Fast mode",
            settings.claudeFastMode,
            if (modelSupportsFastMode(choice.model)) "Faster cleanup for a little more usage."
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
 * A model picked from [models] (id to name), or any other id typed after "Other model ID", as the
 * desktop's editable combo allows. Picking never opens the keyboard: the keyboard shrinks the
 * window and moves the menu out from under the finger. Without [models] the field is plain text. A
 * cleared field saves [default] and shows it once the field is left. [shown] names the saved model.
 */
@OptIn(ExperimentalMaterial3Api::class)
@Composable
internal fun ModelField(
    models: Map<String, String>,
    model: String,
    default: String,
    hint: String = "Select a model or type another model ID.",
    shown: String = models[model] ?: model,
    onChange: (String) -> Unit,
) {
    // What the user is typing and the model it is for, or null while the field shows the saved
    // model. A model saved from elsewhere, such as a connection test's pick, ends the typing.
    var draft by remember { mutableStateOf<Pair<String, String>?>(null) }
    val typed = draft?.takeIf { it.second == model }?.first
    val typing = typed != null || models.isEmpty()
    // A new list, such as a connection test's, closes the menu rather than changing it under a
    // finger.
    var expanded by remember(models) { mutableStateOf(false) }
    val focus = LocalFocusManager.current
    fun edit(value: String) {
        val text = value.trim()
        val id =
            if (text.isEmpty()) default
            else models.entries.firstOrNull { it.value == text }?.key ?: text
        draft = value to id
        onChange(id)
    }
    ExposedDropdownMenuBox(expanded && !typing, { expanded = it }) {
        OutlinedTextField(
            typed ?: shown,
            ::edit,
            Modifier.fillMaxWidth()
                .menuAnchor(ExposedDropdownMenuAnchorType.PrimaryNotEditable, !typing)
                .onFocusChanged { if (!it.isFocused) draft = null },
            readOnly = !typing,
            label = { Text("Model") },
            supportingText = { Text(hint) },
            trailingIcon =
                when {
                    !typing -> ({ ExposedDropdownMenuDefaults.TrailingIcon(expanded) })
                    models.isEmpty() -> null
                    // Back hides the keyboard but keeps focus, so this is the way back to the list.
                    else -> ({
                            IconButton(
                                {
                                    draft = null
                                    focus.clearFocus()
                                },
                                Modifier.semantics {
                                    contentDescription = "Back to the model list"
                                },
                            ) {
                                ExposedDropdownMenuDefaults.TrailingIcon(false)
                            }
                        })
                },
            keyboardOptions =
                KeyboardOptions(autoCorrectEnabled = false, imeAction = ImeAction.Done),
            keyboardActions = KeyboardActions(onDone = { focus.clearFocus() }),
            singleLine = true,
        )
        ExposedDropdownMenu(expanded && !typing, { expanded = false }) {
            models.forEach { (id, label) ->
                DropdownMenuItem(
                    text = { Text(label) },
                    onClick = {
                        expanded = false
                        onChange(id)
                    },
                )
            }
            DropdownMenuItem(
                text = { Text("Other model ID") },
                onClick = {
                    expanded = false
                    draft = "" to model
                },
            )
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
