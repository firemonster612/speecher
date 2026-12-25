package app.speecher.android.ui

import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.padding
import androidx.compose.material3.OutlinedTextField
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
import androidx.compose.ui.tooling.preview.PreviewLightDark
import androidx.compose.ui.unit.dp
import app.speecher.android.R
import app.speecher.android.settings.SpeecherSettings
import app.speecher.protocol.CleanupStrength
import app.speecher.protocol.Tone
import app.speecher.protocol.WritingProfile
import app.speecher.protocol.WritingProfileSettings
import app.speecher.protocol.builtInDictationSystemPrompt
import app.speecher.protocol.customChoiceId
import app.speecher.protocol.defaultCleanupLevels

// The Writing tab: whether dictation is cleaned up, the profiles that say how, and what applies to
// all of them. And the pages for what cleanup can read and the custom prompt.

@Composable
fun WritingHome(
    settings: SpeecherSettings,
    onChange: (SpeecherSettings) -> Unit,
    onOpen: (Page) -> Unit,
) {
    val profiles = profileChoices(settings)
    var adding by rememberSaveable { mutableStateOf(false) }
    SpeecherScreen("Writing", onBack = null) {
        RowGroup {
            SwitchRow(
                "Clean up my words",
                settings.refinementEnabled,
                "Adds Insert refined to the dictation panel.",
                leading = { RowIcon(R.drawable.ic_cleanup) },
            ) {
                onChange(settings.copy(refinementEnabled = it))
            }
        }
        Reveal(settings.refinementEnabled) {
            Section("Cleanup level")
            ConnectedChoice(
                cleanupLabels.filterKeys { it in defaultCleanupLevels },
                settings.cleanupLevel,
                Modifier.padding(horizontal = 16.dp),
            ) {
                onChange(settings.withCleanupLevel(it))
            }
            RowGroup("Profiles") {
                profiles.forEach { (profile, label) ->
                    SettingRow(
                        label,
                        profileSummary(settings, profile),
                        leading = { RowIcon(profileIcon(profile)) },
                    ) {
                        onOpen(Page.Profile(profile))
                    }
                }
                AddRow("Add profile") { adding = true }
            }
            RowGroup("Apps") {
                SettingRow(
                    "Application rules",
                    if (settings.appRules.isEmpty()) "Built-in rules only"
                    else count(settings.appRules.size, "rule of your own", "rules of your own"),
                    leading = { RowIcon(R.drawable.ic_apps, IconTone.Tertiary) },
                ) {
                    onOpen(Page.AppRules)
                }
                DropdownRow(
                    "Fallback profile",
                    profiles,
                    settings.defaultWritingProfile,
                    "Used when the app doesn't suggest a profile.",
                    leading = { RowIcon(R.drawable.ic_writing, IconTone.Tertiary) },
                ) {
                    onChange(settings.copy(defaultWritingProfile = it))
                }
            }
            RowGroup("Cleanup") {
                SettingRow(
                    "Your rules",
                    if (settings.refinementRules.isEmpty()) "No rules"
                    else count(settings.refinementRules.size, "rule", "rules"),
                    leading = { RowIcon(R.drawable.ic_rule, IconTone.Secondary) },
                ) {
                    onOpen(Page.YourRules)
                }
                SettingRow(
                    "What cleanup can read",
                    contextSummary(settings),
                    leading = { RowIcon(R.drawable.ic_visibility, IconTone.Secondary) },
                ) {
                    onOpen(Page.CleanupContext)
                }
                SettingRow(
                    "Custom prompt",
                    if (settings.customSystemPromptEnabled) "On" else "Off",
                    leading = { RowIcon(R.drawable.ic_prompt, IconTone.Secondary) },
                ) {
                    onOpen(Page.CustomPrompt)
                }
            }
        }
    }
    if (adding) {
        FormSheet("Add profile", { adding = false }) { close ->
            var name by rememberSaveable { mutableStateOf("") }
            NameField(name, profiles.values) { name = it }
            SheetActions(nameFree(name, profiles.values), { close {} }) {
                close {
                    val profile =
                        WritingProfile(
                            customChoiceId(name, settings.writingProfiles.keys.map { it.id }),
                        )
                    val added = profile to WritingProfileSettings(name = name.trim())
                    onChange(settings.copy(writingProfiles = settings.writingProfiles + added))
                    onOpen(Page.Profile(profile))
                }
            }
        }
    }
}

private fun contextSummary(settings: SpeecherSettings): String {
    if (!settings.useTargetContext) return "Only the app's name"
    return listOfNotNull(
            "text around the cursor",
            "screen text".takeIf { settings.includeScreenText },
            "screenshot".takeIf { settings.includeScreenshot },
        )
        .joinToString(", ")
        .replaceFirstChar(Char::uppercase)
}

@Composable
fun CleanupContextPage(
    settings: SpeecherSettings,
    onChange: (SpeecherSettings) -> Unit,
    onBack: () -> Unit,
) {
    SpeecherScreen("What cleanup can read", onBack) {
        Note("Cleanup always gets the app's name, to pick a writing profile.")
        RowGroup {
            SwitchRow(
                "Text around the cursor",
                settings.useTargetContext,
                "Sends the field's placeholder and the text near the cursor.",
            ) {
                onChange(settings.copy(useTargetContext = it))
            }
            Reveal(settings.useTargetContext) {
                SwitchRow(
                    "Screen text",
                    settings.includeScreenText,
                    "Sends the visible text of the app you're dictating into.",
                ) {
                    onChange(settings.copy(includeScreenText = it))
                }
                SwitchRow(
                    "Screenshot",
                    settings.includeScreenshot,
                    "Sends a picture of that app. Needs a vision model.",
                ) {
                    onChange(settings.copy(includeScreenshot = it))
                }
            }
        }
    }
}

@Composable
fun CustomPromptPage(
    settings: SpeecherSettings,
    onChange: (SpeecherSettings) -> Unit,
    onBack: () -> Unit,
) {
    val prompt = settings.customSystemPrompt.ifEmpty { builtInDictationSystemPrompt }
    SpeecherScreen("Custom prompt", onBack) {
        RowGroup {
            SwitchRow(
                "Custom system prompt",
                settings.customSystemPromptEnabled,
                "Replaces the built-in dictation rules and cleanup levels with your own prompt. " +
                    "Tone and your rules still apply.",
            ) {
                onChange(settings.copy(customSystemPromptEnabled = it))
            }
        }
        Reveal(settings.customSystemPromptEnabled) {
            // Over the prompt, which grows as long as it needs.
            TextButton(
                { onChange(settings.copy(customSystemPrompt = builtInDictationSystemPrompt)) },
                Modifier.align(Alignment.End).padding(start = 16.dp, end = 16.dp, top = 8.dp),
                enabled = prompt != builtInDictationSystemPrompt,
            ) {
                Text("Reset to built-in")
            }
            OutlinedTextField(
                prompt,
                { onChange(settings.copy(customSystemPrompt = it)) },
                Modifier.fillMaxWidth().padding(horizontal = 16.dp),
                label = { Text("Prompt") },
            )
        }
    }
}

/** The last row of a card, which adds another to it. */
@Composable
internal fun AddRow(title: String, onClick: () -> Unit) {
    SettingRow(
        title,
        leading = { RowIcon(R.drawable.ic_add, IconTone.Secondary) },
        trailing = {},
        onClick = onClick,
    )
}

/** Whether [name] is set and none of [taken] goes by it, ignoring case. */
internal fun nameFree(name: String, taken: Collection<String>) =
    name.isNotBlank() && taken.none { it.equals(name.trim(), ignoreCase = true) }

/** A name field that says so when one of [taken] already goes by the name. */
@Composable
internal fun NameField(name: String, taken: Collection<String>, onChange: (String) -> Unit) {
    val duplicate = name.isNotBlank() && !nameFree(name, taken)
    OutlinedTextField(
        name,
        onChange,
        Modifier.fillMaxWidth().padding(horizontal = 16.dp),
        label = { Text("Name") },
        singleLine = true,
        isError = duplicate,
        supportingText = if (duplicate) ({ Text("That name is taken.") }) else null,
    )
}

/** Profiles set up differently from each other, one of them the person's own. */
internal val previewWritingSettings =
    SpeecherSettings(
        writingProfiles =
            SpeecherSettings().writingProfiles +
                mapOf(
                    WritingProfile.Work to
                        WritingProfileSettings(CleanupStrength.None, outputLanguage = "Spanish"),
                    WritingProfile.Email to
                        WritingProfileSettings(
                            CleanupStrength.StrongPolish,
                            Tone.Formal,
                            mapOf("headings" to false),
                        ),
                    WritingProfile("custom_standup") to WritingProfileSettings(name = "Standup"),
                ),
    )

@PreviewLightDark
@Composable
internal fun WritingPreview() = SpeecherTheme {
    var settings by remember { mutableStateOf(previewWritingSettings) }
    WritingHome(settings, { settings = it }, {})
}

@PreviewLightDark
@Composable
internal fun CleanupContextPreview() = SpeecherTheme {
    var settings by remember { mutableStateOf(SpeecherSettings()) }
    CleanupContextPage(settings, { settings = it }, {})
}

@PreviewLightDark
@Composable
internal fun CustomPromptPreview() = SpeecherTheme {
    var settings by remember { mutableStateOf(SpeecherSettings(customSystemPromptEnabled = true)) }
    CustomPromptPage(settings, { settings = it }, {})
}
