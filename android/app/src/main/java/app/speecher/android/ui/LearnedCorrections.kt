package app.speecher.android.ui

import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.PaddingValues
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.lazy.LazyColumn
import androidx.compose.foundation.lazy.itemsIndexed
import androidx.compose.material3.Icon
import androidx.compose.material3.ListItemDefaults
import androidx.compose.material3.Switch
import androidx.compose.material3.SwitchDefaults
import androidx.compose.runtime.Composable
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.saveable.rememberSaveable
import androidx.compose.runtime.setValue
import androidx.compose.ui.Modifier
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.res.painterResource
import androidx.compose.ui.semantics.contentDescription
import androidx.compose.ui.semantics.semantics
import androidx.compose.ui.tooling.preview.PreviewLightDark
import androidx.compose.ui.unit.Dp
import app.speecher.android.R
import app.speecher.android.dictation.targetApp
import app.speecher.android.settings.SpeecherSettings
import app.speecher.protocol.LearnedCorrection
import app.speecher.protocol.VocabularyWord
import kotlin.math.roundToInt

/**
 * The desktop's Learned corrections page: whether to learn, the words learned, newest first, and
 * the replacements an earlier release learned, each to turn off or open. Learning needs the
 * dictation button, the accessibility service that reads the field after an insertion;
 * [onTurnOnChip] opens the place to turn it on. [onEdit] goes straight to the store, so a
 * correction learned while the page is open is kept; the store's listener brings the change back in
 * [settings].
 */
@Composable
internal fun LearnedCorrections(
    settings: SpeecherSettings,
    onChange: (SpeecherSettings) -> Unit,
    chipEnabled: Boolean,
    onTurnOnChip: () -> Unit,
    onEdit: ((List<LearnedCorrection>) -> List<LearnedCorrection>) -> Unit,
    bottom: Dp,
) {
    val corrections = settings.learnedCorrections
    val words =
        remember(settings.vocabulary) {
            settings.vocabulary.filter { it.isLearned }.sortedByDescending { it.createdAtMs }
        }
    // The word open in the sheet.
    var openedWord by rememberSaveable { mutableStateOf<String?>(null) }
    // The id of the correction open in the sheet.
    var opened by rememberSaveable { mutableStateOf<String?>(null) }
    LazyColumn(
        Modifier.fillMaxSize(),
        contentPadding = PaddingValues(bottom = bottom),
        verticalArrangement = Arrangement.spacedBy(RowGap),
    ) {
        item("learn") {
            RowGroup {
                SwitchRow(
                    "Learn corrections",
                    settings.correctionLearningEnabled,
                    "After inserting text, briefly watch for your edits to it and learn repeated " +
                        "corrections.",
                    enabled = chipEnabled,
                ) {
                    onChange(settings.copy(correctionLearningEnabled = it))
                }
                Reveal(!chipEnabled) {
                    SettingRow(
                        "Turn on the dictation button",
                        "Learning corrections needs it.",
                        onClick = onTurnOnChip,
                    )
                }
            }
        }
        if (corrections.isEmpty() && words.isEmpty()) {
            item("empty") {
                EmptyState(
                    R.drawable.ic_learn,
                    "Nothing learned yet",
                    "When you fix a dictated word the same way more than once, it appears here.",
                    Modifier.animateItem(),
                )
            }
        }
        if (words.isNotEmpty()) item("words") { Section("Words") }
        itemsIndexed(words, key = { _, word -> "word ${word.term}" }) { index, word ->
            EntryRow(
                word.term,
                word.context.ifEmpty { null },
                ListItemDefaults.segmentedShapes(index, words.size),
            ) {
                openedWord = word.term
            }
        }
        if (corrections.isNotEmpty()) item("replacements") { Section("Replacements") }
        itemsIndexed(corrections, key = { _, entry -> "entry ${entry.id}" }) { index, correction ->
            EntryRow(
                correction.corrected,
                heardLine(correction),
                ListItemDefaults.segmentedShapes(index, corrections.size),
                trailing = {
                    CorrectionSwitch(correction) { enabled ->
                        onEdit { stored ->
                            stored.map {
                                if (it.id == correction.id) it.copy(enabled = enabled) else it
                            }
                        }
                    }
                },
            ) {
                opened = correction.id
            }
        }
    }
    words
        .firstOrNull { it.term == openedWord }
        ?.let { word ->
            FormSheet(
                word.term,
                onDelete = { onChange(settings.copy(vocabulary = settings.vocabulary - word)) },
                onClosed = { openedWord = null },
            ) {
                Note(listOfNotNull(evidenceLine(word), usageLine(word)).joinToString("\n"))
            }
        }
    corrections
        .firstOrNull { it.id == opened }
        ?.let { correction ->
            FormSheet(
                correction.corrected,
                onDelete = {
                    onEdit { stored -> stored.filter { it.id != correction.id } }
                    opened = null
                },
                onClosed = { opened = null },
            ) {
                Note(
                    heardLine(correction) +
                        "\nLearned automatically · confidence " +
                        "${(correction.confidence * 100).roundToInt()}%",
                )
            }
        }
}

/** "Learned from 2 edits, 75% sure", or null for a word learned before that was kept. */
private fun evidenceLine(word: VocabularyWord): String? {
    if (word.evidenceCount == 0) return null
    val edits = count(word.evidenceCount, "edit", "edits")
    return "Learned from $edits, ${(word.confidence * 100).roundToInt()}% sure"
}

/** What was heard, and the app the correction was learned in. */
@Composable
private fun heardLine(correction: LearnedCorrection): String {
    val packages = LocalContext.current.packageManager
    val id = correction.applicationId
    val app =
        remember(id) {
            if (id.isEmpty()) "All apps" else targetApp(id, packages, false).label.ifEmpty { id }
        }
    return "Heard “${correction.original}” · $app"
}

/** Apart from the row, which opens the correction. Drawn as [SwitchRow]'s. */
@Composable
private fun CorrectionSwitch(
    correction: LearnedCorrection,
    onCheckedChange: (Boolean) -> Unit,
) {
    Switch(
        correction.enabled,
        onCheckedChange,
        Modifier.semantics { contentDescription = "Use ${correction.corrected}" },
        thumbContent = {
            if (correction.enabled) {
                Icon(
                    painterResource(R.drawable.ic_check),
                    contentDescription = null,
                    Modifier.size(SwitchDefaults.IconSize),
                )
            }
        },
    )
}

private val previewCorrections =
    listOf(
        LearnedCorrection("1", "speaker", "Speecher", "com.Slack", 1, 0.75, evidenceCount = 2),
        LearnedCorrection("2", "github", "GitHub", "", 1, 0.98),
        LearnedCorrection("3", "cube control", "kubectl", "com.termux", 1, 0.75, enabled = false),
    )

@PreviewLightDark
@Composable
internal fun SettingsCorrectionsPreview() =
    VocabularyPreview(
        SpeecherSettings(
            vocabulary =
                listOf(VocabularyWord("Qt", source = "learned", createdAtMs = 1_790_000_000_000)),
            learnedCorrections = previewCorrections,
        ),
        VocabularySegment.Learned,
    )

@PreviewLightDark
@Composable
internal fun SettingsCorrectionsChipOffPreview() =
    VocabularyPreview(SpeecherSettings(), VocabularySegment.Learned, chipEnabled = false)
