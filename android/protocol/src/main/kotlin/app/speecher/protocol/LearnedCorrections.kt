package app.speecher.protocol

import java.text.Normalizer
import kotlin.math.max
import kotlin.math.min
import kotlinx.serialization.Serializable

// Learned Corrections, ported from src/core/LearnedCorrection.cpp, src/platform/CorrectionDiff.cpp
// and src/core/settings/CorrectionSettingsCodec.cpp.

/**
 * A replacement an earlier release learned from a user's edit shortly after insertion: the words
 * Speecher inserted as [original] and the person's [corrected] spelling, for the app with
 * [applicationId], or every app when that is empty. New edits teach a vocabulary word instead; see
 * [withEvidence].
 */
@Serializable
data class LearnedCorrection(
    val id: String,
    val original: String,
    val corrected: String,
    val applicationId: String,
    val createdAtMs: Long,
    val confidence: Double,
    val enabled: Boolean = true,
    val evidenceCount: Int = 1,
    val lastObservedAtMs: Long = createdAtMs,
)

/** One observed edit: the words as inserted, as corrected, and how sure the diff is of it. */
data class CorrectionEvidence(val original: String, val corrected: String, val confidence: Double)

/**
 * An edit seen too few times to learn yet. It never leaves the device and is never shown. An
 * earlier release needs every field to read what is stored.
 */
@Serializable
data class PendingCorrection(
    val original: String,
    val corrected: String,
    val applicationId: String,
    val count: Int,
    val firstObservedAtMs: Long,
    val lastObservedAtMs: Long,
    val confidence: Double,
)

/**
 * What an edit can change: the words listed, the replacements an earlier release [learned], newest
 * first, and the edits waiting to be seen again.
 */
data class Corrections(
    val vocabulary: List<VocabularyWord> = emptyList(),
    val learned: List<LearnedCorrection> = emptyList(),
    val pending: List<PendingCorrection> = emptyList(),
)

/** How much text on each side of an insertion pins it, the desktop's correctionContextChars. */
const val CORRECTION_CONTEXT_CHARS = 24

/**
 * When the field is first read after an insertion, how long apart later readings are, and when
 * watching stops: the desktop's correctionFirstSampleMs, correctionSettleMs and correctionWindowMs.
 */
const val CORRECTION_FIRST_SAMPLE_MS = 2_000L
const val CORRECTION_SAMPLE_INTERVAL_MS = 2_500L
const val CORRECTION_WINDOW_MS = 30_000L

/** A span longer than this is a paragraph the user rewrote, not a correction of the dictation. */
private const val MAX_EDITED_SPAN_CHARS = 500
/** Neither side of a correction may be longer than this. */
private const val MAX_CORRECTION_CHARS = 64
private const val MAX_CORRECTION_WORDS = 3
/** A fix of case, spaces or hyphens only, which is learned the first time. */
private const val SPELLING_CONFIDENCE = 0.98
private const val EDIT_CONFIDENCE = 0.75
/** Evidence below this is dropped; below the second it must be seen twice to be learned. */
private const val MIN_CONFIDENCE = 0.65
private const val LEARN_AT_ONCE_CONFIDENCE = 0.9
/** How many edits wait to be seen again, the most recent ones. */
private const val MAX_PENDING = 128
/** Shorter words that differ by one letter are often two words. */
private const val MIN_TYPO_CHARS = 6

/**
 * The text a dictation inserted, pinned by up to [CORRECTION_CONTEXT_CHARS] characters on each
 * side. Re-finding them locates the same span after the user has edited it. A side with fewer
 * characters reaches the field's start or end, and pins the span there: on a phone most dictation
 * ends a message, so where the desktop needs eight characters on each side, an edge counts too.
 */
data class CorrectionWindow(val original: String, val prefix: String, val suffix: String)

/**
 * What lies between [window]'s pins in [text] now, or null when they no longer locate one span: a
 * pin is gone or repeats, the field is empty, or the span is too long to be a correction.
 */
internal fun editedSpan(text: String, window: CorrectionWindow): String? {
    if (text.isEmpty()) return null
    val (_, prefix, suffix) = window
    val start =
        if (prefix.length < CORRECTION_CONTEXT_CHARS) {
            if (!text.startsWith(prefix)) return null
            prefix.length
        } else {
            // Context that repeats cannot say which occurrence Speecher wrote into.
            val at = text.indexOf(prefix)
            if (at < 0 || text.indexOf(prefix, at + 1) >= 0) return null
            at + prefix.length
        }
    val end =
        if (suffix.length < CORRECTION_CONTEXT_CHARS) {
            if (!text.endsWith(suffix) || text.length - suffix.length < start) return null
            text.length - suffix.length
        } else {
            val at = text.indexOf(suffix, start)
            if (at < 0 || text.indexOf(suffix, at + 1) >= 0) return null
            at
        }
    return text.substring(start, end).takeIf { it.length <= MAX_EDITED_SPAN_CHARS }
}

/**
 * Whether [text], the field's whole text, shows [window]'s words between its pins, untouched: the
 * insertion went into this field. The desktop checks the same before it starts watching.
 */
fun insertionLanded(text: String, window: CorrectionWindow): Boolean =
    editedSpan(text, window) == window.original

/**
 * Turns repeated readings of the edited field into a correction, the desktop's CorrectionTracker.
 * An edit counts once the same text has been read twice, which keeps a half-typed word out; a
 * reading that is not a correction starts the count again. A reading that no longer locates the
 * span ends the observation.
 */
class CorrectionTracker(private val window: CorrectionWindow) {
    var active = window.original.isNotEmpty()
        private set

    private var lastEdited: String? = null

    /** The correction [text], the field's whole text now, settles on, or null for none yet. */
    fun sample(text: String): CorrectionEvidence? {
        if (!active) return null
        val edited = editedSpan(text, window)
        if (edited == null) {
            active = false
            return null
        }
        val evidence =
            if (edited == window.original) null else analyzeCorrection(window.original, edited)
        if (evidence == null || edited != lastEdited) {
            lastEdited = edited.takeIf { evidence != null }
            return null
        }
        active = false
        return evidence
    }
}

/**
 * The words [edited] changed in [inserted], widened to whole words, when the change looks like a
 * correction of how a word was heard rather than a rewrite; null otherwise, and for anything that
 * looks like a secret.
 */
fun analyzeCorrection(inserted: String, edited: String): CorrectionEvidence? {
    if (
        inserted == edited ||
            inserted.isEmpty() ||
            edited.isEmpty() ||
            looksSecret(inserted) ||
            looksSecret(edited)
    )
        return null

    var prefix = 0
    val sharedLength = min(inserted.length, edited.length)
    while (prefix < sharedLength && inserted[prefix] == edited[prefix]) prefix++
    var suffix = 0
    while (
        suffix < inserted.length - prefix &&
            suffix < edited.length - prefix &&
            inserted[inserted.length - suffix - 1] == edited[edited.length - suffix - 1]
    ) suffix++

    while (prefix > 0 && inserted[prefix - 1].isWordPart()) prefix--
    var insertedEnd = inserted.length - suffix
    var editedEnd = edited.length - suffix
    while (
        insertedEnd < inserted.length &&
            editedEnd < edited.length &&
            inserted[insertedEnd].isWordPart() &&
            edited[editedEnd].isWordPart()
    ) {
        insertedEnd++
        editedEnd++
    }

    val original = inserted.substring(prefix, insertedEnd).trim(Char::isQtWhitespace)
    val corrected = edited.substring(prefix, editedEnd).trim(Char::isQtWhitespace)
    if (
        original.isEmpty() ||
            corrected.isEmpty() ||
            original == corrected ||
            original.length > MAX_CORRECTION_CHARS ||
            corrected.length > MAX_CORRECTION_CHARS ||
            looksSecret(original) ||
            looksSecret(corrected)
    )
        return null

    val comparableOriginal = foldCase(original.filter { it.isWordPart() })
    val comparableCorrected = foldCase(corrected.filter { it.isWordPart() })
    if (comparableOriginal.isEmpty() || comparableCorrected.isEmpty()) return null
    if (comparableOriginal == comparableCorrected) {
        fun spelling(text: String) = foldCase(text.filter { !it.isQtWhitespace() && it != '-' })
        return if (spelling(original) == spelling(corrected))
            CorrectionEvidence(original, corrected, SPELLING_CONFIDENCE)
        else null
    }
    // Adding or dropping letters, as in file and files, is grammar, not a misheard word.
    if (
        (comparableOriginal.length < comparableCorrected.length &&
            isSubsequence(comparableOriginal, comparableCorrected)) ||
            (comparableCorrected.length < comparableOriginal.length &&
                isSubsequence(comparableCorrected, comparableOriginal))
    )
        return null

    val originalWords = words(original)
    val correctedWords = words(corrected)
    if (originalWords.size > MAX_CORRECTION_WORDS || correctedWords.size > MAX_CORRECTION_WORDS)
        return null
    if (originalWords.any { it.length > 1 && it in correctedWords }) return null
    if (
        originalWords.size == correctedWords.size &&
            originalWords.size > 1 &&
            originalWords.zip(correctedWords).count { (a, b) -> a != b } > 1
    )
        return null

    val longest = max(comparableOriginal.length, comparableCorrected.length)
    val shortest = min(comparableOriginal.length, comparableCorrected.length)
    if (
        shortest * 3 < longest ||
            editDistance(comparableOriginal, comparableCorrected) > max(3, (longest + 1) / 2)
    )
        return null
    return CorrectionEvidence(original, corrected, EDIT_CONFIDENCE)
}

/**
 * [corrections] with [evidence] from the app [applicationId] counted at [nowMs]. An edit teaches
 * only a spelling, as a vocabulary word for every app: at once when it is only a fix of case,
 * spaces or hyphens, otherwise the second time it is seen, in whichever app. One like a word or a
 * replacement's text already listed teaches nothing. A replacement an earlier release learned
 * counts the edit when it would have made it. The desktop's recordEvidence, for evidence from a
 * text diff, which it never learns a replacement from.
 */
fun withEvidence(
    corrections: Corrections,
    evidence: CorrectionEvidence,
    applicationId: String,
    nowMs: Long,
): Corrections {
    val original = evidence.original.simplified()
    val corrected = evidence.corrected.simplified()
    val application = applicationId.trim(Char::isQtWhitespace)
    val phrase = normalizedPhrase(original)
    if (
        phrase.isEmpty() ||
            normalizedPhrase(corrected).isEmpty() ||
            original == corrected ||
            original.length > MAX_CORRECTION_CHARS ||
            corrected.length > MAX_CORRECTION_CHARS ||
            evidence.confidence !in MIN_CONFIDENCE..1.0
    )
        return corrections

    val replacements =
        corrections.learned.map {
            val made =
                it.enabled &&
                    normalizedPhrase(it.original) == phrase &&
                    sameTerm(it.corrected, corrected) &&
                    (it.applicationId.isEmpty() || sameTerm(it.applicationId, application))
            if (made)
                it.copy(
                    evidenceCount = it.evidenceCount + 1,
                    lastObservedAtMs = nowMs,
                    confidence = max(it.confidence, evidence.confidence),
                )
            else it
        }
    val listed =
        corrections.vocabulary.any { similarSpelling(corrected, it.term) } ||
            replacements.any { similarSpelling(corrected, it.corrected) }
    val seenBefore =
        corrections.pending.firstOrNull {
            sameTerm(it.original, original) && sameTerm(it.corrected, corrected)
        }
    if (!listed && seenBefore == null && evidence.confidence < LEARN_AT_ONCE_CONFIDENCE) {
        val seen =
            PendingCorrection(
                original,
                corrected,
                application,
                1,
                nowMs,
                nowMs,
                evidence.confidence,
            )
        return Corrections(
            corrections.vocabulary,
            replacements,
            (listOf(seen) + corrections.pending)
                .sortedByDescending { it.lastObservedAtMs }
                .take(MAX_PENDING),
        )
    }
    return Corrections(
        if (listed)
            corrections.vocabulary.map {
                if (it.isLearned && sameTerm(it.term, corrected))
                    it.copy(
                        evidenceCount = it.evidenceCount + 1,
                        confidence = max(it.confidence, evidence.confidence),
                    )
                else it
            }
        else {
            val word =
                VocabularyWord(
                    corrected,
                    source = LEARNED_SOURCE,
                    createdAtMs = nowMs,
                    evidenceCount = if (seenBefore == null) 1 else 2,
                    confidence = max(seenBefore?.confidence ?: 0.0, evidence.confidence),
                )
            listOf(word) + corrections.vocabulary
        },
        replacements,
        corrections.pending.filterNot { sameTerm(it.corrected, corrected) },
    )
}

/** Whether [a] and [b] are one spelling, or so close that one is likely a typo of the other. */
private fun similarSpelling(a: String, b: String): Boolean {
    val (shorter, longer) = listOf(spellingKey(a), spellingKey(b)).sortedBy { it.length }
    if (shorter == longer || oneLetterEdit(shorter, longer)) return true
    // For short names, only an extra repeated letter: a different letter can easily name a
    // different tool or person.
    if (shorter.length < 3 || longer.length != shorter.length + 1) return false
    val at = shorter.commonPrefixWith(longer).length
    return at > 0 &&
        longer[at].isLetter() &&
        longer[at] == longer[at - 1] &&
        shorter.drop(at) == longer.drop(at + 1)
}

/** [term] without its case, spaces and possessive ending. */
private fun spellingKey(term: String): String =
    foldCase(Normalizer.normalize(term, Normalizer.Form.NFC))
        .filterNot(Char::isQtWhitespace)
        .removeSuffix("'s")
        .removeSuffix("’s")

/** Whether one added, changed or swapped letter tells apart two words of at least six letters. */
private fun oneLetterEdit(shorter: String, longer: String): Boolean {
    if (
        shorter.length < MIN_TYPO_CHARS ||
            longer.length - shorter.length > 1 ||
            !(shorter + longer).all(Char::isLetter)
    )
        return false
    val at = shorter.commonPrefixWith(longer).length
    if (shorter.length != longer.length) return shorter.drop(at) == longer.drop(at + 1)
    return shorter.drop(at + 1) == longer.drop(at + 1) ||
        (at + 1 < shorter.length &&
            shorter[at] == longer[at + 1] &&
            shorter[at + 1] == longer[at] &&
            shorter.drop(at + 2) == longer.drop(at + 2))
}

private val wordPattern = Regex("[\\p{L}\\p{N}]+")

private fun words(text: String): List<String> =
    wordPattern.findAll(text).map { foldCase(it.value) }.toList()

private val secretPattern =
    Regex(
        "(?:https?://|[\\w.+-]+@[\\w.-]+\\.[A-Za-z]{2,}|" +
            "(?:password|secret|token|api[ _-]?key)\\s*[:=]|" +
            "\\b\\d{12,19}\\b|\\b[A-Za-z0-9_/-]{20,}={0,2}\\b)",
        RegexOption.IGNORE_CASE,
    )
private val separators = Regex("[\\s-]")
private val cardDigits = Regex("(?<!\\d)\\d{12,19}(?!\\d)")

/** A URL, an email address, a credential assignment, or a long run of digits or token text. */
private fun looksSecret(text: String): Boolean =
    secretPattern.containsMatchIn(text) || cardDigits.containsMatchIn(text.replace(separators, ""))

private fun isSubsequence(shorter: String, longer: String): Boolean {
    var index = 0
    for (character in longer) {
        if (index < shorter.length && shorter[index] == character) index++
    }
    return index == shorter.length
}

/** Levenshtein distance between two case-folded strings. */
private fun editDistance(left: String, right: String): Int {
    var previous = IntArray(right.length + 1) { it }
    var current = IntArray(right.length + 1)
    for (leftIndex in 1..left.length) {
        current[0] = leftIndex
        for (rightIndex in 1..right.length) {
            current[rightIndex] =
                minOf(
                    previous[rightIndex] + 1,
                    current[rightIndex - 1] + 1,
                    previous[rightIndex - 1] +
                        if (left[leftIndex - 1] == right[rightIndex - 1]) 0 else 1,
                )
        }
        previous = current.also { current = previous }
    }
    return previous[right.length]
}
