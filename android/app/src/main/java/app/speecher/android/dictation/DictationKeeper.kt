package app.speecher.android.dictation

import app.speecher.android.history.HistoryEntry
import app.speecher.android.history.HistoryKeep
import app.speecher.android.history.HistoryOutcome
import app.speecher.android.history.HistoryStore
import app.speecher.android.settings.SpeecherSettings
import java.time.LocalDateTime
import java.time.temporal.ChronoUnit

/**
 * Keeps one dictation's entry in [store]: unfinished, with its audio, from the first sound until
 * its words are out, then what [keeps] says as they go, as far as [secrecy] allows: a dictation a
 * password field had a part in leaves its stats at most.
 */
class DictationKeeper(
    private val store: HistoryStore,
    private val settings: SpeecherSettings,
    private val target: () -> TargetApp?,
    private val secrecy: FieldSecrecy,
    /** What Speecher Keeps now: lowering it mid-dictation applies to this one. */
    private val keeps: () -> HistoryKeep,
) {
    /** Used only on the store's thread. */
    private var id = 0L
    @Volatile private var recording: Recording? = null
    /** The recording's file name, while there is one. */
    @Volatile private var audio: String? = null
    /** The keyboard lets go of its field before the dictation ends. */
    @Volatile private var lastTarget: TargetApp? = null

    /** The dictation's recording. */
    fun record(): Recording {
        val name = store.newAudioName()
        return Recording(store.audioFile(name), secrecy) { event ->
                when (event) {
                    RecordingEvent.Started -> {
                        audio = name
                        put(unfinished(HistoryOutcome.Running, 0, null))
                    }
                    is RecordingEvent.Saved ->
                        put(
                            unfinished(HistoryOutcome.Unfinished, event.audioMillis, event.problem)
                                .copy(tooLongFor = setOfNotNull(event.tooLongFor)),
                        )
                    RecordingEvent.Dropped -> {
                        audio = null
                        store.post { remove(id) }
                    }
                }
            }
            .also { recording = it }
    }

    /** The words went in, unless there were none. */
    fun delivered(inserted: Inserted) {
        if (inserted.text.isBlank()) return
        val words = words(inserted, HistoryOutcome.Delivered)
        if (inserted.wordsMissing) {
            recording?.save("Only part of it was transcribed.")
            // An entry of its own, beside the one that waits.
            if (words.kept != HistoryKeep.Nothing) store.post { put(words.copy(audio = null)) }
        } else put(words)
        store.applyRetention()
    }

    /** The field turned the words down. History takes them, unless it may not: then false. */
    fun refused(inserted: Inserted): Boolean {
        val words = words(inserted, HistoryOutcome.Undelivered)
        val takes = words.kept >= HistoryKeep.Text && !inserted.wordsMissing
        if (takes) put(words)
        return takes
    }

    private fun put(entry: HistoryEntry) = store.post {
        if (entry.kept == HistoryKeep.Nothing) remove(id) else id = put(entry.copy(id = id))
    }

    private fun currentTarget() = target()?.also { lastTarget = it } ?: lastTarget

    private fun unfinished(outcome: HistoryOutcome, audioMillis: Long, problem: String?) =
        currentTarget().let {
            HistoryEntry(
                outcome = outcome,
                stats = dictationRecord(settings, it).copy(audioMillis = audioMillis),
                kept = HistoryKeep.TextAndAudio,
                packageName = it?.packageName.orEmpty(),
                audio = audio,
                problem = problem,
            )
        }

    private fun words(inserted: Inserted, outcome: HistoryOutcome): HistoryEntry {
        val target = currentTarget()
        return HistoryEntry(
            outcome = outcome,
            stats =
                dictationRecord(settings, target)
                    .copy(
                        audioMillis = inserted.audioMillis,
                        words = countWords(inserted.dictated),
                        speechProviders = listOf(inserted.speech.name),
                        refinementProviders = inserted.cleanups.map { it.name },
                    ),
            kept = if (secrecy.mayKeep) keeps() else minOf(keeps(), HistoryKeep.Stats),
            packageName = target?.packageName.orEmpty(),
            text = inserted.text,
            rawText = inserted.heard,
            edit = inserted.edit,
            audio = audio,
        )
    }
}

/** A dictation into [target] that ends now, before anything is known of its words. */
private fun dictationRecord(settings: SpeecherSettings, target: TargetApp?): DictationRecord {
    val profile = writingProfile(settings, target)
    return DictationRecord(
        LocalDateTime.now().truncatedTo(ChronoUnit.SECONDS),
        audioMillis = 0,
        words = 0,
        target?.label.orEmpty().ifEmpty { target?.packageName.orEmpty() }.ifEmpty { "Unknown app" },
        profile.id,
        if (profile.isBuiltIn) "" else settings.writingProfiles[profile]?.name.orEmpty(),
    )
}
