package app.speecher.android.history

import android.content.Context
import app.speecher.android.auth.TokenStore
import app.speecher.android.dictation.CannotListen
import app.speecher.android.dictation.DictationServices
import app.speecher.android.dictation.FailureReason
import app.speecher.android.dictation.MAX_RETRANSCRIBE_BYTES
import app.speecher.android.dictation.countWords
import app.speecher.android.dictation.noWords
import app.speecher.android.dictation.problem
import app.speecher.android.dictation.recordedAudio
import app.speecher.android.dictation.refinementContext
import app.speecher.android.dictation.tooLongFor
import app.speecher.android.provider.SpeechProvider
import app.speecher.android.provider.cleanup
import app.speecher.android.provider.hasBatchTranscription
import app.speecher.android.provider.resolveSignedIn
import app.speecher.android.provider.resolveSpeech
import app.speecher.android.settings.InsertAction
import app.speecher.android.settings.SettingsStore
import app.speecher.protocol.Cancellation
import app.speecher.protocol.ProviderFailureKind
import app.speecher.protocol.WAV_HEADER_BYTES
import app.speecher.protocol.WritingProfile
import app.speecher.protocol.failureKind
import app.speecher.protocol.preferredTranscript
import app.speecher.protocol.replaceSpoken
import app.speecher.protocol.replacementAliases
import java.io.File
import java.util.concurrent.Executors
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.StateFlow
import kotlinx.coroutines.flow.asStateFlow
import kotlinx.coroutines.flow.update
import kotlinx.coroutines.runBlocking

/**
 * History's Try again: transcribes and cleans up the audio of dictations that never got their
 * words, one at a time, with the settings as they are now and the Writing Profile each had. The
 * words go into the entry and nowhere else.
 */
class TranscribeSaved(
    private val context: Context,
    private val store: HistoryStore,
    private val tokens: TokenStore = TokenStore(context),
) {
    private val executor = Executors.newSingleThreadExecutor()
    private val asked = MutableStateFlow(emptySet<Long>())
    /** The ids of the entries that wait their turn or have it. */
    val running: StateFlow<Set<Long>> = asked.asStateFlow()

    /** Tries entry [id] again, after those already asked for. */
    fun transcribe(id: Long) {
        if (id in asked.value) return
        asked.update { it + id }
        executor.execute {
            try {
                // A database that refuses the words leaves the entry waiting, with its audio.
                attempt { runBlocking { tryAgain(id) } }
            } finally {
                asked.update { it - id }
            }
        }
    }

    private suspend fun tryAgain(id: Long) {
        // Null once it was deleted or got its words another way, before or during this.
        fun History.waiting() = entry(id)?.takeIf { it.outcome == HistoryOutcome.Unfinished }
        val entry = store.use { waiting() } ?: return
        val answer =
            try {
                words(entry, store.audioFile(entry.audio ?: return))
            } catch (failure: TryFailed) {
                val reason = failure.reason
                store.use {
                    waiting()?.let {
                        val tooLongFor = it.tooLongFor + setOfNotNull(reason.tooLongFor)
                        put(it.copy(problem = reason.problem, tooLongFor = tooLongFor))
                    }
                }
                return
            }
        val keepsAudio = SettingsStore(context).history().keeps == HistoryKeep.TextAndAudio
        store.use {
            waiting()?.let {
                put(
                    answer.copy(
                        // What was asked for is kept, whatever the setting says of the rest.
                        kept = if (keepsAudio) HistoryKeep.TextAndAudio else HistoryKeep.Text,
                    ),
                )
            }
        }
    }

    private class TryFailed(val reason: FailureReason) : Exception()

    /** [entry] with the words of its [recording]. */
    private fun words(entry: HistoryEntry, recording: File): HistoryEntry {
        val stored = SettingsStore(context).load()
        val profile = WritingProfile(entry.stats.profile)
        // As a dictation into no app, so nothing but the profile it had decides how it is written.
        val settings =
            if (profile in stored.writingProfiles)
                stored.copy(defaultWritingProfile = profile, appRules = emptyList())
            else stored
        val signedIn = tokens.signedIn()
        val speech = resolveSpeech(settings.transcriptionProvider, signedIn)
        if (speech.name in entry.tooLongFor)
            throw TryFailed(FailureReason.Speech(speech, ProviderFailureKind.TooLong))
        val services = DictationServices(context, settings, tokens, mayWrite = { true }) { null }
        val heard =
            try {
                transcribe(services, speech, recording)
            } catch (error: Exception) {
                val reason =
                    (error as? CannotListen)?.reason
                        ?: FailureReason.Speech(speech, failureKind(error))
                services.endRejectedSession(reason)
                throw TryFailed(reason)
            }
        val replacements = services.replacements()
        val replaced = replaceSpoken(heard, replacements)
        val cleanup =
            resolveSignedIn(settings.refinementProvider.account, signedIn).cleanup.takeIf {
                settings.shownButtonLayout.actions.last() == InsertAction.InsertRefined &&
                    !replaced.skipsRefinement
            }
        // Words without their cleanup are still the words, so a failure keeps them as heard, as the
        // desktop does.
        val refined = cleanup?.let {
            val context =
                refinementContext(settings, null, null, null) { null }
                    .copy(bindingAliases = replacementAliases(replacements))
            runCatching {
                services.cleanUp(it, replaced.refinementInput, context, Cancellation()) {}
            }
                .onFailure { error ->
                    services.endRejectedSession(FailureReason.Cleanup(it, failureKind(error)))
                }
                .getOrNull()
        }
        val text = refined?.let(replaced::restore) ?: replaced.text
        return entry.copy(
            outcome = HistoryOutcome.Transcribed,
            stats =
                entry.stats.copy(
                    words = countWords(text),
                    speechProviders = listOf(speech.name),
                    refinementProviders = listOfNotNull(cleanup?.takeIf { refined != null }?.name),
                ),
            text = text,
            rawText = heard,
            problem = null,
            tooLongFor = emptySet(),
        )
    }

    /** The words of [recording], from ChatGPT's batch pass where a dictation would take it. */
    private fun transcribe(
        services: DictationServices,
        speech: SpeechProvider,
        recording: File,
    ): String {
        val streamed = services.transcribe(speech, { recordedAudio(recording) }, Cancellation())
        val batch =
            services.transcribeBatch
                ?.takeIf {
                    speech.hasBatchTranscription &&
                        recording.length() - WAV_HEADER_BYTES <= MAX_RETRANSCRIBE_BYTES
                }
                ?.let { transcribe ->
                    val pcm = recordedAudio(recording).use { it.readBytes() }
                    runCatching { transcribe(pcm, Cancellation()) }.getOrNull()
                }
        return preferredTranscript(batch, streamed).ifBlank { throw noWords() }
    }
}
