package app.speecher.android.dictation

import android.content.Context
import android.os.Handler
import android.os.Looper
import app.speecher.android.history.HistoryKeep
import app.speecher.android.settings.SettingsStore
import java.time.LocalDateTime

/**
 * Commits [text] into [session]'s field, with what goes along with an insertion: Home can copy it
 * again when History won't have it, its words count as vocabulary use and the chip service watches
 * the field for the person's correction, but not where a password field had a part in it. False
 * when there is no field, it is not the one Insert was tapped in, or it refused the text.
 */
fun commitToField(context: Context, session: DictationSession, text: String): Boolean {
    val target = session.target
    val connection = session.insertConnection
    // Read before the commit: the text on each side pins the words for an edit after it.
    val window =
        connection
            ?.takeIf {
                session.settings.correctionLearningEnabled &&
                    session.secrecy.mayKeep &&
                    ActiveDictation.watchCorrections != null
            }
            ?.let { correctionWindow(it, text) }
    if (session.secrecy.mayKeep) {
        val inHistory = SettingsStore(context).history().keeps >= HistoryKeep.Text
        latestTranscript =
            if (inHistory) null else LatestTranscript(text, target?.label, LocalDateTime.now())
    }
    val committed = connection?.commitText(text, 1) == true
    // Off the engine's lock, which the commit runs under and the microphone and speech threads
    // wait on, and on the main thread, where screens save the vocabulary too.
    if (committed && session.secrecy.mayKeep)
        Handler(Looper.getMainLooper()).post {
            SettingsStore(context).recordVocabularyUsage(text)
            // Read when it runs: the chip service may have gone in the meantime.
            if (window != null && target != null)
                ActiveDictation.watchCorrections?.invoke(window, target.packageName)
        }
    return committed
}
