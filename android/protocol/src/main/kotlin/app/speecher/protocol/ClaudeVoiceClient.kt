package app.speecher.protocol

import java.util.concurrent.ScheduledFuture
import okhttp3.HttpUrl.Companion.toHttpUrl

/** Claude Code's own no-data timeout (docs/research/0002). */
private const val QUIET_MILLIS = 1_500L

/** A last chunk that comes with the silence before it is no reason to keep the person waiting. */
private const val MOST_BEHIND_NANOS = 400_000_000L

/** The silence that ends a sentence, as 16 kHz PCM16. */
private const val ENDPOINTING_BYTES = CLAUDE_ENDPOINTING_MS * 32L

class ClaudeVoiceClient(
    private val transport: WebSocketTransport,
    token: String,
    vocabulary: List<String>,
    language: String,
    private val events: (SpeechEvent) -> Unit,
    endpoint: String = "wss://api.anthropic.com/api/ws/speech_to_text/voice_stream",
    /** The time in nanoseconds, from any start. */
    clock: () -> Long = System::nanoTime,
) : WebSocketTransport.Listener, SpeechClient {
    private val stream =
        StreamLifecycle(
            transport,
            events,
            ::sendPcm,
            {
                behindAtStop = pace.behindNanos > MOST_BEHIND_NANOS
                transport.sendText("{\"type\":\"CloseStream\"}")
            },
            closeTimeoutMillis = 5_000,
        )
    private var lastInterim = ""
    private val pace = HearingPace(clock)
    @Volatile private var sentBytes = 0L
    /**
     * Set as the client asks to close: whether Claude may still be behind on the audio. If so, more
     * sentences may follow the one that answers first, so the stream is over once it closes or
     * [quiet] runs out after one.
     */
    @Volatile private var behindAtStop: Boolean? = null
    private var quiet: ScheduledFuture<*>? = null

    init {
        val httpEndpoint =
            endpoint
                .replaceFirst(Regex("^wss://"), "https://")
                .replaceFirst(Regex("^ws://"), "http://")
        val url =
            httpEndpoint
                .toHttpUrl()
                .newBuilder()
                .apply {
                    claudeVoiceStreamQuery(language).forEach { (key, value) ->
                        addQueryParameter(key, value)
                    }
                }
                .build()
        val headers =
            mutableMapOf(
                "Authorization" to "Bearer $token",
                "User-Agent" to "Claude-Code",
                "x-app" to "cli",
                "anthropic-client-platform" to "linux",
            )
        claudeVoiceKeytermsHeader(vocabulary).takeIf(String::isNotEmpty)?.let {
            headers["x-config-keyterms"] = it
        }
        transport.open(url.toString(), headers, null, this)
        stream.failUnlessLiveWithin(10, "no connect in 10s")
    }

    override fun onOpen() {
        if (stream.ended) return
        transport.sendText("{\"type\":\"KeepAlive\"}")
        stream.repeat(8) { transport.sendText("{\"type\":\"KeepAlive\"}") }
        stream.goLive()
    }

    override fun onText(text: String) {
        if (stream.ended) return
        when (val event = parseClaudeVoiceEvent(text)) {
            is ClaudeVoiceEvent.Working -> {
                val value = event.text.trim().replace(Regex("\\s+"), " ")
                if (value.isNotEmpty()) {
                    if (behindAtStop != null) {
                        quiet?.cancel(false)
                        stream.extendCloseWait()
                    }
                    lastInterim = value
                    events(SpeechEvent.Partial(value))
                }
            }
            is ClaudeVoiceEvent.Endpoint -> {
                val value = event.text.trim().replace(Regex("\\s+"), " ").ifEmpty { lastInterim }
                if (value.isNotEmpty()) events(SpeechEvent.Final(value))
                lastInterim = ""
                when (behindAtStop) {
                    null -> Unit
                    false -> complete()
                    true -> {
                        stream.extendCloseWait()
                        quiet?.cancel(false)
                        quiet = stream.schedule(QUIET_MILLIS, ::complete)
                    }
                }
            }
            is ClaudeVoiceEvent.ServerError -> {
                val authentication = isAuthenticationError(event.summary)
                stream.fail(
                    if (authentication) ProviderFailureKind.Authentication
                    else ProviderFailureKind.Server,
                    event.summary.take(120),
                    retryable = !authentication,
                )
            }
            is ClaudeVoiceEvent.TranscriptError ->
                stream.fail(ProviderFailureKind.Server, event.summary.take(120), retryable = true)
            ClaudeVoiceEvent.Unknown -> Unit
        }
    }

    override fun onFailure(error: Throwable, statusCode: Int?) = stream.onFailure(error, statusCode)

    override fun onClosed(code: Int, reason: String) =
        if (quiet?.isDone == false) stream.complete() else stream.onClosed(code, reason)

    /** All that was sent, but for the silence that ended the sentence, unless Claude is behind. */
    override val answeredBytes: Long
        get() = if (pace.keepsUp) maxOf(sentBytes - ENDPOINTING_BYTES, 0) else 0

    override fun sendAudio(pcm: ByteArray) = stream.sendAudio(pcm)

    private fun sendPcm(pcm: ByteArray) {
        transport.sendBinary(pcm)
        sentBytes += pcm.size
        pace.sent(pcm.size)
    }

    private fun complete() {
        stream.complete()
        transport.close(1000, null)
    }

    override fun stop() {
        if (stream.stop() && !stream.live) stream.failUnlessLiveWithin(5, "no connect in 5s")
    }

    override fun cancel() = stream.cancel()
}
