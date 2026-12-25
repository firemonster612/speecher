package app.speecher.android.history

import app.speecher.android.dictation.DictationRecord
import app.speecher.protocol.foldCase
import java.time.LocalDateTime

/** What Speecher Keeps of a dictation. A lower level keeps less. */
enum class HistoryKeep {
    Nothing,
    Stats,
    Text,
    TextAndAudio,
}

/** [HistoryKeep] and how long what it keeps stays, with the desktop's defaults. */
data class HistorySettings(
    val keeps: HistoryKeep = HistoryKeep.Text,
    /** Days a dictation's text and audio stay; 0 until deleted. The stats stay after them. */
    val textDays: Int = 90,
    /** Days its audio stays, never longer than its text; -1 as long as the text. */
    val audioDays: Int = 7,
)

enum class HistoryOutcome {
    /** The panel still has the dictation, or had when the process died, until the next start. */
    Running,
    /** It never got its words; its audio waits to be tried again. */
    Unfinished,
    Delivered,
    /** The field turned the words down. */
    Undelivered,
    /** Its words came from trying it again, and went nowhere else. */
    Transcribed,
}

/** One dictation. An entry never holds more than its [kept] allows. */
data class HistoryEntry(
    /** 0 until [History.put] gives it one. No later entry gets the same. */
    val id: Long = 0,
    val outcome: HistoryOutcome,
    /** When it ended, how long the microphone listened, its words, app, profile and services. */
    val stats: DictationRecord,
    val kept: HistoryKeep,
    /** The app's package, kept only with the text. */
    val packageName: String = "",
    /** The text as inserted, or null when it wasn't kept or its days are over. */
    val text: String? = null,
    /** The words as heard; for [edit], the instructions spoken. */
    val rawText: String? = null,
    /** The dictation edited the field's selection. */
    val edit: Boolean = false,
    /** The name of its WAV file; see [HistoryStore.audioFile]. */
    val audio: String? = null,
    /**
     * Why an [HistoryOutcome.Unfinished] one has no words, as a sentence, null when Speecher closed
     * during it; or that the text of another isn't all of what was said.
     */
    val problem: String? = null,
    /** The speech services, by name, that take no recording this long, so none gets it again. */
    val tooLongFor: Set<String> = emptySet(),
)

/** The [limit] newest entries that have words, or wait for them, and match every field set. */
data class HistoryQuery(
    /**
     * Words that must all appear, in any order, as any part of the text, the words as heard or the
     * app's name, ignoring case. A part in double quotes must appear as written.
     */
    val text: String = "",
    /** The app's name, as [History.apps] has it. */
    val app: String? = null,
    /** A Writing Profile's id, as [History.profiles] has it. */
    val profile: String? = null,
    val dates: HistoryDates = HistoryDates(),
    val limit: Int = 50,
)

/** What ended at or after [from], and before [before]; null is open. */
data class HistoryDates(
    val from: LocalDateTime? = null,
    val before: LocalDateTime? = null,
)

/**
 * The parts of a search a match needs, each folded with [foldCase]: a quoted phrase, closed or
 * running to the end, as written, and every other word.
 */
fun historySearchTerms(text: String): List<String> =
    Regex("\"([^\"]*)\"?|(\\S+)")
        .findAll(text)
        .map { foldCase(it.groups[1]?.value ?: it.value) }
        .filter(String::isNotBlank)
        .distinct()
        .toList()
