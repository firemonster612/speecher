package app.speecher.android.ui

import android.content.Context
import android.text.format.DateFormat
import androidx.compose.runtime.Composable
import androidx.compose.runtime.remember
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.text.AnnotatedString
import androidx.compose.ui.text.SpanStyle
import androidx.compose.ui.text.buildAnnotatedString
import app.speecher.android.history.HistoryDates
import app.speecher.android.history.HistoryEntry
import app.speecher.android.history.HistoryKeep
import app.speecher.android.history.HistoryOutcome
import app.speecher.android.history.HistorySettings
import app.speecher.android.settings.SpeecherSettings
import app.speecher.protocol.WritingProfile
import java.text.NumberFormat
import java.time.LocalDate
import java.time.LocalDateTime
import java.time.format.DateTimeFormatter
import java.time.format.TextStyle
import java.time.temporal.ChronoUnit
import java.util.Locale

// The lines History, Home and Privacy build from what History holds, the desktop's HistoryWords.js.

/** The time of day and the date as the phone shows them. */
internal class DateWords(
    private val time: DateTimeFormatter,
    private val date: DateTimeFormatter,
    private val dateAndYear: DateTimeFormatter,
) {
    fun time(at: LocalDateTime): String = at.format(time)

    /** "Today", "Yesterday", a weekday within the week, then a date. */
    fun day(day: LocalDate, today: LocalDate): String =
        when (ChronoUnit.DAYS.between(day, today)) {
            0L -> "Today"
            1L -> "Yesterday"
            in 2L..6L -> day.dayOfWeek.getDisplayName(TextStyle.FULL, Locale.getDefault())
            else -> day.format(if (day.year == today.year) date else dateAndYear)
        }
}

@Composable
internal fun rememberDateWords(): DateWords {
    val context = LocalContext.current
    return remember(context) { dateWords(context) }
}

internal fun dateWords(context: Context): DateWords {
    val locale = Locale.getDefault()
    fun pattern(skeleton: String) =
        DateTimeFormatter.ofPattern(DateFormat.getBestDateTimePattern(locale, skeleton), locale)
    return DateWords(
        pattern(if (DateFormat.is24HourFormat(context)) "Hm" else "hm"),
        pattern("MMMMd"),
        pattern("yMMMMd"),
    )
}

/** "6 s", "1 min 20 s", "28 min", "1 h 4 min". */
internal fun durationText(millis: Long): String {
    val seconds = (millis + 500) / 1000
    val minutes = seconds / 60
    return when {
        seconds < 60 -> "$seconds s"
        minutes < 10 -> "$minutes min" + if (seconds % 60 > 0) " ${seconds % 60} s" else ""
        minutes < 60 -> "$minutes min"
        else -> "${minutes / 60} h" + if (minutes % 60 > 0) " ${minutes % 60} min" else ""
    }
}

internal fun wordCount(words: Int): String =
    "${NumberFormat.getIntegerInstance().format(words)} ${if (words == 1) "word" else "words"}"

/**
 * What kept an entry from its field, the [app] it went into unless that is null, when, how long it
 * was and its profile. It wraps between those rather than inside one.
 */
internal fun entryDetail(
    entry: HistoryEntry,
    time: String,
    settings: SpeecherSettings,
    app: String? = entry.stats.app,
): String =
    listOfNotNull(
            "Not delivered".takeIf { entry.outcome == HistoryOutcome.Undelivered },
            "Edit to a selection".takeIf { entry.edit },
            app,
            time,
            durationText(entry.stats.audioMillis).takeIf { entry.stats.audioMillis > 0 },
            profileName(entry, settings),
        )
        .joinToString(" · ") { it.replace(' ', '\u00A0') }

/** The entry's Writing Profile by name, which it keeps for one since deleted. */
private fun profileName(entry: HistoryEntry, settings: SpeecherSettings): String? =
    profileChoices(settings)[WritingProfile(entry.stats.profile)]
        ?: entry.stats.profileName.ifEmpty { null }

/** Why an entry has no words yet. */
internal val HistoryEntry.unfinishedReason: String
    get() = problem ?: "Speecher closed before it was finished."

/** The days text is kept, as the page lists them: the desktop's, and one set elsewhere. */
internal fun dayChoices(days: Map<Int, String>, chosen: Int): Map<Int, String> =
    if (chosen in days) days else days + (chosen to "$chosen days")

private fun HistorySettings.keptFor(): String =
    if (textDays > 0) "for ${count(textDays, "day", "days")}" else "until you delete it"

/** What History keeps now, for the row that opens the Privacy page. */
internal fun keepsSummary(history: HistorySettings): String =
    when (history.keeps) {
        HistoryKeep.Nothing -> "Keeps nothing you dictate"
        HistoryKeep.Stats -> "Keeps stats, not your words"
        HistoryKeep.Text -> "Keeps your text ${history.keptFor()}"
        HistoryKeep.TextAndAudio -> "Keeps your text ${history.keptFor()}, with its audio"
    }

/** Setup's line on what History keeps, before the first dictation. */
internal fun firstRunKeeps(history: HistorySettings): String =
    when (history.keeps) {
        HistoryKeep.Nothing -> "Speecher keeps nothing about what you dictate."
        HistoryKeep.Stats ->
            "Speecher counts your dictations for Insights, and never keeps your words."
        else ->
            "Speecher keeps what you dictate on this phone ${history.keptFor()}" +
                (if (history.keeps == HistoryKeep.TextAndAudio) ", with its audio" else "") +
                ", so you can find it in History."
    }

/** The spans of time a clear can take, the desktop's. */
internal enum class ClearRange(val label: String, val from: String) {
    Hour("Last hour", " from the last hour"),
    Today("Today", " from today"),
    Week("Last 7 days", " from the last 7 days"),
    All("All dictations", "");

    fun dates(now: LocalDateTime): HistoryDates {
        val today = now.toLocalDate().atStartOfDay()
        return when (this) {
            Hour -> HistoryDates(now.minusHours(1))
            Today -> HistoryDates(today)
            Week -> HistoryDates(today.minusDays(6))
            All -> HistoryDates()
        }
    }
}

/** "Delete the text and audio of 23 dictations from today?" */
internal fun clearQuestion(count: Int, range: ClearRange, withStats: Boolean): String {
    if (count == 0) return "Nothing to clear"
    val dictations =
        "${NumberFormat.getIntegerInstance().format(count)} " +
            if (count == 1) "dictation" else "dictations"
    val what = if (withStats) "text, audio and stats" else "text and audio"
    return "Delete the $what of $dictations${range.from}?"
}

/** When the listed dictations ended, the desktop's choices. */
internal enum class HistoryWhen(val label: String) {
    AnyTime("Any time"),
    Today("Today"),
    Yesterday("Yesterday"),
    Last7Days("Last 7 days"),
    Last30Days("Last 30 days"),
    ThisYear("This year");

    fun dates(today: LocalDate): HistoryDates {
        val start = today.atStartOfDay()
        return when (this) {
            AnyTime -> HistoryDates()
            Today -> HistoryDates(start)
            Yesterday -> HistoryDates(start.minusDays(1), start)
            Last7Days -> HistoryDates(start.minusDays(6))
            Last30Days -> HistoryDates(start.minusDays(29))
            ThisYear -> HistoryDates(start.withDayOfYear(1))
        }
    }
}

/** A row shows three lines, so this much of a text is more than it can. */
private const val ROW_CHARACTERS = 400

/** How far into a text its first match may be and still show in a row's three lines. */
private const val MATCH_IN_VIEW = 80

/**
 * The start of [text] for a row, or, where the first of [terms] to match comes later than the row
 * shows, the text around it, with every match in [mark].
 */
internal fun rowText(text: String, terms: List<String>, mark: SpanStyle): AnnotatedString {
    val first =
        terms.map { text.indexOf(it, ignoreCase = true) }.filter { it >= 0 }.minOrNull() ?: 0
    // From the start of a word, so the cut reads as one.
    val from =
        if (first <= MATCH_IN_VIEW) 0
        else text.lastIndexOf(' ', first - MATCH_IN_VIEW / 4).coerceAtLeast(0)
    val shown =
        (if (from > 0) "…" + text.substring(from).trimStart() else text).take(ROW_CHARACTERS)
    return buildAnnotatedString {
        append(shown)
        terms.forEach { term ->
            var at = shown.indexOf(term, ignoreCase = true)
            while (at >= 0) {
                addStyle(mark, at, at + term.length)
                at = shown.indexOf(term, at + term.length, ignoreCase = true)
            }
        }
    }
}
