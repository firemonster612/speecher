package app.speecher.android.ui

import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.padding
import androidx.compose.material3.OutlinedTextField
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.saveable.rememberSaveable
import androidx.compose.runtime.setValue
import androidx.compose.ui.Modifier
import androidx.compose.ui.tooling.preview.PreviewLightDark
import androidx.compose.ui.unit.Dp
import androidx.compose.ui.unit.dp
import app.speecher.android.R
import app.speecher.android.settings.SpeecherSettings
import app.speecher.protocol.Replacement
import app.speecher.protocol.normalizedPhrase
import app.speecher.protocol.replacementProblems

/**
 * The desktop's Replacements & snippets page: each spoken phrase and its text, editable in a sheet.
 */
@Composable
internal fun Replacements(
    settings: SpeecherSettings,
    onChange: (SpeecherSettings) -> Unit,
    importFailure: String?,
    bottom: Dp,
) {
    // The phrase open in the editor, empty for a new rule.
    var editing by rememberSaveable { mutableStateOf<String?>(null) }
    fun save(replacements: List<Replacement>) {
        onChange(settings.copy(replacements = replacements))
        editing = null
    }
    EntryList(
        settings.replacements,
        key = { it.phrase },
        matches = { rule, text ->
            rule.phrase.contains(text, ignoreCase = true) ||
                rule.text.contains(text, ignoreCase = true)
        },
        importFailure,
        bottom,
        "Add replacement",
        onAdd = { editing = "" },
        empty = {
            EmptyState(
                R.drawable.ic_replace,
                "No replacements or snippets",
                "Add a spoken phrase and the exact text to put in its place.",
            )
        },
    ) { rule, shapes ->
        EntryRow(rule.phrase, rule.text.replace('\n', ' '), shapes) { editing = rule.phrase }
    }
    editing?.let { phrase ->
        val rule = settings.replacements.firstOrNull { it.phrase == phrase }
        ReplacementEditor(
            rule ?: Replacement("", ""),
            settings.replacements.filter { it != rule },
            onDelete = rule?.let { { save(settings.replacements - it) } },
            onDismiss = { editing = null },
        ) { next ->
            save(
                if (rule == null) settings.replacements + next
                else settings.replacements.map { if (it == rule) next else it },
            )
        }
    }
}

/**
 * A rule's spoken phrase and its text, in a sheet. Saved once it could join the [others] without a
 * problem: the phrase has a letter or number and reads unlike theirs, and the text is set.
 */
@Composable
private fun ReplacementEditor(
    rule: Replacement,
    others: List<Replacement>,
    onDelete: (() -> Unit)?,
    onDismiss: () -> Unit,
    onSave: (Replacement) -> Unit,
) {
    var phrase by rememberSaveable { mutableStateOf(rule.phrase) }
    var text by rememberSaveable { mutableStateOf(rule.text) }
    val normalized = normalizedPhrase(phrase)
    val duplicate =
        normalized.isNotEmpty() && others.any { normalizedPhrase(it.phrase) == normalized }
    FormSheet(rule.phrase.ifEmpty { "New replacement" }, onDismiss, onDelete) { close ->
        OutlinedTextField(
            phrase,
            { phrase = it },
            Modifier.fillMaxWidth().padding(horizontal = 16.dp),
            label = { Text("Spoken phrase") },
            singleLine = true,
            isError = duplicate,
            supportingText = {
                Text(
                    if (duplicate) "That phrase is already listed."
                    else "Matching ignores case and treats punctuation as spaces.",
                )
            },
        )
        OutlinedTextField(
            text,
            { text = it },
            Modifier.fillMaxWidth().padding(horizontal = 16.dp),
            label = { Text("Exact replacement or snippet") },
            placeholder = { Text("Sent on {date} at {time}") },
            supportingText = {
                Text("{date} and {time} become today's date and the current time.")
            },
            minLines = 3,
            maxLines = 8,
        )
        SheetActions(
            replacementProblems(others + Replacement(phrase, text)).isEmpty(),
            { close {} },
            "Save",
        ) {
            val next = Replacement(phrase.trim(), text)
            close { onSave(next) }
        }
    }
}

@PreviewLightDark
@Composable
internal fun SettingsReplacementsPreview() =
    VocabularyPreview(
        SpeecherSettings(
            replacements =
                listOf(
                    Replacement("my email", "sam@example.com"),
                    Replacement("sign off", "Thanks,\nSam\nSent on {date} at {time}"),
                    Replacement("home address", "123 Main Street\nSpringfield"),
                ),
        ),
        VocabularySegment.Replacements,
    )

/** With an import that failed, which [VocabularyHome] only shows after a real one. */
@PreviewLightDark
@Composable
internal fun SettingsReplacementsEmptyPreview() = SpeecherTheme {
    PageFrame("Vocabulary", onBack = null) { padding ->
        Box(Modifier.padding(top = padding.calculateTopPadding())) {
            Replacements(
                SpeecherSettings(),
                {},
                "Row 2 duplicates the normalized spoken phrase from row 1.",
                padding.calculateBottomPadding(),
            )
        }
    }
}
