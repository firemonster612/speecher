package app.speecher.android.provider

import app.speecher.protocol.CloudSpeechService
import app.speecher.protocol.CloudVocabulary
import app.speecher.protocol.GEMINI_MODEL
import app.speecher.protocol.GeminiModel
import app.speecher.protocol.OAuthProvider
import app.speecher.protocol.cloudSpeechServices

/** The accounts Speecher can sign in to. Each one can transcribe and refine. */
enum class Provider {
    Claude,
    ChatGpt,
    Gemini,
}

val Provider.oauth: OAuthProvider
    get() =
        when (this) {
            Provider.Claude -> OAuthProvider.Claude
            Provider.ChatGpt -> OAuthProvider.ChatGpt
            Provider.Gemini -> OAuthProvider.Gemini
        }

/** The provider's name as people know it, in the app and on the browser's sign-in page. */
val Provider.label: String
    get() =
        when (this) {
            Provider.Claude -> "Claude"
            Provider.ChatGpt -> "ChatGPT"
            Provider.Gemini -> "Gemini"
        }

/**
 * Who turns speech into the transcript: an account's speech service, or, with no [account], a
 * server the person chose or a named cloud service they have a key for. Settings and Insights keep
 * the [name], so it never changes.
 */
sealed class SpeechProvider(val name: String, val account: Provider?) {
    /** GPT Live Transcribe, which streams. */
    data object ChatGpt : SpeechProvider("ChatGpt", Provider.ChatGpt)

    /** GPT-6.3 Astra, on the same ChatGPT plan. */
    data object ChatGptAstra : SpeechProvider("ChatGptAstra", Provider.ChatGpt)

    data object Claude : SpeechProvider("Claude", Provider.Claude)

    data object Gemini : SpeechProvider("Gemini", Provider.Gemini)

    data object Endpoint : SpeechProvider("Endpoint", null)

    data class Cloud(val service: CloudSpeechService) : SpeechProvider(service.id, null)

    companion object {
        val entries: List<SpeechProvider> by lazy {
            listOf(ChatGpt, ChatGptAstra, Claude, Gemini, Endpoint) +
                cloudSpeechServices.map(::Cloud)
        }
    }
}

/** The provider's name in the app and the panel. */
val SpeechProvider.label: String
    get() =
        when (this) {
            SpeechProvider.ChatGpt,
            SpeechProvider.ChatGptAstra -> Provider.ChatGpt.label
            SpeechProvider.Claude -> Provider.Claude.label
            SpeechProvider.Gemini -> Provider.Gemini.label
            SpeechProvider.Endpoint -> "Custom Endpoint"
            is SpeechProvider.Cloud -> service.label
        }

/** Who cleans up the transcript; each one is an account for now. */
enum class CleanupProvider(val account: Provider) {
    ChatGpt(Provider.ChatGpt),
    Claude(Provider.Claude),
    Gemini(Provider.Gemini),
}

/** ChatGPT's speech models, each a speech service of its own, as on the desktop. */
val chatGptSpeechModels: Map<SpeechProvider, String> =
    mapOf(
        SpeechProvider.ChatGpt to "GPT Live Transcribe",
        SpeechProvider.ChatGptAstra to "GPT-6.3 Astra",
    )

/** The account's speech service, its first where it has several. */
val Provider.speech: SpeechProvider
    get() = SpeechProvider.entries.first { it.account == this }

/** The account's cleanup service. */
val Provider.cleanup: CleanupProvider
    get() = CleanupProvider.entries.first { it.account == this }

/** Only GPT Live Transcribe has a batch speech-to-text pass; both Insert buttons can run it. */
val SpeechProvider.hasBatchTranscription: Boolean
    get() = this == SpeechProvider.ChatGpt

/**
 * Claude Voice, GPT-6.3 Astra, Gemini, a Custom Endpoint and most cloud services take key terms as
 * hints; GPT Live Transcribe takes none.
 */
val SpeechProvider.takesKeyTerms: Boolean
    get() =
        when (this) {
            SpeechProvider.ChatGpt -> false
            SpeechProvider.ChatGptAstra,
            SpeechProvider.Claude,
            SpeechProvider.Gemini,
            SpeechProvider.Endpoint -> true
            is SpeechProvider.Cloud -> service.vocabulary != CloudVocabulary.None
        }

/**
 * GPT-6.3 Astra, Gemini, a Custom Endpoint and the cloud services transcribe the whole recording
 * once it stops, so no words show before.
 */
val SpeechProvider.transcribesAfterStop: Boolean
    get() = account == null || this == SpeechProvider.ChatGptAstra || this == SpeechProvider.Gemini

/**
 * The order providers are listed in everywhere in the UI: alphabetical, chosen deliberately so it
 * is not the accident of enum declaration order and carries no bias toward any account.
 */
val providerOrder = listOf(Provider.ChatGpt, Provider.Claude, Provider.Gemini)

/** The cloud services as the app lists them, alphabetical for the same reason. */
val cloudSpeechByLabel: List<CloudSpeechService> = cloudSpeechServices.sortedBy {
    it.label.lowercase()
}

/**
 * The provider to actually use: the one the user picked if they are signed into it, otherwise the
 * first signed-in provider in [providerOrder]. Keeps dictation working when only the other account
 * is connected.
 */
fun resolveSignedIn(preferred: Provider, signedIn: Set<Provider>): Provider =
    if (preferred in signedIn) preferred
    else providerOrder.firstOrNull { it in signedIn } ?: preferred

/**
 * The speech provider a dictation uses: the one chosen, unless [resolveSignedIn] has another
 * account stand in for its own.
 */
fun resolveSpeech(preferred: SpeechProvider, signedIn: Set<Provider>): SpeechProvider {
    val account = preferred.account ?: return preferred
    val usable = resolveSignedIn(account, signedIn)
    return if (usable == account) preferred else usable.speech
}

/**
 * The provider a fresh install defaults to: whichever account the user is signed into, or the first
 * in [providerOrder] when none is (no hardcoded Claude bias).
 */
fun defaultProvider(signedIn: Set<Provider>): Provider =
    providerOrder.firstOrNull { it in signedIn } ?: providerOrder.first()

/**
 * The model and reasoning effort one provider refines with, as the API ids it sends. Gemini's
 * effort is empty: its model ids say how much they think.
 */
data class RefinementChoice(val model: String, val effort: String)

/**
 * Desktop's efforts: no reasoning for OpenAI, low for Claude. The OpenAI model is desktop's too,
 * but Claude defaults to Sonnet 5.5 where the desktop defaults to Opus 5.5.
 */
val Provider.defaultRefinement: RefinementChoice
    get() =
        when (this) {
            Provider.ChatGpt -> RefinementChoice("gpt-6-luna", "none")
            Provider.Claude -> RefinementChoice("claude-sonnet-5-5", "low")
            Provider.Gemini -> RefinementChoice(GEMINI_MODEL, "")
        }

/**
 * The refinement models Settings suggests, as API id to label, in the desktop's order. Any other
 * model id can be typed instead. Gemini's are those the account lists, the [geminiModels].
 */
fun Provider.refinementModels(geminiModels: List<GeminiModel>): Map<String, String> =
    when (this) {
        Provider.Gemini ->
            geminiModels
                .associate { it.id to it.name }
                .ifEmpty { mapOf(GEMINI_MODEL to "Gemini Helium") }
        Provider.ChatGpt ->
            mapOf(
                "gpt-6-luna" to "GPT-6 Luna",
                "gpt-6.3-astra" to "GPT-6.3 Astra",
                "gpt-6.1-sol" to "GPT-6.1 Sol",
                "gpt-6-astra" to "GPT-6 Astra",
                "gpt-5.6-luna" to "GPT-5.6 Luna",
                "gpt-5.6-terra" to "GPT-5.6 Terra",
                "gpt-5.5" to "GPT-5.5",
                "gpt-5.4-nano" to "GPT-5.4 nano",
                "gpt-5.4-mini" to "GPT-5.4 mini",
                "gpt-5.4" to "GPT-5.4",
            )
        Provider.Claude ->
            mapOf(
                "claude-opus-5-5" to "Claude Opus 5.5",
                "claude-opus-5" to "Claude Opus 5",
                "claude-sonnet-5-5" to "Claude Sonnet 5.5",
                "claude-haiku-5-5" to "Claude Haiku 5.5",
            )
    }

/**
 * The efforts Settings offers, as API id to label, as on the desktop. OpenAI's `reasoning.effort`
 * can turn reasoning off and goes as chosen, so a model may reject one, except that GPT-6.1 Sol and
 * GPT-6.3 Astra, which refuse None, get Low; Anthropic's `output_config.effort` starts at low, and
 * a model without the chosen one gets the nearest it has.
 */
val Provider.refinementEfforts: Map<String, String>
    get() =
        when (this) {
            Provider.Gemini -> emptyMap()
            Provider.ChatGpt ->
                mapOf(
                    "none" to "None",
                    "low" to "Low",
                    "medium" to "Medium",
                    "high" to "High",
                    "xhigh" to "Extra high",
                )
            Provider.Claude ->
                mapOf(
                    "low" to "Low",
                    "medium" to "Medium",
                    "high" to "High",
                    "xhigh" to "Extra high",
                    "max" to "Max",
                )
        }

/** How fast ChatGPT refines; the faster tiers use more of the plan's usage. */
enum class OpenAiSpeed(val label: String) {
    Standard("Standard"),
    Fast("Fast"),
    /** Only for models [app.speecher.protocol.modelSupportsUltrafast] names; Fast on the rest. */
    Ultrafast("Ultrafast"),
}
