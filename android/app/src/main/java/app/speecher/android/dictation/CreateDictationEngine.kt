package app.speecher.android.dictation

import android.content.Context
import android.media.AudioAttributes
import android.media.AudioFocusRequest
import android.media.AudioManager
import android.os.Handler
import android.os.Looper
import app.speecher.android.settings.SettingsStore
import app.speecher.android.sharedExecutor
import app.speecher.android.speecher
import app.speecher.protocol.replacementAliases

/**
 * Android wiring for [session]'s engine, reading its field and captures as they change; call
 * [DictationEngine.start] on the chip tap before the IME appears.
 */
fun createDictationEngine(
    context: Context,
    session: DictationSession,
    onState: (DictationState) -> Unit,
    onInserted: () -> Unit,
): DictationEngine {
    val settings = session.settings
    val secrecy = session.secrecy
    val services =
        DictationServices(context, settings, mayWrite = secrecy::mayKeep) { session.target }
    val history =
        DictationKeeper(context.speecher.history, settings, { session.target }, secrecy) {
            SettingsStore(context).history().keeps
        }
    val microphone = Microphone(context)
    val main = Handler(Looper.getMainLooper())
    val audio = context.getSystemService(AudioManager::class.java)
    // Exclusive transient focus is the one Android documents for speech recognition: other apps
    // pause rather than duck. Each app decides how to answer it, so this asks, it can't force.
    val mediaPause =
        AudioFocusRequest.Builder(AudioManager.AUDIOFOCUS_GAIN_TRANSIENT_EXCLUSIVE)
            .setAudioAttributes(
                AudioAttributes.Builder()
                    .setUsage(AudioAttributes.USAGE_ASSISTANT)
                    .setContentType(AudioAttributes.CONTENT_TYPE_SPEECH)
                    .build(),
            )
            .build()
    fun targetContext() =
        refinementContext(
                settings,
                session.target,
                session.screen,
                session.screenshotJpeg,
            ) { length ->
                session.connection?.getSurroundingText(length, length, 0)?.let {
                    // A selection made backwards reports its start after its end.
                    val (start, end) = listOf(it.selectionStart, it.selectionEnd).sorted()
                    nearbyText(it.text, start, end, it.offset)
                }
            }
            .copy(bindingAliases = replacementAliases(services.replacements()))
    return DictationEngine(
        microphone::capture,
        microphone::stop,
        services::connect,
        { selected, raw, cancellation, onRefined ->
            services.cleanUp(selected, raw, targetContext(), cancellation, onRefined)
        },
        services.transcribeBatch,
        { selected, recording, cancellation ->
            services.transcribe(selected, recording::audio, cancellation)
        },
        history::record,
        { text -> commitToField(context, session, text) },
        session::bindField,
        sharedExecutor,
        { next ->
            // On a worker, since checking the sign-in decrypts it.
            if (next is DictationState.Failed)
                sharedExecutor.execute { services.endRejectedSession(next.reason) }
            main.post { onState(next) }
        },
        // A refused request, as during a phone call, needs nothing: the media plays on, the
        // dictation goes ahead, and abandoning focus never granted does nothing.
        pauseMedia = { if (settings.pauseMedia) audio.requestAudioFocus(mediaPause) },
        resumeMedia = { audio.abandonAudioFocusRequest(mediaPause) },
        replacements = services::replacements,
        onCommitted = { inserted ->
            history.delivered(inserted)
            main.post(onInserted)
        },
        onRefused = history::refused,
        selection = {
            // A password field's text never leaves the device, selected or not.
            if (session.target?.secure == false)
                session.connection?.getSelectedText(0)?.toString()?.takeIf(String::isNotEmpty)
            else null
        },
        // The screenshot stays behind, as on the desktop: the edit is of the text, not the screen.
        editSelection = { selected, text, instructions, cancellation ->
            val context = targetContext().copy(selectedText = text, screenshotJpeg = null)
            services.cleanUp(selected, instructions, context, cancellation) {}
        },
    )
}
