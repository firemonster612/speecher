package app.speecher.android.ui

import androidx.activity.compose.rememberLauncherForActivityResult
import androidx.activity.result.contract.ActivityResultContracts
import androidx.compose.animation.AnimatedContent
import androidx.compose.animation.fadeIn
import androidx.compose.animation.fadeOut
import androidx.compose.animation.slideInHorizontally
import androidx.compose.animation.slideOutHorizontally
import androidx.compose.animation.togetherWith
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.PaddingValues
import androidx.compose.foundation.layout.calculateEndPadding
import androidx.compose.foundation.layout.calculateStartPadding
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.lazy.LazyColumn
import androidx.compose.foundation.lazy.LazyItemScope
import androidx.compose.foundation.lazy.itemsIndexed
import androidx.compose.foundation.lazy.rememberLazyListState
import androidx.compose.material3.Checkbox
import androidx.compose.material3.Icon
import androidx.compose.material3.ListItem
import androidx.compose.material3.ListItemDefaults
import androidx.compose.material3.ListItemShapes
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.OutlinedTextField
import androidx.compose.material3.SegmentedListItem
import androidx.compose.material3.SmallExtendedFloatingActionButton
import androidx.compose.material3.Text
import androidx.compose.material3.TextButton
import androidx.compose.runtime.Composable
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.rememberCoroutineScope
import androidx.compose.runtime.rememberUpdatedState
import androidx.compose.runtime.saveable.rememberSaveable
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.platform.LocalLayoutDirection
import androidx.compose.ui.res.painterResource
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.tooling.preview.PreviewLightDark
import androidx.compose.ui.unit.Dp
import androidx.compose.ui.unit.IntOffset
import androidx.compose.ui.unit.dp
import app.speecher.android.R
import app.speecher.android.provider.SpeechProvider
import app.speecher.android.provider.label
import app.speecher.android.provider.takesKeyTerms
import app.speecher.android.settings.SettingsStore
import app.speecher.android.settings.SpeecherSettings
import app.speecher.protocol.MAX_REFINEMENT_TERMS
import app.speecher.protocol.MAX_SPEECH_TERMS
import app.speecher.protocol.VocabularyWord
import app.speecher.protocol.WritingProfile
import app.speecher.protocol.WritingProfileSettings
import app.speecher.protocol.claudeVoiceKeyterms
import app.speecher.protocol.cloudVocabularyTerms
import app.speecher.protocol.importReplacements
import app.speecher.protocol.normalizedVocabulary
import app.speecher.protocol.parseVocabularyCsv
import app.speecher.protocol.sameTerm
import app.speecher.protocol.speechTerms
import java.io.IOException
import java.text.DateFormat
import java.util.Date
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.launch
import kotlinx.coroutines.withContext

// The Vocabulary tab: its frame, the list and editor sheet its segments share, and the Words
// segment. Replacements.kt and LearnedCorrections.kt hold the other two.

internal enum class VocabularySegment(val label: String) {
    Words("Words"),
    Replacements("Replacements"),
    Learned("Learned"),
}

/** Everything that decides how words are spelled, on one tab that opens at [start]. */
@Composable
internal fun VocabularyHome(
    settings: SpeecherSettings,
    onChange: (SpeecherSettings) -> Unit,
    chipEnabled: Boolean,
    onTurnOnChip: () -> Unit,
    start: VocabularySegment = VocabularySegment.Words,
) {
    var segment by rememberSaveable { mutableStateOf(start) }
    // The settings as they are when an import finishes reading, which may be after a dictation
    // has counted uses.
    val latest by rememberUpdatedState(settings)
    val wordImport = rememberFileImport { csv ->
        val words = withContext(Dispatchers.Default) { parseVocabularyCsv(csv) }
        // After the list, so a term already in it keeps its own settings.
        onChange(latest.copy(vocabulary = normalizedVocabulary(latest.vocabulary + words)))
    }
    val snippetImport = rememberFileImport { json ->
        onChange(latest.copy(replacements = importReplacements(latest.replacements, json)))
    }
    val context = LocalContext.current
    val store = remember(context) { SettingsStore(context) }
    PageFrame(
        "Vocabulary",
        onBack = null,
        actions = {
            when (segment) {
                VocabularySegment.Words -> TextButton(wordImport.pick) { Text("Import CSV…") }
                VocabularySegment.Replacements ->
                    TextButton(snippetImport.pick) { Text("Import JSON…") }
                VocabularySegment.Learned ->
                    TextButton(
                        store::undoLastCorrection,
                        enabled = settings.canUndoCorrection,
                    ) {
                        Text("Undo last correction")
                    }
            }
        },
    ) { padding ->
        val direction = LocalLayoutDirection.current
        val bottom = padding.calculateBottomPadding()
        Column(
            Modifier.fillMaxSize()
                .padding(
                    start = padding.calculateStartPadding(direction),
                    top = padding.calculateTopPadding(),
                    end = padding.calculateEndPadding(direction),
                ),
        ) {
            ConnectedChoice(
                VocabularySegment.entries.associateWith { it.label },
                segment,
                Modifier.padding(horizontal = 16.dp, vertical = 8.dp),
            ) {
                segment = it
            }
            val slide = MaterialTheme.motionScheme.defaultSpatialSpec<IntOffset>()
            val fade = MaterialTheme.motionScheme.defaultEffectsSpec<Float>()
            AnimatedContent(
                segment,
                transitionSpec = {
                    val side = if (targetState > initialState) 1 else -1
                    slideInHorizontally(slide) { side * it / 4 } + fadeIn(fade) togetherWith
                        slideOutHorizontally(slide) { -side * it / 4 } + fadeOut(fade)
                },
            ) { shown ->
                when (shown) {
                    VocabularySegment.Words -> Words(settings, onChange, wordImport.failure, bottom)
                    VocabularySegment.Replacements ->
                        Replacements(settings, onChange, snippetImport.failure, bottom)
                    VocabularySegment.Learned ->
                        LearnedCorrections(
                            settings,
                            onChange,
                            chipEnabled,
                            onTurnOnChip,
                            store::editCorrections,
                            bottom,
                        )
                }
            }
        }
    }
}

/** [pick] asks for a file; [failure] is why the last one chosen added nothing. */
private data class FileImport(val failure: String?, val pick: () -> Unit)

/** Gives [onText] what the chosen file says; it throws [IllegalArgumentException] to refuse it. */
@Composable
private fun rememberFileImport(onText: suspend (String) -> Unit): FileImport {
    var failure by rememberSaveable { mutableStateOf<String?>(null) }
    val resolver = LocalContext.current.contentResolver
    val scope = rememberCoroutineScope()
    val launcher =
        rememberLauncherForActivityResult(ActivityResultContracts.OpenDocument()) { uri ->
            if (uri == null) return@rememberLauncherForActivityResult
            scope.launch {
                failure =
                    try {
                        // A cloud provider can take its time, so not on the main thread.
                        val text =
                            withContext(Dispatchers.IO) {
                                resolver.openInputStream(uri)?.use {
                                    it.readBytes().decodeToString()
                                } ?: throw IOException("no stream for $uri")
                            }
                        onText(text)
                        null
                    } catch (_: IOException) {
                        "Could not read the file."
                    } catch (e: IllegalArgumentException) {
                        e.message
                    }
            }
        }
    return FileImport(failure) {
        failure = null
        // Any type, as a CSV or JSON file often comes labelled as something else; the parser
        // decides.
        launcher.launch(arrayOf("*/*"))
    }
}

/** With more entries than this, a list has a search field. */
private const val UNSEARCHED_ENTRIES = 8

/**
 * A segment's [entries] as one card, under the search field, [importFailure] and [summary], with
 * the button that adds to them floating over the end. [bottom] keeps both clear of the tab bar.
 */
@Composable
internal fun <T> EntryList(
    entries: List<T>,
    key: (T) -> String,
    matches: (T, String) -> Boolean,
    importFailure: String?,
    bottom: Dp,
    addLabel: String,
    onAdd: () -> Unit,
    empty: @Composable () -> Unit,
    summary: String? = null,
    row: @Composable LazyItemScope.(T, ListItemShapes) -> Unit,
) {
    var search by rememberSaveable { mutableStateOf("") }
    val shown = remember(entries, search) { entries.filter { matches(it, search.trim()) } }
    val list = rememberLazyListState()
    // The failure shows at the top, which may be scrolled away.
    LaunchedEffect(importFailure) { if (importFailure != null) list.animateScrollToItem(0) }
    Box(Modifier.fillMaxSize()) {
        LazyColumn(
            Modifier.fillMaxSize(),
            list,
            // The button's height and a gap over it, so the last row scrolls clear.
            contentPadding = PaddingValues(bottom = bottom + 72.dp),
            verticalArrangement = Arrangement.spacedBy(RowGap),
        ) {
            if (entries.size > UNSEARCHED_ENTRIES || search.isNotEmpty()) {
                item("search") {
                    SearchField(search, Modifier.padding(horizontal = 16.dp, vertical = 8.dp)) {
                        search = it
                    }
                }
            }
            if (importFailure != null) {
                item("failure") {
                    Column(Modifier.animateItem().padding(bottom = 16.dp)) {
                        RowGroup {
                            SettingRow(
                                "Nothing imported",
                                importFailure,
                                leading = { RowIcon(R.drawable.ic_error, IconTone.Error) },
                            )
                        }
                    }
                }
            }
            if (entries.isEmpty()) item("empty") { empty() }
            else if (shown.isEmpty()) item("no match") { Note("No matches") }
            else if (summary != null) item("summary") { Note(summary, Modifier.animateItem()) }
            itemsIndexed(shown, key = { _, entry -> "entry ${key(entry)}" }) { index, entry ->
                row(entry, ListItemDefaults.segmentedShapes(index, shown.size))
            }
        }
        SmallExtendedFloatingActionButton(
            text = { Text(addLabel) },
            // The button reads out its icon, not its text.
            icon = { Icon(painterResource(R.drawable.ic_add), contentDescription = addLabel) },
            onClick = onAdd,
            modifier = Modifier.align(Alignment.BottomEnd).padding(end = 16.dp, bottom = bottom),
            containerColor = MaterialTheme.colorScheme.primary,
        )
    }
}

/** One entry of a lazy list, which opens it; [shapes] round the ends of the card they make. */
@Composable
internal fun LazyItemScope.EntryRow(
    title: String,
    supporting: String?,
    shapes: ListItemShapes,
    trailing: (@Composable () -> Unit)? = null,
    onClick: () -> Unit,
) {
    SegmentedListItem(
        onClick,
        shapes,
        Modifier.animateItem().padding(horizontal = 16.dp),
        trailingContent = trailing,
        supportingContent =
            supporting?.let { { Text(it, maxLines = 1, overflow = TextOverflow.Ellipsis) } },
        verticalAlignment = Alignment.CenterVertically,
        colors = rowColors(),
    ) {
        Text(title)
    }
}

@Composable
private fun Words(
    settings: SpeecherSettings,
    onChange: (SpeecherSettings) -> Unit,
    importFailure: String?,
    bottom: Dp,
) {
    val provider = settings.transcriptionProvider
    // Both go through the whole list, so not with each recomposition.
    val sent = remember(settings.vocabulary, provider) { keyTerms(settings) }
    val limit = remember(settings.vocabulary, provider) { vocabularyLimit(settings) }
    val profiles = remember(settings.writingProfiles) { profileChoices(settings) }
    // The term open in the editor, empty for a new one. Held by term, as a dictation can update
    // the word's use count while the sheet is open.
    var editing by rememberSaveable { mutableStateOf<String?>(null) }
    // Stored in the desktop's order, the one the speech hints are cut from.
    fun replace(term: String, next: VocabularyWord?) {
        val words = settings.vocabulary.filter { it.term != term } + listOfNotNull(next)
        onChange(settings.copy(vocabulary = normalizedVocabulary(words)))
    }
    EntryList(
        settings.vocabulary,
        key = { it.term },
        matches = { word, text ->
            word.term.contains(text, ignoreCase = true) ||
                word.context.contains(text, ignoreCase = true)
        },
        importFailure,
        bottom,
        "Add term",
        onAdd = { editing = "" },
        empty = {
            EmptyState(
                R.drawable.ic_vocabulary,
                "No vocabulary terms",
                "Add names and words the speech service should spell your way.",
            )
        },
        summary = limit,
    ) { word, shapes ->
        val limitedTo = profiles.filterKeys { it in word.profiles }.values.joinToString(", ")
        EntryRow(
            word.term,
            listOf(limitedTo, word.context).filter(String::isNotEmpty).joinToString(" · ").ifEmpty {
                null
            },
            shapes,
            trailing =
                if (word.keyTerm && provider.takesKeyTerms) ({ KeyTermMark(word.term in sent) })
                else null,
        ) {
            editing = word.term
        }
    }
    editing?.let { term ->
        val word = settings.vocabulary.firstOrNull { it.term == term }
        WordEditor(
            word ?: VocabularyWord(""),
            provider,
            dropped = word?.keyTerm == true && provider.takesKeyTerms && word.term !in sent,
            profiles,
            settings.vocabulary.map { it.term }.filter { it != term },
            onDelete = word?.let { { replace(term, null) } },
            onDismiss = { editing = null },
        ) {
            replace(term, it)
        }
    }
}

/** The desktop's Key term column: a microphone, faint when the speech service won't get it. */
@Composable
private fun KeyTermMark(sent: Boolean) {
    val colors = rowColors()
    Icon(
        painterResource(R.drawable.ic_mic),
        contentDescription =
            if (sent) "Key term: sent to the speech service as a hint."
            else "Key term, but the speech service does not take it, so it is not sent.",
        tint = if (sent) colors.trailingContentColor else colors.disabledTrailingContentColor,
    )
}

/** The desktop's Source, Uses and Last used columns, on one line. */
internal fun usageLine(word: VocabularyWord): String {
    val source =
        when (word.source) {
            "csv" -> "Imported"
            "learned" -> "Learned"
            else -> "Added"
        }
    val lastUsed =
        if (word.lastUsedMs > 0)
            "Last used " +
                DateFormat.getDateTimeInstance(DateFormat.SHORT, DateFormat.SHORT)
                    .format(Date(word.lastUsedMs))
        else "Never used"
    // A narrow sheet wraps at a separator rather than inside the date.
    return "$source · ${count(word.frequency, "use", "uses")} · ${lastUsed.replace(' ', '\u00A0')}"
}

/**
 * A word's term, its context and the profiles it is limited to, in a sheet. Saved once the term is
 * set and, unless it is the word's own term, none of [taken], ignoring case, and a limit names at
 * least one profile. A [dropped] word is a key term [provider] has no room for.
 */
@Composable
private fun WordEditor(
    word: VocabularyWord,
    provider: SpeechProvider,
    dropped: Boolean,
    profiles: Map<WritingProfile, String>,
    taken: List<String>,
    onDelete: (() -> Unit)?,
    onDismiss: () -> Unit,
    onSave: (VocabularyWord) -> Unit,
) {
    var term by rememberSaveable { mutableStateOf(word.term) }
    var context by rememberSaveable { mutableStateOf(word.context) }
    var keyTerm by rememberSaveable { mutableStateOf(word.keyTerm) }
    var limited by rememberSaveable { mutableStateOf(word.profiles.isNotEmpty()) }
    // By id, which survives the activity being recreated.
    var chosenIds by rememberSaveable { mutableStateOf(word.profiles.map { it.id }) }
    val chosen = chosenIds.map(::WritingProfile).toSet()
    val duplicate = term.trim() != word.term && taken.any { sameTerm(it, term.trim()) }
    FormSheet(word.term.ifEmpty { "New term" }, onDismiss, onDelete) { close ->
        OutlinedTextField(
            term,
            { term = it },
            Modifier.fillMaxWidth().padding(horizontal = 16.dp),
            label = { Text("Term") },
            singleLine = true,
            isError = duplicate,
            supportingText = if (duplicate) ({ Text("That word is already listed.") }) else null,
        )
        OutlinedTextField(
            context,
            { context = it },
            Modifier.fillMaxWidth().padding(horizontal = 16.dp),
            label = { Text("Context") },
            placeholder = {
                Text(
                    "What it means and when it applies, such as \"the container platform, " +
                        "when I talk about clusters or deploys\".",
                )
            },
            supportingText = {
                Text("Cleanup reads this to decide when the words you said mean this term.")
            },
            minLines = 2,
            maxLines = 6,
        )
        RowGroup {
            val hint =
                when {
                    dropped && keyTerm ->
                        "The speech service does not take this one, so it is not sent."
                    !provider.takesKeyTerms -> "This speech service takes no key terms."
                    provider == SpeechProvider.Claude ->
                        "Sent to Claude Voice as a hint, so it hears the term."
                    provider == SpeechProvider.Endpoint ->
                        "Sent to the Custom Endpoint in its prompt, so it hears the term."
                    else -> "Sent to ${provider.label} as a hint, so it hears the term."
                }
            SwitchRow("Key term", keyTerm, "$hint Cleanup uses every term either way.") {
                keyTerm = it
            }
        }
        Section("Writing Profiles")
        ConnectedChoice(
            mapOf(false to "Every profile", true to "Only some"),
            limited,
            Modifier.padding(horizontal = 16.dp),
        ) {
            limited = it
        }
        Reveal(limited) {
            RowGroup {
                profiles.forEach { (profile, label) ->
                    ListItem(
                        checked = profile in chosen,
                        onCheckedChange = {
                            chosenIds = if (it) chosenIds + profile.id else chosenIds - profile.id
                        },
                        leadingContent = { Checkbox(profile in chosen, null) },
                        colors = rowColors(),
                    ) {
                        Text(label)
                    }
                }
            }
            Note(
                "Under any other profile, neither cleanup nor the speech service gets this " +
                    "term.",
            )
        }
        if (word.term.isNotEmpty()) Note(remember(word) { usageLine(word) })
        SheetActions(
            term.isNotBlank() && !duplicate && (!limited || chosen.isNotEmpty()),
            { close {} },
            "Save",
        ) {
            // Priority, no longer edited, and the usage counts stay as they were.
            val next =
                word.copy(
                    term = term.trim(),
                    context = context.trim(),
                    profiles = if (limited) chosen else emptySet(),
                    keyTerm = keyTerm,
                )
            close { onSave(next) }
        }
    }
}

/**
 * The words the speech service receives as key terms: those that fit both speech limits, then, for
 * Claude Voice, its header, and for a cloud service, its own limits. A Custom Endpoint takes them
 * all as its prompt, and so does GPT-6.3 Astra; GPT Live Transcribe takes none.
 */
internal fun keyTerms(settings: SpeecherSettings): Set<String> {
    val provider = settings.transcriptionProvider
    if (!provider.takesKeyTerms) return emptySet()
    val terms = speechTerms(settings.vocabulary)
    return when (provider) {
        SpeechProvider.Claude -> claudeVoiceKeyterms(terms)
        is SpeechProvider.Cloud -> cloudVocabularyTerms(provider.service, terms)
        else -> terms
    }.toSet()
}

/**
 * What the list amounts to: how many terms, how many the speech service gets, and how many
 * refinement gets. The desktop's Library.keyTermsText.
 */
internal fun vocabularyLimit(settings: SpeecherSettings): String {
    val terms = settings.vocabulary.size
    val refinement =
        if (terms > MAX_REFINEMENT_TERMS) "the first $MAX_REFINEMENT_TERMS are used for cleanup"
        else "all are used for cleanup"
    if (!settings.transcriptionProvider.takesKeyTerms)
        return if (terms == 1) "1 term, used for cleanup" else "$terms terms, $refinement"
    val sent = keyTerms(settings).size
    if (sent < terms) {
        val keyTerms = if (sent == 1) "1 is a key term" else "$sent are key terms"
        return "${count(terms, "term", "terms")}. $keyTerms, and $refinement."
    }
    return "$terms of $MAX_SPEECH_TERMS key terms"
}

@Composable
internal fun VocabularyPreview(
    settings: SpeecherSettings,
    segment: VocabularySegment,
    chipEnabled: Boolean = true,
) = SpeecherTheme {
    var shown by remember { mutableStateOf(settings) }
    VocabularyHome(shown, { shown = it }, chipEnabled, {}, segment)
}

private val previewStandup = WritingProfile("custom_standup")

@Composable
private fun WordsPreview(vocabulary: List<VocabularyWord>) =
    VocabularyPreview(
        SpeecherSettings(
            transcriptionProvider = SpeechProvider.Claude,
            writingProfiles =
                SpeecherSettings().writingProfiles +
                    (previewStandup to WritingProfileSettings(name = "Standup notes")),
            vocabulary = normalizedVocabulary(vocabulary),
        ),
        VocabularySegment.Words,
    )

private val previewWords =
    listOf(
        VocabularyWord(
            "Kubernetes",
            "The container platform, when I talk about clusters, pods or deploys.",
            setOf(WritingProfile.Work, WritingProfile.AiCoding),
            priority = true,
            frequency = 14,
            lastUsedMs = 1_791_020_460_000,
        ),
        VocabularyWord("Speecher", priority = true),
        VocabularyWord(
            "Lúcia",
            "My sister.",
            setOf(WritingProfile.Personal),
            source = "csv",
            frequency = 3,
            lastUsedMs = 1_790_500_000_000,
        ),
        VocabularyWord(
            "Grafana",
            "",
            setOf(WritingProfile.Work, previewStandup),
            keyTerm = false,
            source = "csv",
        ),
    )

@PreviewLightDark @Composable internal fun SettingsVocabularyPreview() = WordsPreview(previewWords)

/** Enough words for the search field, and more key terms than Claude Voice takes. */
@PreviewLightDark
@Composable
internal fun SettingsVocabularyLongPreview() =
    WordsPreview(previewWords + List(120) { VocabularyWord("Project ${it + 1}") })

@PreviewLightDark
@Composable
internal fun SettingsVocabularyEmptyPreview() = WordsPreview(emptyList())
