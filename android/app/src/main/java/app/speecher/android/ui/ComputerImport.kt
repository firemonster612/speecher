package app.speecher.android.ui

import androidx.compose.animation.Crossfade
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.ColumnScope
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.shape.CircleShape
import androidx.compose.material3.Button
import androidx.compose.material3.ExperimentalMaterial3ExpressiveApi
import androidx.compose.material3.LoadingIndicator
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.OutlinedButton
import androidx.compose.material3.Surface
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.text.AnnotatedString
import androidx.compose.ui.text.SpanStyle
import androidx.compose.ui.text.buildAnnotatedString
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.text.style.TextAlign
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.text.withStyle
import androidx.compose.ui.tooling.preview.PreviewLightDark
import androidx.compose.ui.unit.dp
import androidx.lifecycle.ViewModel
import androidx.lifecycle.viewModelScope
import app.speecher.android.R
import app.speecher.android.settings.SpeecherSettings
import app.speecher.android.transfer.Changes
import app.speecher.android.transfer.ComputerSettings
import app.speecher.android.transfer.ImportFailed
import app.speecher.android.transfer.ImportFailure
import app.speecher.android.transfer.ImportPreview
import app.speecher.android.transfer.fetchSettings
import app.speecher.android.transfer.importPreview
import app.speecher.android.transfer.parseImportLink
import app.speecher.android.transfer.withImported
import app.speecher.protocol.Replacement
import app.speecher.protocol.VocabularyWord
import kotlinx.coroutines.Job
import kotlinx.coroutines.launch

/** Where an import from the computer is. */
sealed interface ImportState {
    data class Fetching(val computer: String) : ImportState

    data class Failed(val failure: ImportFailure) : ImportState

    data class Fetched(val settings: ComputerSettings) : ImportState
}

/**
 * The import the Import from computer page shows, and its fetch. Kept outside the activity because
 * the computer serves its settings once, so recreating the activity must not lose them.
 */
class ComputerImportViewModel : ViewModel() {
    /** Null when no import is open. */
    var state by mutableStateOf<ImportState?>(null)
        private set

    private var fetch: Job? = null

    /** Fetches the settings the [scanned] code points at, for the page to preview. */
    fun importFrom(scanned: String) {
        fetch?.cancel()
        val link =
            try {
                parseImportLink(scanned)
            } catch (failed: ImportFailed) {
                state = ImportState.Failed(failed.failure)
                return
            }
        state = ImportState.Fetching(link.computer)
        fetch = viewModelScope.launch {
            state =
                try {
                    ImportState.Fetched(fetchSettings(link))
                } catch (failed: ImportFailed) {
                    ImportState.Failed(failed.failure)
                }
        }
    }

    fun fail(failure: ImportFailure) {
        fetch?.cancel()
        state = ImportState.Failed(failure)
    }

    fun dismiss() {
        fetch?.cancel()
        state = null
    }
}

/**
 * The Import from computer page: fetching, why it failed, or what importing would change against
 * the [phone]'s settings, with Cancel and Import. When there is nothing to show, Done still merges,
 * since the computer may have larger use counts.
 */
@Composable
fun ComputerImport(
    state: ImportState,
    phone: SpeecherSettings,
    onBack: () -> Unit,
    onScanAgain: () -> Unit,
    onImport: (ComputerSettings) -> Unit,
    onDone: (ComputerSettings) -> Unit,
) {
    Crossfade(state, animationSpec = MaterialTheme.motionScheme.defaultEffectsSpec()) { shown ->
        when (shown) {
            is ImportState.Fetching -> Fetching(shown.computer, onBack)
            is ImportState.Failed -> Failed(shown.failure, onBack, onScanAgain)
            is ImportState.Fetched -> {
                val computer = shown.settings
                // Not again once imported, or the page would say so while it slides away.
                val preview = remember(computer) { importPreview(phone, computer) }
                if (preview.changesNothing) UpToDate(computer, onBack) { onDone(computer) }
                else
                    SpeecherScreen(
                        TITLE,
                        onBack,
                        bottomBar = {
                            BottomActions {
                                OutlinedButton(onBack, Modifier.weight(1f)) { Text("Cancel") }
                                Button({ onImport(computer) }, Modifier.weight(1f)) {
                                    Text("Import")
                                }
                            }
                        },
                    ) {
                        ImportPreviewList(computer, phone, preview)
                    }
            }
        }
    }
}

private const val TITLE = "Import from computer"

@OptIn(ExperimentalMaterial3ExpressiveApi::class)
@Composable
private fun Fetching(computer: String, onBack: () -> Unit) {
    StatusScreen(onBack) {
        LoadingIndicator(Modifier.size(64.dp))
        Text(
            buildAnnotatedString {
                append("Getting your settings from ")
                bold(computer)
                append("…")
            },
            textAlign = TextAlign.Center,
            color = MaterialTheme.colorScheme.onSurfaceVariant,
        )
    }
}

@Composable
private fun Failed(failure: ImportFailure, onBack: () -> Unit, onScanAgain: () -> Unit) {
    StatusScreen(onBack) {
        RowIcon(R.drawable.ic_error, IconTone.Error)
        Text(
            failure.title,
            textAlign = TextAlign.Center,
            style = MaterialTheme.typography.headlineSmall,
        )
        if (failure.detail.isNotEmpty()) {
            Text(
                failure.detail,
                textAlign = TextAlign.Center,
                color = MaterialTheme.colorScheme.onSurfaceVariant,
            )
        }
        Button(onScanAgain) { Text("Scan again") }
    }
}

@Composable
private fun UpToDate(computer: ComputerSettings, onBack: () -> Unit, onDone: () -> Unit) {
    StatusScreen(
        onBack,
        bottomBar = { BottomActions { Button(onDone, Modifier.weight(1f)) { Text("Done") } } },
    ) {
        RowIcon(R.drawable.ic_check)
        Text(
            "Everything from ${computer.computer} is already on this phone.",
            textAlign = TextAlign.Center,
        )
    }
}

/** The page with [content] centred on it. */
@Composable
private fun StatusScreen(
    onBack: () -> Unit,
    bottomBar: @Composable () -> Unit = {},
    content: @Composable ColumnScope.() -> Unit,
) {
    SpeecherScreen(
        TITLE,
        onBack,
        bottomBar = bottomBar,
        verticalArrangement = Arrangement.Center,
    ) {
        Column(
            Modifier.fillMaxWidth().padding(horizontal = 32.dp),
            Arrangement.spacedBy(16.dp),
            Alignment.CenterHorizontally,
            content,
        )
    }
}

@Composable
private fun ImportPreviewList(
    computer: ComputerSettings,
    phone: SpeecherSettings,
    preview: ImportPreview,
) {
    Text(
        buildAnnotatedString {
            append("From ")
            bold(computer.computer)
            append(
                ". Nothing on this phone is deleted. Where both have the same item, the " +
                    "computer's version replaces the phone's.",
            )
        },
        Modifier.padding(horizontal = 28.dp, vertical = 8.dp),
        style = MaterialTheme.typography.bodyMedium,
        color = MaterialTheme.colorScheme.onSurfaceVariant,
    )
    val vocabulary = preview.vocabulary
    Group(
        "Vocabulary",
        vocabulary,
        count(computer.vocabulary.size, "term", "terms") to
            names(computer.vocabulary.map { it.term }),
        "Already on this phone" to
            "${gets(vocabulary.updated.size)} the computer's context or profiles",
    )
    val replacements = preview.replacements
    Group(
        "Replacements and snippets",
        replacements,
        count(computer.replacements.size, "replacement", "replacements") to
            names(computer.replacements.map { it.phrase }),
        "Already on this phone" to "${gets(replacements.updated.size)} the computer's text",
    )
    val labels = profileChoices(phone.withImported(computer))
    val profiles = preview.writingProfiles
    Group(
        "Writing Profiles",
        profiles,
        names(profiles.added.map(labels::getValue)) to
            "Your own profiles, with their tones and levels",
        names(profiles.updated.map(labels::getValue)) to "Different settings on the computer",
    )
    val rules = preview.rules
    Group(
        "Your rules",
        rules,
        names(rules.added) to "Rules you wrote on the computer",
        names(rules.updated) to "Different on the computer",
    )
}

/**
 * One kind of item under [title], left out when the import changes none: a row about those added,
 * and one about those updated, each as headline and supporting text.
 */
@Composable
private fun Group(
    title: String,
    changes: Changes<*>,
    addedRow: Pair<String, String>,
    updatedRow: Pair<String, String>,
) {
    if (changes.isEmpty) return
    val colors = MaterialTheme.colorScheme
    RowGroup(title) {
        if (changes.added.isNotEmpty()) {
            ChangeRow(addedRow, "${changes.added.size} new", colors.secondaryContainer)
        }
        if (changes.updated.isNotEmpty()) {
            ChangeRow(updatedRow, "${changes.updated.size} updated", colors.tertiaryContainer)
        }
    }
}

/** A row of the preview, with a tag saying what the import does. */
@Composable
private fun ChangeRow(row: Pair<String, String>, tag: String, tagColor: Color) {
    SettingRow(
        row.first,
        supportingContent = {
            Text(row.second, maxLines = 2, overflow = TextOverflow.Ellipsis)
        },
        trailing = { Tag(tag, tagColor) },
    )
}

private fun gets(n: Int) = if (n == 1) "1 gets" else "$n get"

@Composable
private fun Tag(text: String, color: Color) {
    Surface(shape = CircleShape, color = color) {
        Text(
            text,
            Modifier.padding(horizontal = 10.dp, vertical = 4.dp),
            style = MaterialTheme.typography.labelMedium,
        )
    }
}

/** The first few [names], then how many more there are. */
private fun names(names: List<String>): String =
    if (names.size <= SHOWN_NAMES) names.joinToString(", ")
    else names.take(SHOWN_NAMES).joinToString(", ") + " and ${names.size - SHOWN_NAMES} more"

private const val SHOWN_NAMES = 4

private fun AnnotatedString.Builder.bold(text: String) {
    withStyle(SpanStyle(fontWeight = FontWeight.Bold)) { append(text) }
}

private val previewPhone = SpeecherSettings(vocabulary = listOf(VocabularyWord("Kubernetes")))

private val previewComputer =
    ComputerSettings(
        "studio-pc",
        listOf("Kubernetes", "Priya", "Grafana", "Postgres", "Tailscale", "ktfmt").map {
            VocabularyWord(it, context = "work")
        },
        listOf(Replacement("my address", "12 Example Street")),
        emptyMap(),
        emptyList(),
    )

@Composable
private fun ComputerImportPreview(state: ImportState) = SpeecherTheme {
    ComputerImport(state, previewPhone, {}, {}, {}, {})
}

@PreviewLightDark
@Composable
internal fun ComputerImportFetchingPreview() =
    ComputerImportPreview(ImportState.Fetching("studio-pc"))

@PreviewLightDark
@Composable
internal fun ComputerImportFetchedPreview() =
    ComputerImportPreview(ImportState.Fetched(previewComputer))

@PreviewLightDark
@Composable
internal fun ComputerImportFailedPreview() =
    ComputerImportPreview(ImportState.Failed(ImportFailure.Unreachable))
