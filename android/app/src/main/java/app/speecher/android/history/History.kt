package app.speecher.android.history

import android.content.ContentValues
import android.content.Context
import android.database.Cursor
import android.database.sqlite.SQLiteDatabase
import android.database.sqlite.SQLiteOpenHelper
import androidx.core.content.contentValuesOf
import app.speecher.android.dictation.DictationRecord
import app.speecher.android.dictation.mendRecording
import app.speecher.android.dictation.readInsightsLog
import app.speecher.protocol.foldCase
import java.io.File
import java.time.Instant
import java.time.LocalDateTime
import java.time.ZoneId
import java.time.format.DateTimeFormatter
import java.time.temporal.ChronoUnit

/**
 * The dictations Speecher keeps, in one SQLite file, with their audio in [audioFolder]. Every call
 * blocks, so only [HistoryStore] makes one and runs them all on its thread; [onChange] hears of
 * each change.
 *
 * Search scans a folded copy of each entry's words. The platform's SQLite has no trigram index
 * before Android 14, and a scan of 10,000 entries needs none.
 */
class History
internal constructor(
    context: Context,
    private val audioFolder: File,
    private val insightsLog: File,
    private val onChange: () -> Unit,
) {
    private val helper =
        object : SQLiteOpenHelper(context, "history.sqlite3", null, 1) {
            override fun onConfigure(db: SQLiteDatabase) {
                // One thread writes and reads, so a second connection would only keep what was
                // deleted in its log.
                db.disableWriteAheadLogging()
                // Deleted text is overwritten in the file, not left in free pages.
                db.rawQuery("PRAGMA secure_delete = ON", null).use(Cursor::moveToFirst)
            }

            /**
             * Brings in the insights log History replaces with the first table, in the one
             * transaction, so a crash can neither lose a dictation nor count it twice.
             */
            override fun onCreate(db: SQLiteDatabase) {
                db.execSQL(
                    """CREATE TABLE entries (
                        id INTEGER PRIMARY KEY AUTOINCREMENT,
                        outcome TEXT NOT NULL,
                        finished_at TEXT NOT NULL,
                        audio_ms INTEGER NOT NULL,
                        words INTEGER NOT NULL,
                        app TEXT NOT NULL,
                        profile TEXT NOT NULL,
                        profile_name TEXT NOT NULL,
                        speech TEXT NOT NULL,
                        refinement TEXT NOT NULL,
                        kept TEXT NOT NULL,
                        edit INTEGER NOT NULL,
                        deleted INTEGER NOT NULL DEFAULT 0,
                        package TEXT NOT NULL,
                        audio TEXT,
                        problem TEXT,
                        too_long_for TEXT NOT NULL,
                        text TEXT,
                        raw_text TEXT,
                        search TEXT)""",
                )
                readInsightsLog(insightsLog)
                    .sortedBy { it.finishedAt }
                    .forEach { db.insertOrThrow("entries", null, values(imported(it))) }
            }

            override fun onUpgrade(db: SQLiteDatabase, oldVersion: Int, newVersion: Int) = Unit
        }

    private val db: SQLiteDatabase = helper.writableDatabase

    init {
        insightsLog.delete()
        // A full disk refuses these, and leaves what is there to be read all the same.
        attempt { remove("deleted = 1") }
        attempt { recover() }
    }

    /**
     * Adds [entry], or puts it in place of the one with its id, without what its
     * [kept][HistoryEntry.kept] doesn't allow. Audio the entry no longer has is deleted. Returns
     * its id.
     */
    fun put(entry: HistoryEntry): Long {
        val before = audioOf(entry.id)
        val values = values(entry)
        val id =
            if (db.update("entries", values, "id = ?", arrayOf("${entry.id}")) > 0) entry.id
            else db.insertOrThrow("entries", null, values)
        if (before != null && before != values.getAsString("audio")) deleteAudio(before)
        onChange()
        return id
    }

    fun entry(id: Long): HistoryEntry? =
        db.rawQuery("SELECT $COLUMNS FROM entries WHERE id = ? AND deleted = 0", arrayOf("$id"))
            .use { if (it.moveToFirst()) entry(it) else null }

    /** Newest first. */
    fun entries(query: HistoryQuery): List<HistoryEntry> {
        val where = Where(LISTED)
        historySearchTerms(query.text).forEach { where.add("instr(search, ?) > 0", it) }
        query.app?.let { where.add("app = ?", it) }
        query.profile?.let { where.add("profile = ?", it) }
        where.add(query.dates)
        return db.rawQuery(
                "SELECT $COLUMNS FROM entries WHERE ${where.sql} ORDER BY id DESC LIMIT ${query.limit}",
                where.values,
            )
            .all(::entry)
    }

    /** The names of the apps among the listed entries, most used first. */
    fun apps(): List<String> = mostUsed("app")

    /** The ids of the Writing Profiles among the listed entries, most used first. */
    fun profiles(): List<String> = mostUsed("profile")

    private fun mostUsed(column: String): List<String> =
        db.rawQuery(
                "SELECT $column FROM entries WHERE $LISTED GROUP BY $column " +
                    "ORDER BY count(*) DESC, $column",
                null,
            )
            .all { it.getString(0) }

    /** The stats of every dictation that was delivered, oldest first, for Insights. */
    fun records(): List<DictationRecord> =
        db.rawQuery(
                "SELECT $STATS FROM entries WHERE deleted = 0 AND outcome = 'Delivered' ORDER BY id",
                null,
            )
            .all(::record)

    /** Hides an entry until [restore], or until [remove] or the next start deletes it. */
    fun delete(id: Long) = setDeleted(id, true)

    fun restore(id: Long) = setDeleted(id, false)

    private fun setDeleted(id: Long, deleted: Boolean) {
        db.update("entries", contentValuesOf("deleted" to deleted), "id = ?", arrayOf("$id"))
        onChange()
    }

    /** Deletes entry [id] and its audio for good, at once. */
    fun remove(id: Long) = remove("id = ?", arrayOf("$id"))

    /** How many dictations [clear] with the same [dates] and [withStats] would touch. */
    fun count(dates: HistoryDates, withStats: Boolean): Int {
        val where = Where("deleted = 0 AND outcome <> 'Running'").apply { add(dates) }
        if (!withStats) where.add("kept IN ('Text', 'TextAndAudio')")
        return db.rawQuery("SELECT count(*) FROM entries WHERE ${where.sql}", where.values).use {
            it.moveToFirst()
            it.getInt(0)
        }
    }

    /**
     * Deletes the text and audio of the dictations that ended on [dates], and [withStats] the
     * entries themselves, which Insights then no longer counts. One without words goes whole.
     */
    fun clear(dates: HistoryDates, withStats: Boolean) {
        val ended = Where("outcome <> 'Running'").apply { add(dates) }
        if (!withStats) strip(ended.sql, ended.values)
        remove(
            if (withStats) ended.sql else "${ended.sql} AND outcome = 'Unfinished'",
            ended.values,
        )
        db.execSQL("VACUUM")
        onChange()
    }

    /**
     * Applies [settings]' retention as of [now]. A dictation without words goes after
     * [UNFINISHED_DAYS], a fixed time, because the settings are about those that worked.
     */
    fun prune(settings: HistorySettings, now: LocalDateTime = LocalDateTime.now()) {
        fun before(days: Int) = arrayOf(time(now.minusDays(days.toLong())))
        remove("outcome = 'Unfinished' AND finished_at < ?", before(UNFINISHED_DAYS))
        val worded = "outcome NOT IN ('Running', 'Unfinished') AND finished_at < ?"
        if (settings.textDays > 0) strip(worded, before(settings.textDays))
        if (settings.audioDays > 0) {
            val expired = "$worded AND audio IS NOT NULL"
            val files = audioWhere(expired, before(settings.audioDays))
            db.update(
                "entries",
                contentValuesOf("audio" to null, "kept" to HistoryKeep.Text.name),
                expired,
                before(settings.audioDays),
            )
            files.forEach(::deleteAudio)
            if (files.isNotEmpty()) onChange()
        }
        adoptRecordings(now)
    }

    /** Lists what the panel of a dead process still had. */
    private fun recover() =
        db.rawQuery("SELECT id FROM entries WHERE outcome = 'Running'", null)
            .all { it.getLong(0) }
            .forEach(::letGo)

    /**
     * Takes entry [id] over from its panel, if that still had it: with the words the field turned
     * down, waiting for its words, as long as its audio is, or, having neither, not at all.
     */
    fun letGo(id: Long) {
        val entry = entry(id)?.takeIf { it.outcome == HistoryOutcome.Running } ?: return
        if (entry.text != null) {
            put(entry.copy(outcome = HistoryOutcome.Undelivered))
            return
        }
        val millis = entry.audio?.let { mendRecording(File(audioFolder, it)) } ?: 0
        if (millis == 0L) remove(id) else put(waiting(entry, millis))
    }

    /** [entry] with [millis] of audio to try again, which ended that long after it began. */
    private fun waiting(entry: HistoryEntry, millis: Long): HistoryEntry {
        val stats = entry.stats
        val ended =
            if (stats.audioMillis > 0) stats.finishedAt
            else stats.finishedAt.plus(millis, ChronoUnit.MILLIS)
        return entry.copy(
            outcome = HistoryOutcome.Unfinished,
            stats = stats.copy(finishedAt = ended, audioMillis = millis),
        )
    }

    /**
     * Lists the recordings in the folder that no entry has, since the database refused theirs. One
     * changed in the last minutes may be of a dictation under way, and one older than
     * [UNFINISHED_DAYS] has had its time.
     */
    private fun adoptRecordings(now: LocalDateTime) {
        val known = audioWhere("1", emptyArray()).toSet()
        audioFolder
            .listFiles { it.name !in known }
            ?.forEach { file ->
                val at =
                    LocalDateTime.ofInstant(
                        Instant.ofEpochMilli(file.lastModified()),
                        ZoneId.systemDefault(),
                    )
                if (at > now.minusMinutes(ADOPT_MINUTES)) return@forEach
                val millis =
                    if (at < now.minusDays(UNFINISHED_DAYS.toLong())) 0 else mendRecording(file)
                if (millis == 0L) file.delete()
                else
                    put(
                        HistoryEntry(
                            outcome = HistoryOutcome.Unfinished,
                            stats = DictationRecord(at, millis, 0, "Unknown app", ""),
                            kept = HistoryKeep.TextAndAudio,
                            audio = file.name,
                        ),
                    )
            }
    }

    private fun remove(condition: String, values: Array<String> = emptyArray()) {
        val files = audioWhere(condition, values)
        if (db.delete("entries", condition, values) > 0) onChange()
        files.forEach(::deleteAudio)
    }

    /** Leaves the entries [condition] finds with only their stats. */
    private fun strip(condition: String, values: Array<String>) {
        val worded = "$condition AND outcome <> 'Unfinished' AND kept IN ('Text', 'TextAndAudio')"
        val files = audioWhere(worded, values)
        val stripped =
            db.update(
                "entries",
                contentValuesOf(
                    "text" to null,
                    "raw_text" to null,
                    "search" to null,
                    "package" to "",
                    "audio" to null,
                    "kept" to HistoryKeep.Stats.name,
                ),
                worded,
                values,
            )
        files.forEach(::deleteAudio)
        if (stripped > 0) onChange()
    }

    private fun audioOf(id: Long): String? = audioWhere("id = ?", arrayOf("$id")).firstOrNull()

    private fun audioWhere(condition: String, values: Array<String>): List<String> =
        db.rawQuery("SELECT audio FROM entries WHERE audio IS NOT NULL AND $condition", values)
            .all { it.getString(0) }

    private fun deleteAudio(name: String) = File(audioFolder, name).delete()

    internal fun close() = helper.close()
}

/** How long a dictation without words waits to be tried again. */
const val UNFINISHED_DAYS = 7

/** How long since a recording changed before its dictation is over for sure. */
private const val ADOPT_MINUTES = 10L

/** What the list shows: entries with words, and those still without them. */
private const val LISTED =
    "deleted = 0 AND outcome <> 'Running' AND (text IS NOT NULL OR outcome = 'Unfinished')"

private const val STATS =
    "finished_at, audio_ms, words, app, profile, profile_name, speech, refinement"
private const val COLUMNS =
    "$STATS, id, outcome, kept, package, text, raw_text, edit, audio, problem, too_long_for"

private class Where(condition: String) {
    private val conditions = mutableListOf(condition)
    private val bound = mutableListOf<String>()
    val sql: String
        get() = conditions.joinToString(" AND ")

    val values: Array<String>
        get() = bound.toTypedArray()

    fun add(condition: String, vararg values: String) {
        conditions += condition
        bound += values
    }

    fun add(dates: HistoryDates) {
        dates.from?.let { add("finished_at >= ?", time(it)) }
        dates.before?.let { add("finished_at < ?", time(it)) }
    }
}

/**
 * The local time where the dictation was made, as the insights log had it. As text it sorts in the
 * order of time.
 */
private fun time(at: LocalDateTime): String =
    at.truncatedTo(ChronoUnit.SECONDS).format(DateTimeFormatter.ISO_LOCAL_DATE_TIME)

private fun values(entry: HistoryEntry): ContentValues {
    val hasText = entry.kept >= HistoryKeep.Text
    val text = entry.text.takeIf { hasText }
    val rawText = entry.rawText.takeIf { hasText }
    return contentValuesOf(
        "outcome" to entry.outcome.name,
        "finished_at" to time(entry.stats.finishedAt),
        "audio_ms" to entry.stats.audioMillis,
        "words" to entry.stats.words,
        "app" to entry.stats.app,
        "profile" to entry.stats.profile,
        "profile_name" to entry.stats.profileName,
        "speech" to entry.stats.speechProviders.joinToString(","),
        "refinement" to entry.stats.refinementProviders.joinToString(","),
        "kept" to entry.kept.name,
        "package" to if (hasText) entry.packageName else "",
        "text" to text,
        "raw_text" to rawText,
        "edit" to entry.edit,
        "audio" to entry.audio.takeIf { entry.kept == HistoryKeep.TextAndAudio },
        "problem" to entry.problem,
        "too_long_for" to entry.tooLongFor.joinToString(","),
        "search" to
            if (hasText)
                foldCase(
                    listOfNotNull(text, rawText, entry.stats.app).distinct().joinToString("\n"),
                )
            else null,
    )
}

private fun <T> Cursor.all(read: (Cursor) -> T): List<T> = use {
    buildList { while (moveToNext()) add(read(this@all)) }
}

private fun entry(row: Cursor) =
    HistoryEntry(
        stats = record(row),
        id = row.getLong(8),
        outcome = HistoryOutcome.valueOf(row.getString(9)),
        kept = HistoryKeep.valueOf(row.getString(10)),
        packageName = row.getString(11),
        text = row.getString(12),
        rawText = row.getString(13),
        edit = row.getInt(14) != 0,
        audio = row.getString(15),
        problem = row.getString(16),
        tooLongFor = names(row.getString(17)).toSet(),
    )

private fun names(joined: String): List<String> = joined.split(',').filter(String::isNotEmpty)

private fun record(row: Cursor) =
    DictationRecord(
        LocalDateTime.parse(row.getString(0)),
        row.getLong(1),
        row.getInt(2),
        row.getString(3),
        row.getString(4),
        row.getString(5),
        names(row.getString(6)),
        names(row.getString(7)),
    )

private fun imported(record: DictationRecord) =
    HistoryEntry(outcome = HistoryOutcome.Delivered, stats = record, kept = HistoryKeep.Stats)
