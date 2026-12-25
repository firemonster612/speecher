package app.speecher.android.dictation

import app.speecher.android.provider.CleanupProvider
import app.speecher.android.provider.Provider
import app.speecher.android.provider.SpeechProvider
import app.speecher.android.provider.label
import app.speecher.android.settings.PanelSize
import app.speecher.protocol.ProviderFailureKind
import java.io.Serializable

/** What the dictation panel shows. The engine produces it; the UI only renders it. */
sealed interface DictationState {
    /**
     * The microphone is live from the tap, while the connection may still be opening. [committed]
     * is the finalised text and [interim] the recogniser's current guess for the word in progress;
     * keeping them apart lets the preview grow append-only instead of reflowing whenever an interim
     * shrinks. [level] is the input loudness from 0 to 1. [reconnecting] is set while a dropped
     * speech stream is being reopened; the microphone keeps recording meanwhile. [paused] is set
     * while the person paused: the microphone is off and the words so far are kept. [stopping] is
     * set once Insert is tapped: the microphone is off and the last words are on their way.
     * [hearsAgain] is set then while the service hears audio again, which can take a while, so
     * Insert is there for the words so far. [textAfterStop] is set when the speech service only
     * transcribes once the recording stops, so Insert is there before any words are. [notice] is
     * something to know meanwhile.
     */
    data class Listening(
        val committed: String = "",
        val interim: String = "",
        val level: Float = 0f,
        val reconnecting: Boolean = false,
        val paused: Boolean = false,
        val stopping: Boolean = false,
        val hearsAgain: Boolean = false,
        val textAfterStop: Boolean = false,
        val notice: ListeningNotice? = null,
    ) : DictationState {
        /** The whole live preview: committed text with the interim word appended. */
        val text: String
            get() =
                if (committed.isEmpty()) interim
                else if (interim.isEmpty()) committed else "$committed $interim"
    }

    /**
     * The user pressed Insert and the batch or cleanup pass is running: ChatGPT's second
     * transcription pass while [transcribingAgain], then the cleanup. [refined] is the cleanup text
     * streamed so far, empty until its first token arrives. [editsSelection] is set while the
     * cleanup edits the field's selection: the words are instructions, so Insert cannot take them.
     */
    data class Refining(
        val transcript: String,
        val refined: String = "",
        val transcribingAgain: Boolean = false,
        val editsSelection: Boolean = false,
    ) : DictationState

    /**
     * Dictation stopped. [transcript] holds whatever was heard before the failure. [detail] is
     * diagnostic and never shown. [editsSelection] is set when the dictation was editing the
     * field's selection: the words are instructions, so the panel offers no Insert and the field
     * stays as it was. [savedMillis] is how much audio History has of it, all there was, or null
     * where it has none or only a part. [unsaved] is set when closing the panel would lose some of
     * what was said, as of anything said into a password field.
     */
    data class Failed(
        val reason: FailureReason,
        val detail: String,
        val transcript: String,
        val editsSelection: Boolean = false,
        val savedMillis: Long? = null,
        val unsaved: Boolean = false,
    ) : DictationState
}

/** What the panel says besides, in the desktop's words where it has them. */
enum class ListeningNotice(val text: String) {
    /** Only silence comes in, as from a muted microphone. */
    NotHearing("Not hearing you. Check that your microphone isn't muted."),
    OnlyRecording("No service can transcribe now. Keep talking, it's being recorded."),
    /** [OnlyRecording] in a password field, of which nothing is saved. */
    OnlyHeard(
        "No service can transcribe now. Keep talking: Insert sends all of it. It isn't saved.",
    ),
    /** Insert is there for the words so far, and nothing has the others but the panel. */
    RestUnsaved("Insert now and you lose the rest. It isn't saved."),
    MicrophoneCutOut("The microphone cut out. Still recording."),
}

/**
 * Whether the panel offers Insert. While listening, until it is tapped, once there are words or
 * when the service transcribes only after the stop. After that, while the service hears audio again
 * and there are words to take without waiting. During the cleanup, which Insert stops to take the
 * words as heard. After a failure that kept words, unless its recovery commits them already. Never
 * during the batch pass, and never for a selection edit, whose words are instructions.
 */
val DictationState.offersInsert: Boolean
    get() =
        when (this) {
            is DictationState.Listening ->
                if (stopping) hearsAgain && text.isNotBlank()
                else text.isNotBlank() || textAfterStop
            is DictationState.Refining -> !transcribingAgain && !editsSelection
            is DictationState.Failed ->
                reason != FailureReason.Commit && !editsSelection && transcript.isNotBlank()
        }

/** Why dictation failed. Each reason has one [recovery]. */
sealed interface FailureReason {
    /** Recovery: open the app to grant the microphone. */
    data object MicrophoneDenied : FailureReason

    /** Another app may hold the microphone, or it cut out for good. Recovery: retry. */
    data object MicrophoneUnavailable : FailureReason

    /**
     * [provider] can't listen for the saved spoken [language], a code. Recovery: open the Speech to
     * text page to choose another.
     */
    data class SpokenLanguage(val provider: SpeechProvider, val language: String) : FailureReason

    /**
     * The transcript exists but insertion into the field failed, so the panel offers a single retry
     * instead of two buttons that do the same commit.
     */
    data object Commit : FailureReason

    /** A selection edit with the profile's cleanup set to None. Recovery: open the Writing tab. */
    data object SelectionNeedsCleanup : FailureReason

    /**
     * The field's selection is no longer the text that was edited, so the revision is held back.
     * Recovery: retry, once the same text is selected again.
     */
    data object SelectionChanged : FailureReason

    /**
     * The speech Custom Endpoint is on the local network, which Android keeps Speecher from
     * reaching until the person allows it. Recovery: open the Speech to text page, whose connection
     * test asks.
     */
    data object LocalNetworkDenied : FailureReason

    /**
     * A speech or cleanup provider could not do its part, as [kind]. Recovery: sign in to [account]
     * again when the sign-in is the problem, or fix a server's settings, otherwise retry.
     */
    sealed interface ProviderFailed : FailureReason {
        /** The provider's account, or null for a server the person chose. */
        val account: Provider?
        val label: String
        val kind: ProviderFailureKind
    }

    data class Speech(val provider: SpeechProvider, override val kind: ProviderFailureKind) :
        ProviderFailed {
        override val account: Provider?
            get() = provider.account

        override val label: String
            get() = provider.label
    }

    data class Cleanup(val provider: CleanupProvider, override val kind: ProviderFailureKind) :
        ProviderFailed {
        override val account: Provider
            get() = provider.account

        override val label: String
            get() = provider.account.label
    }
}

/**
 * Whether signing in fixes a failure of this kind: the sign-in was turned down, or there is none.
 * Retrying would only fail again.
 */
val ProviderFailureKind.needsSignIn: Boolean
    get() = this == ProviderFailureKind.Authentication || this == ProviderFailureKind.Unavailable

/**
 * What the panel's recovery button does for a failure. [Retry] runs in place; the others switch
 * back and open Speecher, which receives them as its [RECOVERY][app.speecher.android.RECOVERY]
 * extra and shows where the person can do what the case names.
 */
sealed interface Recovery : Serializable {
    data object Retry : Recovery

    data class SignIn(val account: Provider) : Recovery

    /** The fix is in Speecher itself rather than a sign-in. */
    sealed interface OpenApp : Recovery

    data object AllowMicrophone : OpenApp

    data object ChooseSpokenLanguage : OpenApp

    /** The one chosen takes no recording this long. */
    data object ChooseSpeechService : OpenApp

    /** Check a Custom Endpoint's key and address, or test it to allow the local network. */
    data object CheckSpeechServer : OpenApp

    /** Choose a cleanup level for the Writing Profile. */
    data object ChooseCleanup : OpenApp
}

val FailureReason.recovery: Recovery
    get() =
        when (this) {
            FailureReason.MicrophoneUnavailable,
            FailureReason.Commit,
            FailureReason.SelectionChanged -> Recovery.Retry
            FailureReason.MicrophoneDenied -> Recovery.AllowMicrophone
            is FailureReason.SpokenLanguage -> Recovery.ChooseSpokenLanguage
            FailureReason.SelectionNeedsCleanup -> Recovery.ChooseCleanup
            FailureReason.LocalNetworkDenied -> Recovery.CheckSpeechServer
            is FailureReason.ProviderFailed ->
                if (kind == ProviderFailureKind.TooLong) Recovery.ChooseSpeechService
                else if (!kind.needsSignIn) Recovery.Retry
                // A server the person chose has no sign-in; its settings hold the key.
                else account?.let(Recovery::SignIn) ?: Recovery.CheckSpeechServer
        }

/**
 * The size the panel shows: the [chosen] one it opens at, or, once [toggled] by the minimize
 * control, the other side of it (Full and Compact collapse to the bar, the bar expands to Full). A
 * failure never shows as the bar, so its recovery action is always in view.
 */
fun shownPanelSize(chosen: PanelSize, toggled: Boolean, state: DictationState): PanelSize {
    val expanded = if (chosen == PanelSize.Minimized) PanelSize.Full else chosen
    val minimized = (chosen == PanelSize.Minimized) != toggled
    return if (minimized && state !is DictationState.Failed) PanelSize.Minimized else expanded
}

/** The name of the speech service that takes no recording this long, if that is what failed. */
val FailureReason.tooLongFor: String?
    get() =
        (this as? FailureReason.Speech)
            ?.takeIf { it.kind == ProviderFailureKind.TooLong }
            ?.provider
            ?.name

/**
 * What went wrong and what to do next, in fixed words; a provider's in the desktop's. History keeps
 * it too, with a dictation that never got its words.
 */
val FailureReason.problem: String
    get() =
        when (this) {
            FailureReason.Commit -> "The app didn't take the text."
            FailureReason.MicrophoneDenied -> "Open Speecher and allow the microphone."
            FailureReason.MicrophoneUnavailable -> "The microphone cut out."
            is FailureReason.SpokenLanguage -> advice
            FailureReason.SelectionNeedsCleanup ->
                "Editing a selection needs cleanup. Choose a cleanup level for this app's Writing Profile."
            FailureReason.SelectionChanged -> "The selection changed."
            FailureReason.LocalNetworkDenied ->
                "Open Speecher, test the server's connection and allow Speecher to find nearby devices."
            is FailureReason.ProviderFailed ->
                providerProblem(label, kind, signsIn = account != null)
        }

private fun providerProblem(name: String, kind: ProviderFailureKind, signsIn: Boolean): String =
    when (kind) {
        ProviderFailureKind.Authentication ->
            if (signsIn) "Your $name sign-in has expired. Sign in again to keep dictating."
            else "$name turned down its key. Check the key in Speecher."
        ProviderFailureKind.Unavailable ->
            if (signsIn) "You're not signed in to $name. Sign in to keep dictating."
            else "$name isn't set up. Set it up in Speecher."
        ProviderFailureKind.Network ->
            "$name couldn't be reached. Check your connection and try again."
        ProviderFailureKind.Timeout -> "$name didn't answer. Try again."
        ProviderFailureKind.Server -> "$name had a server error. Try again."
        ProviderFailureKind.RateLimited -> "$name hit a usage limit. Try again later."
        ProviderFailureKind.TooLong ->
            "That recording is too long for $name. Choose another speech service."
        ProviderFailureKind.InvalidResult -> "$name's answer was empty or cut short. Try again."
        ProviderFailureKind.Other,
        ProviderFailureKind.Cancelled -> "$name returned an error. Try again."
    }
