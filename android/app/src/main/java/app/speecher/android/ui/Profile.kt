package app.speecher.android.ui

import androidx.compose.foundation.layout.ColumnScope
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.padding
import androidx.compose.material3.AlertDialog
import androidx.compose.material3.OutlinedTextField
import androidx.compose.material3.Text
import androidx.compose.material3.TextButton
import androidx.compose.runtime.Composable
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.saveable.rememberSaveable
import androidx.compose.runtime.setValue
import androidx.compose.ui.Modifier
import androidx.compose.ui.tooling.preview.PreviewLightDark
import androidx.compose.ui.unit.dp
import app.speecher.android.R
import app.speecher.android.settings.SpeecherSettings
import app.speecher.android.settings.profileDeletionNotice
import app.speecher.protocol.CleanupStrength
import app.speecher.protocol.RuleGroup
import app.speecher.protocol.Tone
import app.speecher.protocol.WritingProfile
import app.speecher.protocol.WritingProfileSettings
import app.speecher.protocol.builtInProfileLabels
import app.speecher.protocol.builtInRefinementRules
import app.speecher.protocol.changedBuiltInRules
import app.speecher.protocol.cleanupLevel
import app.speecher.protocol.ruleOn
import app.speecher.protocol.withRule
import app.speecher.protocol.withoutBuiltInRules

// One writing profile: its cleanup level, tone, output language and rules.

internal val cleanupLabels =
    mapOf(
        CleanupStrength.None to "None",
        CleanupStrength.LightCleanup to "Light",
        CleanupStrength.Balanced to "Medium",
        CleanupStrength.StrongPolish to "High",
    )

private val toneLabels =
    mapOf(
        Tone.None to "No tone override",
        Tone.Formal to "Formal",
        Tone.Casual to "Casual",
        Tone.VeryCasual to "Very casual",
        Tone.Excited to "Excited",
        Tone.GenZ to "Gen Z",
    )

/** Every profile, by id: the built-ins, then the custom ones by name. */
internal fun profileChoices(settings: SpeecherSettings): Map<WritingProfile, String> =
    builtInProfileLabels +
        settings.writingProfiles.filterKeys { !it.isBuiltIn }.mapValues { it.value.name }

internal fun profileIcon(profile: WritingProfile): Int =
    when (profile) {
        WritingProfile.Work -> R.drawable.ic_work
        WritingProfile.Email -> R.drawable.ic_mail
        WritingProfile.Personal -> R.drawable.ic_person
        WritingProfile.AiCoding -> R.drawable.ic_code
        WritingProfile.Other -> R.drawable.ic_more
        else -> R.drawable.ic_writing
    }

/** What sets a profile apart, as one line: "High cleanup · 1 changed · Formal · Spanish". */
internal fun profileSummary(settings: SpeecherSettings, profile: WritingProfile): String {
    val behavior = settings.writingProfiles.getValue(profile)
    val level = settings.cleanupLevel(profile)
    val changed = behavior.changedBuiltInRules
    return listOfNotNull(
            if (level == CleanupStrength.None) "No cleanup"
            else "${cleanupLabels.getValue(level)} cleanup",
            "$changed changed".takeIf { changed > 0 },
            toneLabels[behavior.tone].takeIf { behavior.tone != Tone.None },
            behavior.outputLanguage.takeIf(String::isNotBlank),
        )
        .joinToString(" · ")
}

/** The built-in rules' labels, by id, in the order the profile screen lists them. */
internal val builtInRuleLabels =
    mapOf(
        "fillers" to "Remove filler words and false starts",
        "smoothing" to "Smooth clumsy phrasing",
        "structure" to "Add paragraphs and lists",
        "rewrite" to "Rewrite for clarity and flow",
        "headings" to "Add short headings",
        "digits" to "Write numbers, times and dates as digits",
        "markdown" to "Use light Markdown",
        "noEmDashes" to "Avoid em dashes",
        "codingAgent" to "Write as a prompt for a coding agent",
        "britishSpelling" to "Use British spelling",
        "lowercase" to "Write in lowercase",
    )

private val ruleGroupLabels =
    mapOf(
        RuleGroup.Cleanup to "Cleanup",
        RuleGroup.Formatting to "Formatting",
        RuleGroup.More to "More",
    )

@Composable
fun ProfilePage(
    profile: WritingProfile,
    settings: SpeecherSettings,
    onChange: (SpeecherSettings) -> Unit,
    onBack: () -> Unit,
) {
    // Deleting the profile closes the page, which shows it as it was while it slides away.
    var latest by remember { mutableStateOf(settings.writingProfiles[profile]) }
    settings.writingProfiles[profile]?.let { latest = it }
    val behavior = latest ?: return
    fun update(next: WritingProfileSettings) =
        onChange(settings.copy(writingProfiles = settings.writingProfiles + (profile to next)))
    val name = builtInProfileLabels[profile] ?: behavior.name
    val level = behavior.cleanupLevel(settings.cleanupLevel)
    var renaming by rememberSaveable { mutableStateOf(false) }
    var choosingLanguage by rememberSaveable { mutableStateOf(false) }
    var deleting by rememberSaveable { mutableStateOf(false) }
    // None with no output language refines nothing, so the rules have nothing to act on.
    val refines = level != CleanupStrength.None || behavior.outputLanguage.isNotBlank()

    SpeecherScreen(name, onBack) {
        CleanupLevel(behavior.cleanupStrength, settings.cleanupLevel) {
            onChange(settings.withProfileCleanupLevel(profile, it))
        }
        Reveal(behavior.changedBuiltInRules > 0) {
            TextButton(
                { update(behavior.withoutBuiltInRules()) },
                Modifier.padding(start = 16.dp, top = 4.dp),
            ) {
                Text("Reset to ${cleanupLabels.getValue(level)}")
            }
        }
        Reveal(!refines) { Note("None skips cleanup, so the tone and rules have no effect.") }
        RowGroup {
            if (!profile.isBuiltIn) SettingRow("Name", name) { renaming = true }
            DropdownRow("Tone", toneLabels, behavior.tone) { update(behavior.copy(tone = it)) }
            SettingRow(
                "Output language",
                behavior.outputLanguage.ifBlank { "Same as spoken" },
            ) {
                choosingLanguage = true
            }
        }
        Reveal(refines) { RuleSwitches(settings, profile, behavior, level, ::update) }
        if (!profile.isBuiltIn) {
            RowGroup {
                SettingRow(
                    "Delete profile",
                    leading = { RowIcon(R.drawable.ic_delete, IconTone.Error) },
                    trailing = {},
                ) {
                    deleting = true
                }
            }
        }
    }

    if (renaming) {
        val taken = (profileChoices(settings) - profile).values
        FormSheet("Rename profile", { renaming = false }) { close ->
            var typed by rememberSaveable { mutableStateOf(name) }
            NameField(typed, taken) { typed = it }
            SheetActions(nameFree(typed, taken), { close {} }, "Save") {
                close { update(behavior.copy(name = typed.trim())) }
            }
        }
    }
    if (choosingLanguage) {
        FormSheet("Output language", { choosingLanguage = false }) { close ->
            var typed by rememberSaveable { mutableStateOf(behavior.outputLanguage) }
            OutlinedTextField(
                typed,
                { typed = it },
                Modifier.fillMaxWidth().padding(horizontal = 16.dp),
                placeholder = { Text("Same as spoken") },
                supportingText = { Text("Translates what you say, with at least Light cleanup.") },
                singleLine = true,
            )
            SheetActions(canConfirm = true, { close {} }, "Save") {
                close { update(behavior.copy(outputLanguage = typed.trim())) }
            }
        }
    }
    if (deleting) {
        DeleteProfileDialog(
            name,
            settings.profileDeletionNotice(profile),
            onDismiss = { deleting = false },
        ) {
            deleting = false
            onChange(settings.withWritingProfiles(settings.writingProfiles - profile))
            onBack()
        }
    }
}

/** The profile's [own] level, or null while it follows the [default] one set on Writing. */
@Composable
private fun ColumnScope.CleanupLevel(
    own: CleanupStrength?,
    default: CleanupStrength,
    onChange: (CleanupStrength?) -> Unit,
) {
    // The level the choice shows as it folds away.
    var shown by remember { mutableStateOf(own ?: default) }
    if (own != null) shown = own
    RowGroup("Cleanup level") {
        SwitchRow("Follow the default", own == null, cleanupLabels.getValue(default)) {
            onChange(if (it) null else default)
        }
    }
    Reveal(own != null) {
        ConnectedChoice(
            cleanupLabels,
            shown,
            Modifier.padding(start = 16.dp, end = 16.dp, top = 8.dp),
            onSelect = onChange,
        )
    }
}

/**
 * A switch per rule for [profile]: the built-in rules by group, then the person's own. A custom
 * system prompt replaces the built-in rules, so theirs are off limits.
 */
@Composable
private fun RuleSwitches(
    settings: SpeecherSettings,
    profile: WritingProfile,
    behavior: WritingProfileSettings,
    level: CleanupStrength,
    onChange: (WritingProfileSettings) -> Unit,
) {
    val rules = settings.refinementRules
    fun on(id: String) = ruleOn(id, profile, behavior, level, rules)
    fun switch(id: String, on: Boolean) = onChange(behavior.withRule(id, on, profile, level, rules))
    // A blank custom prompt leaves the built-in rules in place, as dictationSystemPrompt does.
    val customPrompt =
        settings.customSystemPromptEnabled && settings.customSystemPrompt.isNotBlank()
    if (customPrompt)
        Note("The custom system prompt replaces the built-in rules. Yours still apply.")
    builtInRefinementRules
        .groupBy { it.group }
        .forEach { (group, inGroup) ->
            RowGroup(ruleGroupLabels.getValue(group)) {
                inGroup.forEach { rule ->
                    SwitchRow(
                        builtInRuleLabels.getValue(rule.id),
                        on(rule.id),
                        enabled = !customPrompt,
                    ) {
                        switch(rule.id, it)
                    }
                }
            }
        }
    if (rules.isEmpty()) return
    RowGroup("Your rules") {
        rules.forEach { rule ->
            SwitchRow(
                rule.name,
                on(rule.id),
                rule.instruction.trim().takeIf(String::isNotEmpty),
            ) {
                switch(rule.id, it)
            }
        }
    }
}

/** Asks before deleting [name], with what else that changes as [notice], empty for nothing. */
@Composable
private fun DeleteProfileDialog(
    name: String,
    notice: String,
    onDismiss: () -> Unit,
    onDelete: () -> Unit,
) {
    AlertDialog(
        onDismiss,
        confirmButton = { TextButton(onDelete) { Text("Delete") } },
        dismissButton = { TextButton(onDismiss) { Text("Cancel") } },
        title = { Text("Delete $name?") },
        text = if (notice.isEmpty()) null else ({ Text(notice) }),
    )
}

@Composable
private fun ProfilePreview(profile: WritingProfile) = SpeecherTheme {
    var settings by remember { mutableStateOf(previewWritingSettings) }
    ProfilePage(profile, settings, { settings = it }, {})
}

/** Only translated, so its rules still show. */
@PreviewLightDark
@Composable
internal fun SettingsProfilesPreview() = ProfilePreview(WritingProfile.Work)

/** A rule changed from what its level starts with. */
@PreviewLightDark
@Composable
internal fun ProfileChangedPreview() = ProfilePreview(WritingProfile.Email)

@PreviewLightDark
@Composable
internal fun ProfileCustomPreview() = ProfilePreview(WritingProfile("custom_standup"))
