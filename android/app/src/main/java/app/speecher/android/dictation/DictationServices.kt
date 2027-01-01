package app.speecher.android.dictation

import android.content.Context
import android.text.format.DateFormat
import app.speecher.android.BuildConfig
import app.speecher.android.auth.ApiKey
import app.speecher.android.auth.TokenStore
import app.speecher.android.exposesApiKey
import app.speecher.android.keyedEndpointHttp
import app.speecher.android.lacksLocalNetwork
import app.speecher.android.onLocalNetwork
import app.speecher.android.provider.CleanupProvider
import app.speecher.android.provider.OpenAiSpeed
import app.speecher.android.provider.Provider
import app.speecher.android.provider.SpeechProvider
import app.speecher.android.provider.oauth
import app.speecher.android.provider.speech
import app.speecher.android.provider.takesKeyTerms
import app.speecher.android.provider.transcribesAfterStop
import app.speecher.android.settings.SpeecherSettings
import app.speecher.android.sharedHttp
import app.speecher.protocol.AI_CODE_BASE
import app.speecher.protocol.CLOUD_CODE_BASE
import app.speecher.protocol.Cancellation
import app.speecher.protocol.ClaudeVoiceClient
import app.speecher.protocol.CleanupStrength
import app.speecher.protocol.CodexDictationClient
import app.speecher.protocol.GeminiModel
import app.speecher.protocol.OAuthTokens
import app.speecher.protocol.ProviderFailure
import app.speecher.protocol.ProviderFailureKind
import app.speecher.protocol.RefinementContext
import app.speecher.protocol.Replacement
import app.speecher.protocol.SpeechClient
import app.speecher.protocol.SpeechEvent
import app.speecher.protocol.SpeechUploadClient
import app.speecher.protocol.cloudSpeechUpload
import app.speecher.protocol.endpointSpeechUpload
import app.speecher.protocol.geminiModelRequest
import app.speecher.protocol.modelSupportsUltrafast
import app.speecher.protocol.refineTranscript
import app.speecher.protocol.refinementVocabulary
import app.speecher.protocol.speechTerms
import app.speecher.protocol.transcribeRecording
import app.speecher.protocol.transcribeSpeech
import app.speecher.protocol.transcribeWithAstra
import app.speecher.protocol.transcribeWithGemini
import app.speecher.protocol.webSocketTransport
import app.speecher.protocol.withLearnedCorrections
import app.speecher.protocol.withVariablesFilled
import java.io.InputStream
import java.util.Date
import java.util.concurrent.ConcurrentHashMap
import java.util.concurrent.atomic.AtomicBoolean

/**
 * Whether fast mode is still worth asking each provider for. Cleared for the rest of the process
 * once a fast request fails and the standard-speed retry succeeds, as the desktop does.
 */
private val fastModeAvailable = Provider.entries.associateWith { AtomicBoolean(true) }

/** The same for ChatGPT's ultrafast tier, so its refusal leaves Fast alone. */
private val ultrafastAvailable = AtomicBoolean(true)

/** [transcribe] is the batch speech-to-text endpoint, for the providers that have one. */
private data class Endpoints(
    val speech: String,
    val refinement: String,
    val transcribe: String? = null,
)

/**
 * What a dictation asks of the person's speech and cleanup services, with [settings], for [target],
 * read as it changes.
 */
class DictationServices(
    private val context: Context,
    private val settings: SpeecherSettings,
    private val store: TokenStore = TokenStore(context),
    /** Whether what is heard may be on disk, however briefly. */
    private val mayWrite: () -> Boolean,
    private val target: () -> TargetApp?,
) {
    private val http = sharedHttp
    private val fake = BuildConfig.FAKE_SPEECH_BASE.takeIf(String::isNotEmpty)
    private val endpoints =
        if (fake == null)
            mapOf(
                Provider.Claude to
                    Endpoints(
                        "wss://api.anthropic.com/api/ws/speech_to_text/voice_stream",
                        "https://api.anthropic.com/v1",
                    ),
                Provider.ChatGpt to
                    Endpoints(
                        "wss://chatgpt.com/backend-api/dictation/stream",
                        "https://chatgpt.com/backend-api/codex",
                        "https://chatgpt.com/backend-api/transcribe",
                    ),
                Provider.Gemini to Endpoints(AI_CODE_BASE, CLOUD_CODE_BASE),
            )
        else
            mapOf(
                Provider.Claude to
                    Endpoints("$fake/api/ws/speech_to_text/voice_stream", "$fake/v1"),
                Provider.ChatGpt to
                    Endpoints(
                        "$fake/backend-api/dictation/stream",
                        "$fake/v1",
                        "$fake/backend-api/transcribe",
                    ),
                Provider.Gemini to Endpoints(fake, fake),
            )

    /**
     * The replacement step's rules: the user's own, {date} and {time} as the phone shows them now,
     * then the learned corrections for the target app.
     */
    fun replacements(): List<Replacement> {
        val now = Date()
        return withLearnedCorrections(
            withVariablesFilled(
                settings.replacements,
                DateFormat.getDateFormat(context).format(now),
                DateFormat.getTimeFormat(context).format(now),
            ),
            settings.learnedCorrections,
            target()?.packageName.orEmpty(),
            settings.vocabulary,
            writingProfile(settings, target()),
        )
    }

    /** The sign-in each account's latest request went out with, the one a rejection ends. */
    private val usedSignIns = ConcurrentHashMap<Provider, OAuthTokens>()

    private fun token(account: Provider) =
        (store.validTokens(account.oauth, http)
                ?: throw ProviderFailure(ProviderFailureKind.Unavailable, "Not signed in"))
            .also { usedSignIns[account] = it }

    private fun refineWithAccount(
        account: Provider,
        raw: String,
        context: RefinementContext,
        cancellation: Cancellation,
        onRefined: (String) -> Unit,
    ): String {
        val tokens = token(account)
        val choice = settings.refinement(account)
        val (model, effort) =
            if (account == Provider.Gemini)
                geminiModelRequest(choice.model, listedGeminiModels()).let {
                    it.id to it.thinkingLevel
                }
            else choice.model to choice.effort
        val ultrafast =
            account == Provider.ChatGpt &&
                settings.chatGptSpeed == OpenAiSpeed.Ultrafast &&
                modelSupportsUltrafast(model)
        return refineTranscript(
                http,
                account.oauth,
                tokens,
                raw,
                refinementVocabulary(
                    settings.vocabulary,
                    context.profile,
                    settings.learnedCorrections,
                ),
                model,
                effort,
                context,
                endpoints.getValue(account).refinement,
                (if (ultrafast) ultrafastAvailable else fastModeAvailable.getValue(account))
                    .takeIf { settings.fastMode(account) },
                ultrafast,
                onRefined,
                cancellation,
            )
            .also { store.clearSessionEnded(account.oauth) }
    }

    /** The account's models, asked for when they aren't known yet; empty when it can't say. */
    private fun listedGeminiModels(): List<GeminiModel> =
        store.geminiModels().ifEmpty {
            runCatching { store.refreshGeminiModels(http) }.getOrDefault(emptyList())
        }

    fun cleanUp(
        selected: CleanupProvider,
        raw: String,
        context: RefinementContext,
        cancellation: Cancellation,
        onRefined: (String) -> Unit,
    ): String? =
        // A profile set to no cleanup calls no provider: a dictation goes in as heard, as the
        // desktop does, and an edit fails.
        if (context.style == CleanupStrength.None) null
        // Each cleanup provider's client; a new provider adds its branch here.
        else
            when (selected) {
                CleanupProvider.ChatGpt,
                CleanupProvider.Claude,
                CleanupProvider.Gemini ->
                    refineWithAccount(selected.account, raw, context, cancellation, onRefined)
            }

    /** Opens a speech stream; throws [CannotListen] where [selected] can't. */
    fun connect(selected: SpeechProvider, onEvent: (SpeechEvent) -> Unit): SpeechClient {
        spokenLanguageMismatch(selected, settings.spokenLanguage)?.let {
            throw CannotListen(it)
        }
        val account = selected.account
        val events = { event: SpeechEvent ->
            if (account != null && (event == SpeechEvent.Connected || event is SpeechEvent.Final))
                store.clearSessionEnded(account.oauth)
            // The words so far can go in all the same, with no failure to show.
            if (event is SpeechEvent.Failed)
                endRejectedSession(FailureReason.Speech(selected, event.kind))
            onEvent(event)
        }
        val terms =
            if (!selected.takesKeyTerms) emptyList()
            else
                speechTerms(
                    settings.vocabulary,
                    writingProfile(settings, target()),
                    settings.learnedCorrections,
                )
        // Each speech provider's client; a new provider adds its branch here.
        return when (selected) {
            SpeechProvider.Claude -> {
                val endpoint = endpoints.getValue(Provider.Claude).speech
                ClaudeVoiceClient(
                    webSocketTransport(endpoint),
                    token(Provider.Claude).accessToken,
                    terms,
                    settings.spokenLanguage,
                    events,
                    endpoint,
                )
            }
            SpeechProvider.ChatGpt -> {
                val endpoint = endpoints.getValue(Provider.ChatGpt).speech
                CodexDictationClient(
                    webSocketTransport(endpoint),
                    token(Provider.ChatGpt).accessToken,
                    settings.spokenLanguage,
                    events,
                    endpoint,
                )
            }
            SpeechProvider.ChatGptAstra -> {
                // Fails now when signed out. The upload asks again, as this one may expire by then.
                token(Provider.ChatGpt)
                SpeechUploadClient(context.cacheDir, events, mayWrite) { audio, cancellation, _ ->
                    transcribeWithAstra(
                        token(Provider.ChatGpt),
                        audio,
                        terms,
                        settings.spokenLanguage,
                        endpoints.getValue(Provider.ChatGpt).refinement,
                        cancellation,
                    )
                }
            }
            SpeechProvider.Gemini -> {
                // As for Astra.
                token(Provider.Gemini)
                SpeechUploadClient(context.cacheDir, events, mayWrite) { audio, cancellation, _ ->
                    transcribeWithGemini(
                        http,
                        token(Provider.Gemini),
                        audio,
                        terms,
                        settings.spokenLanguage,
                        endpoints.getValue(Provider.Gemini).speech,
                        cancellation,
                    )
                }
            }
            SpeechProvider.Endpoint -> {
                if (settings.speechEndpoint.server.isEmpty())
                    throw ProviderFailure(ProviderFailureKind.Unavailable, "No server URL")
                if (lacksLocalNetwork(context) && onLocalNetwork(settings.speechEndpoint.server))
                    throw CannotListen(FailureReason.LocalNetworkDenied)
                val key = store.apiKey(ApiKey.SpeechEndpoint)
                if (exposesApiKey(settings.speechEndpoint.server, key))
                    throw ProviderFailure(
                        ProviderFailureKind.Unavailable,
                        "API key over plain http",
                    )
                SpeechUploadClient(
                    keyedEndpointHttp(http, settings.speechEndpoint.server, key),
                    endpointSpeechUpload(
                        settings.speechEndpoint,
                        key,
                        terms.joinToString(", "),
                        settings.spokenLanguage,
                    ),
                    context.cacheDir,
                    events,
                    mayWrite = mayWrite,
                )
            }
            is SpeechProvider.Cloud ->
                SpeechUploadClient(
                    http,
                    cloudSpeechUpload(
                        selected.service,
                        settings.cloudSpeech(selected.service),
                        store.apiKey(ApiKey.CloudSpeech(selected.service)),
                        terms,
                        settings.spokenLanguage,
                    ),
                    context.cacheDir,
                    events,
                    mayWrite = mayWrite,
                )
        }
    }

    /** ChatGPT's batch pass over 16 kHz mono PCM16, for [secondPass], or null when it is off. */
    val transcribeBatch: ((ByteArray, Cancellation) -> String)? =
        if (settings.transcribePassEnabled)
            { pcm, cancellation ->
                transcribeSpeech(
                    token(Provider.ChatGpt).accessToken,
                    pcm,
                    endpoints.getValue(Provider.ChatGpt).transcribe!!,
                    cancellation,
                )
            }
        else null

    /** The words of a whole recording, the 16 kHz mono PCM16 [audio] opens, blocking until then. */
    fun transcribe(
        selected: SpeechProvider,
        audio: () -> InputStream,
        cancellation: Cancellation,
    ): String =
        transcribeRecording(audio, selected.transcribesAfterStop, cancellation) {
            connect(selected, it)
        }

    /**
     * Ends the sign-in [reason] says a service rejected, the opposite of the clearSessionEnded
     * calls above. A turned-down refresh sent no request, and validTokens ended its session
     * already.
     */
    fun endRejectedSession(reason: FailureReason) {
        if (
            reason !is FailureReason.ProviderFailed ||
                reason.kind != ProviderFailureKind.Authentication
        )
            return
        reason.account?.let { account ->
            usedSignIns[account]?.let { store.endSession(account.oauth, it) }
        }
    }
}
