package app.speecher.android.ui

import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.lazy.LazyColumn
import androidx.compose.foundation.lazy.LazyItemScope
import androidx.compose.foundation.lazy.LazyListScope
import androidx.compose.foundation.lazy.itemsIndexed
import androidx.compose.foundation.lazy.rememberLazyListState
import androidx.compose.material3.Button
import androidx.compose.material3.FilledTonalButton
import androidx.compose.material3.FilledTonalIconButton
import androidx.compose.material3.Icon
import androidx.compose.material3.IconButton
import androidx.compose.material3.ListItemDefaults
import androidx.compose.material3.ListItemShapes
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.SegmentedListItem
import androidx.compose.material3.Snackbar
import androidx.compose.material3.SnackbarDefaults
import androidx.compose.material3.Text
import androidx.compose.material3.TextButton
import androidx.compose.runtime.Composable
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.derivedStateOf
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableIntStateOf
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.saveable.rememberSaveable
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.res.painterResource
import androidx.compose.ui.text.SpanStyle
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.tooling.preview.PreviewLightDark
import androidx.compose.ui.unit.dp
import androidx.lifecycle.compose.collectAsStateWithLifecycle
import app.speecher.android.R
import app.speecher.android.dictation.DictationRecord
import app.speecher.android.history.HistoryEntry
import app.speecher.android.history.HistoryKeep
import app.speecher.android.history.HistoryOutcome
import app.speecher.android.history.HistoryQuery
import app.speecher.android.history.HistorySettings
import app.speecher.android.history.HistoryStore
import app.speecher.android.history.historySearchTerms
import app.speecher.android.settings.SpeecherSettings
import app.speecher.protocol.WritingProfile
import java.io.Serializable
import java.time.LocalDate
import java.time.LocalDateTime

/** What narrows History's list besides its search; null is any. */
internal data class HistoryFilters(
    val app: String? = null,
    val profile: String? = null,
    val time: HistoryWhen = HistoryWhen.AnyTime,
) : Serializable

/** What a screen does with the entries it shows. */
class EntryActions(
    /** The entries being tried again. */
    val trying: Set<Long> = emptySet(),
    /** The name of the speech service that would get one. */
    val speech: String = "",
    val onOpen: (Long) -> Unit = {},
    val onTryAgain: (Long) -> Unit = {},
    val onChooseService: () -> Unit = {},
)

/** How many entries the list starts with; it asks for twice as many each time it nears the end. */
private const val FIRST_PAGE = 50

/** This close to the last entry loaded, the list asks for more. */
private const val PAGE_AHEAD = 20

/** The History tab: every dictation kept, newest first, to search, filter, open and clear. */
@Composable
internal fun HistoryHome(
    history: HistoryStore,
    settings: SpeecherSettings,
    actions: EntryActions,
    onKeepText: () -> Unit,
    onOpenPrivacy: () -> Unit,
    onClear: (ClearRange, Boolean) -> Unit,
    clearFailed: Boolean,
    snackbarHost: @Composable () -> Unit,
) {
    var search by rememberSaveable { mutableStateOf("") }
    var filters by rememberSaveable { mutableStateOf(HistoryFilters()) }
    var limit by rememberSaveable(search, filters) { mutableIntStateOf(FIRST_PAGE) }
    var filtering by rememberSaveable { mutableStateOf(false) }
    var clearing by rememberSaveable { mutableStateOf(false) }
    val query =
        HistoryQuery(
            search,
            filters.app,
            filters.profile,
            filters.time.dates(LocalDate.now()),
            limit,
        )
    // The entries of the last query stay until the next one's are there.
    val entries by
        remember(query) { history.observe(emptyList()) { entries(query) } }
            .collectAsStateWithLifecycle(null)
    val broken by history.broken.collectAsStateWithLifecycle()
    HistoryPage(
        entries,
        search,
        { search = it },
        filters,
        { filters = it },
        settings,
        actions,
        onMore = { shown -> if (shown == limit) limit *= 2 },
        onFilter = { filtering = true },
        onKeepText,
        onOpenPrivacy,
        onClear = { clearing = true },
        clearFailed,
        snackbarHost,
        broken = broken,
    )
    if (filtering) {
        val apps by remember {
            history.observe(emptyList()) { apps() }
        }
            .collectAsStateWithLifecycle(emptyList())
        val profiles by remember {
            history.observe(emptyList()) { profiles() }
        }
            .collectAsStateWithLifecycle(emptyList())
        FilterSheet(filters, apps, profiles, settings, { filtering = false }) { filters = it }
    }
    if (clearing) ClearHistorySheet(history, { clearing = false }, onClear)
}

/** [entries] are null until they are read, when the page says nothing yet. */
@Composable
internal fun HistoryPage(
    entries: List<HistoryEntry>?,
    search: String,
    onSearch: (String) -> Unit,
    filters: HistoryFilters,
    onFilters: (HistoryFilters) -> Unit,
    settings: SpeecherSettings,
    actions: EntryActions,
    /** The list nears the end of the given number of entries. */
    onMore: (Int) -> Unit,
    onFilter: () -> Unit,
    onKeepText: () -> Unit,
    onOpenPrivacy: () -> Unit,
    onClear: () -> Unit,
    clearFailed: Boolean = false,
    snackbarHost: @Composable () -> Unit = {},
    /** The database can't be read. */
    broken: Boolean = false,
    today: LocalDate = LocalDate.now(),
) {
    val narrowed = search.isNotBlank() || filters != HistoryFilters()
    PageFrame(
        "History",
        onBack = null,
        actions = {
            if (narrowed || !entries.isNullOrEmpty()) TextButton(onClear) { Text("Clear…") }
        },
        snackbarHost = snackbarHost,
    ) { padding ->
        // Nothing until the first entries are here, or the list would lose the place it was at.
        if (entries == null) return@PageFrame
        val list = rememberLazyListState()
        val nearEnd by remember {
            derivedStateOf {
                val last = list.layoutInfo.visibleItemsInfo.lastOrNull()?.index ?: 0
                last >= list.layoutInfo.totalItemsCount - PAGE_AHEAD
            }
        }
        LaunchedEffect(nearEnd, entries.size) { if (nearEnd) onMore(entries.size) }
        val words = rememberDateWords()
        val terms = remember(search) { historySearchTerms(search) }
        val days = remember(entries) { entries.groupedByDay() }
        LazyColumn(
            Modifier.fillMaxSize(),
            list,
            padding,
            verticalArrangement = Arrangement.spacedBy(RowGap),
        ) {
            if (clearFailed) item("failure") { ClearFailedCard() }
            if (narrowed || entries.isNotEmpty()) {
                item("search") {
                    SearchBar(search, onSearch, filters != HistoryFilters(), onFilter)
                }
            }
            if (filters != HistoryFilters()) {
                item("filters") {
                    FilterSummary(filters, settings) { onFilters(HistoryFilters()) }
                }
            }
            if (entries.isEmpty()) {
                item("empty") {
                    if (broken)
                        EmptyState(
                            R.drawable.ic_error,
                            "Speecher can't open History",
                            "Your phone may be out of storage. Free some up, then open Speecher " +
                                "again.",
                        )
                    else if (narrowed)
                        Note(
                            if (search.isBlank()) "Nothing matches these filters"
                            else "Nothing matches “${search.trim()}”",
                        )
                    else NoHistory(settings.history, onKeepText, onOpenPrivacy)
                }
            }
            days.forEach { day -> day(day, words, today, terms, settings, actions) }
        }
    }
}

/** Entries that ended on one day, in the order of the list. */
private class HistoryDay(val date: LocalDate, val entries: List<HistoryEntry>)

private fun List<HistoryEntry>.groupedByDay(): List<HistoryDay> = buildList {
    var start = 0
    val all = this@groupedByDay
    for (at in 1..all.size) {
        val date = all[start].stats.finishedAt.toLocalDate()
        if (at < all.size && all[at].stats.finishedAt.toLocalDate() == date) continue
        add(HistoryDay(date, all.subList(start, at)))
        start = at
        if (start == all.size) break
    }
}

private fun LazyListScope.day(
    day: HistoryDay,
    words: DateWords,
    today: LocalDate,
    terms: List<String>,
    settings: SpeecherSettings,
    actions: EntryActions,
) {
    // By its first entry, as a phone that changed its time zone can come back to a day.
    item("day ${day.entries.first().id}", "day") { Section(words.day(day.date, today)) }
    itemsIndexed(day.entries, { _, entry -> entry.id }, { _, _ -> "entry" }) { index, entry ->
        HistoryRow(
            entry,
            entryDetail(entry, words.time(entry.stats.finishedAt), settings),
            terms,
            actions,
            ListItemDefaults.segmentedShapes(index, day.entries.size),
        )
    }
}

@Composable
private fun LazyItemScope.HistoryRow(
    entry: HistoryEntry,
    detail: String,
    terms: List<String>,
    actions: EntryActions,
    shapes: ListItemShapes,
) {
    val unfinished = entry.outcome == HistoryOutcome.Unfinished
    val mark =
        SpanStyle(
            background = MaterialTheme.colorScheme.primaryContainer,
            color = MaterialTheme.colorScheme.onPrimaryContainer,
        )
    SegmentedListItem(
        { actions.onOpen(entry.id) },
        shapes,
        Modifier.animateItem().padding(horizontal = 16.dp),
        supportingContent = {
            if (unfinished) UnfinishedDetail(entry, detail, actions) else Text(detail)
        },
        colors = rowColors(),
    ) {
        if (unfinished) Text(NOT_TRANSCRIBED)
        else
            Text(
                remember(entry.text, terms, mark) { rowText(entry.text.orEmpty(), terms, mark) },
                maxLines = 3,
                overflow = TextOverflow.Ellipsis,
            )
    }
}

internal const val NOT_TRANSCRIBED = "Not transcribed yet"

/**
 * Why an unfinished dictation has no words, its [detail], and Try again, or the way to another
 * speech service while the one chosen takes none this long.
 */
@Composable
internal fun UnfinishedDetail(entry: HistoryEntry, detail: String, actions: EntryActions) {
    val trying = entry.id in actions.trying
    val tooLong = actions.speech in entry.tooLongFor
    Column {
        Text(entry.unfinishedReason, color = MaterialTheme.colorScheme.error)
        Text(detail)
        FilledTonalButton(
            { if (tooLong) actions.onChooseService() else actions.onTryAgain(entry.id) },
            Modifier.padding(top = 8.dp),
            enabled = !trying,
        ) {
            Text(
                when {
                    trying -> "Transcribing…"
                    tooLong -> "Choose a service"
                    else -> "Try again"
                },
            )
        }
    }
}

@Composable
private fun SearchBar(
    search: String,
    onSearch: (String) -> Unit,
    filtered: Boolean,
    onFilter: () -> Unit,
) {
    Row(
        Modifier.padding(start = 16.dp, end = 8.dp, top = 8.dp),
        Arrangement.spacedBy(4.dp),
        Alignment.CenterVertically,
    ) {
        SearchField(search, Modifier.weight(1f), onSearch)
        val icon =
            @Composable {
                Icon(painterResource(R.drawable.ic_filter), contentDescription = "Filter")
            }
        if (filtered) FilledTonalIconButton(onFilter, content = icon)
        else IconButton(onFilter, content = icon)
    }
}

/** What the list is narrowed to, and the way back to all of it. */
@Composable
private fun FilterSummary(
    filters: HistoryFilters,
    settings: SpeecherSettings,
    onClear: () -> Unit,
) {
    Row(
        Modifier.fillMaxWidth().padding(end = 16.dp),
        verticalAlignment = Alignment.CenterVertically,
    ) {
        Note(
            listOfNotNull(
                    filters.app,
                    filters.profile?.let { profileLabel(it, settings) },
                    filters.time.label.takeIf { filters.time != HistoryWhen.AnyTime },
                )
                .joinToString(" · "),
            Modifier.weight(1f),
        )
        TextButton(onClear) { Text("Clear filters") }
    }
}

/** The profile's name, or that it is gone. */
private fun profileLabel(id: String, settings: SpeecherSettings): String =
    profileChoices(settings)[WritingProfile(id)] ?: "Deleted profile"

/** Why there is nothing here: nothing is kept, only stats are, or nothing was said yet. */
@Composable
private fun NoHistory(
    history: HistorySettings,
    onKeepText: () -> Unit,
    onOpenPrivacy: () -> Unit,
) {
    Column(horizontalAlignment = Alignment.CenterHorizontally) {
        when (history.keeps) {
            HistoryKeep.Nothing ->
                EmptyState(
                    R.drawable.ic_history,
                    "History is off",
                    "Speecher keeps nothing about your dictations.",
                )
            HistoryKeep.Stats ->
                EmptyState(
                    R.drawable.ic_history,
                    "Speecher keeps stats, not words",
                    "Insights counts your dictations. Keep their text to find and copy them here.",
                )
            else ->
                EmptyState(
                    R.drawable.ic_history,
                    "Nothing here yet",
                    "What you dictate shows here.",
                )
        }
        if (history.keeps < HistoryKeep.Text) {
            Row(Modifier.fillMaxWidth(), Arrangement.spacedBy(8.dp, Alignment.CenterHorizontally)) {
                TextButton(onOpenPrivacy) { Text("Privacy and data") }
                Button(onKeepText) { Text("Keep text") }
            }
        }
    }
}

/** The app, the profile and the time the list is narrowed to, each any until chosen. */
@Composable
internal fun FilterSheet(
    filters: HistoryFilters,
    apps: List<String>,
    profiles: List<String>,
    settings: SpeecherSettings,
    onClosed: () -> Unit,
    onApply: (HistoryFilters) -> Unit,
) {
    var draft by rememberSaveable { mutableStateOf(filters) }
    FormSheet("Filter", onClosed) { close ->
        RowGroup {
            DropdownRow(
                "App",
                mapOf<String?, String>(null to "Any app") + apps.associateWith { it },
                draft.app,
                selectedLabel = draft.app ?: "Any app",
            ) {
                draft = draft.copy(app = it)
            }
            DropdownRow(
                "Writing Profile",
                mapOf<String?, String>(null to "Any profile") +
                    profiles.associateWith { profileLabel(it, settings) },
                draft.profile,
                selectedLabel = draft.profile?.let { profileLabel(it, settings) } ?: "Any profile",
            ) {
                draft = draft.copy(profile = it)
            }
            DropdownRow("When", HistoryWhen.entries.associateWith { it.label }, draft.time) {
                draft = draft.copy(time = it)
            }
        }
        SheetActions(true, { close {} }, "Apply") { close { onApply(draft) } }
    }
}

internal val previewTranscripts =
    listOf(
        previewEntry(
            1,
            "Can we move the design review to Thursday afternoon? I'd like Priya to walk us " +
                "through the new onboarding flow before we lock it, and I still owe her the notes " +
                "from the last one, so an extra day helps both of us.",
            "Slack",
            LocalDateTime.of(2026, 10, 5, 14, 2),
            "work",
            raw =
                "um can we move the design review to thursday afternoon i'd like priya to walk us " +
                    "through the new onboarding flow",
        ),
        previewEntry(
                2,
                "",
                "Messages",
                LocalDateTime.of(2026, 10, 5, 11, 40),
                "personal",
                audioMillis = 72_000,
            )
            .copy(
                outcome = HistoryOutcome.Unfinished,
                text = null,
                rawText = null,
                problem = "ChatGPT hit a usage limit. Try again later.",
                audio = "2.wav",
                kept = HistoryKeep.TextAndAudio,
            ),
        previewEntry(
            3,
            "Running ten minutes late, start without me.",
            "Messages",
            LocalDateTime.of(2026, 10, 5, 9, 12),
            "personal",
        ),
        previewEntry(
                4,
                "Thanks for sending this over. The numbers look right to me.",
                "Gmail",
                LocalDateTime.of(2026, 10, 4, 18, 40),
                "email",
            )
            .copy(outcome = HistoryOutcome.Undelivered),
        previewEntry(
            5,
            "Milk, eggs, the good bread, and something for Sunday.",
            "Keep Notes",
            LocalDateTime.of(2026, 9, 25, 8, 30),
            "other",
        ),
    )

internal fun previewEntry(
    id: Long,
    text: String,
    app: String,
    at: LocalDateTime,
    profile: String,
    raw: String = text,
    audioMillis: Long = 14_000,
) =
    HistoryEntry(
        id,
        HistoryOutcome.Delivered,
        DictationRecord(at, audioMillis, text.split(' ').size, app, profile),
        HistoryKeep.Text,
        text = text,
        rawText = raw,
    )

@Composable
private fun HistoryPreview(
    entries: List<HistoryEntry> = previewTranscripts,
    keeps: HistoryKeep = HistoryKeep.Text,
    search: String = "",
    filters: HistoryFilters = HistoryFilters(),
    trying: Set<Long> = emptySet(),
    clearFailed: Boolean = false,
    snackbarHost: @Composable () -> Unit = {},
    broken: Boolean = false,
) = SpeecherTheme {
    HistoryPage(
        entries,
        search,
        {},
        filters,
        {},
        SpeecherSettings(history = HistorySettings(keeps)),
        EntryActions(trying),
        {},
        {},
        {},
        {},
        {},
        clearFailed,
        snackbarHost,
        broken,
        previewToday,
    )
}

@PreviewLightDark @Composable internal fun HistoryListPreview() = HistoryPreview()

/** An entry was deleted. */
@PreviewLightDark
@Composable
internal fun HistoryDeletedPreview() =
    HistoryPreview(
        previewTranscripts.drop(1),
        snackbarHost = {
            val undo =
                @Composable {
                    TextButton({}) { Text("Undo", color = SnackbarDefaults.actionColor) }
                }
            Snackbar(Modifier.padding(12.dp), action = undo) {
                Text("Deleted")
            }
        },
    )

@PreviewLightDark
@Composable
internal fun HistoryTryingPreview() = HistoryPreview(trying = setOf(2), clearFailed = true)

@PreviewLightDark
@Composable
internal fun HistorySearchPreview() =
    HistoryPreview(
        listOf(previewTranscripts.first()),
        search = "notes \"extra day\"",
        filters = HistoryFilters("Slack", "work", HistoryWhen.Last7Days),
    )

@PreviewLightDark
@Composable
internal fun HistoryNoMatchPreview() = HistoryPreview(emptyList(), search = "403 retry")

@PreviewLightDark
@Composable
internal fun HistoryBrokenPreview() = HistoryPreview(emptyList(), broken = true)

@PreviewLightDark @Composable internal fun HistoryEmptyPreview() = HistoryPreview(emptyList())

@PreviewLightDark
@Composable
internal fun HistoryStatsOnlyPreview() = HistoryPreview(emptyList(), HistoryKeep.Stats)

@PreviewLightDark
@Composable
internal fun HistoryOffPreview() = HistoryPreview(emptyList(), HistoryKeep.Nothing)

@PreviewLightDark
@Composable
internal fun HistoryFilterPreview() = SpeecherTheme {
    FilterSheet(
        HistoryFilters(app = "Slack"),
        listOf("Slack", "Messages"),
        listOf("work", "personal"),
        SpeecherSettings(),
        {},
        {},
    )
}
