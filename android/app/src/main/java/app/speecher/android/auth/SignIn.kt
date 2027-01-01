package app.speecher.android.auth

import android.app.Activity
import android.app.Application
import android.content.Context
import android.net.Uri
import android.os.Handler
import android.os.Looper
import androidx.browser.customtabs.CustomTabsIntent
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.setValue
import androidx.core.content.edit
import androidx.core.net.toUri
import androidx.lifecycle.AndroidViewModel
import app.speecher.android.provider.Provider
import app.speecher.android.provider.label
import app.speecher.android.provider.oauth
import app.speecher.android.sharedExecutor
import app.speecher.android.sharedHttp
import app.speecher.protocol.OAuthAttempt
import app.speecher.protocol.OAuthProvider
import app.speecher.protocol.OAuthTokens
import app.speecher.protocol.cliProxyAccount
import app.speecher.protocol.exchangeTokens
import app.speecher.protocol.geminiProject
import app.speecher.protocol.oauthAttempt
import app.speecher.protocol.oauthCallback
import app.speecher.protocol.oauthRedirect
import app.speecher.protocol.pastedCode
import app.speecher.protocol.restoredAttempt
import java.io.IOException
import java.net.InetAddress
import java.net.InetSocketAddress
import java.net.Socket
import java.net.SocketTimeoutException
import java.nio.channels.SelectionKey
import java.nio.channels.Selector
import java.nio.channels.ServerSocketChannel
import java.util.concurrent.CountDownLatch
import okhttp3.OkHttpClient
import okio.buffer
import okio.source

/**
 * Owns one browser sign-in attempt, persisted so a pasted callback survives the app being killed.
 * Its tokens are exchanged over [http] and saved in [tokenStore]; [accepted] runs on the listener's
 * thread each time it accepts a connection from this device.
 */
class SignIn(
    context: Context,
    private val http: OkHttpClient = sharedHttp,
    private val tokenStore: TokenStore = TokenStore(context),
    private val accepted: () -> Unit = {},
) : AutoCloseable {
    private val pending = context.getSharedPreferences("pending-signin", Context.MODE_PRIVATE)
    private val main = Handler(Looper.getMainLooper())
    @Volatile private var listener: LoopbackListener? = null
    private var listenerClosed: CountDownLatch? = null
    @Volatile private var attempt: OAuthAttempt? = restoredPending()
    private var provider: OAuthProvider? = restoredProvider().takeIf { attempt != null }
    /**
     * The attempt whose code is being exchanged, from the browser's redirect or a paste: a code
     * works once, so each attempt exchanges once.
     */
    private var exchanging: OAuthAttempt? = null
    @Volatile private var sequence = 0

    /** The provider of a sign-in still waiting for its code, restored after the app was killed. */
    val pendingProvider: OAuthProvider?
        get() = provider

    /** [label] names the provider on the page the browser shows once the redirect arrives. */
    fun start(
        provider: OAuthProvider,
        label: String,
        result: (Result<OAuthTokens>) -> Unit,
    ): OAuthAttempt {
        val id = replaceAttempt()
        val previous = listenerClosed
        val closed = CountDownLatch(1)
        listenerClosed = closed
        val current = oauthAttempt(provider)
        this.provider = provider
        attempt = current
        pending.edit(commit = true) {
            putString("provider", provider.name)
            // The verifier is what turns a code into tokens, so it is kept like them.
            putString("verifier", tokenStore.encrypt(current.verifier))
            putString("state", current.state)
        }
        sharedExecutor.execute {
            try {
                previous?.await()
                if (id != sequence) return@execute
                val outcome = runCatching {
                    val port = oauthRedirect(provider).toUri().port
                    val deadline = System.currentTimeMillis() + 180_000
                    LoopbackListener(port).use { socket ->
                        synchronized(this) {
                            if (id != sequence) {
                                socket.close()
                                error("Sign-in attempt was replaced")
                            }
                            listener = socket
                        }
                        while (System.currentTimeMillis() < deadline && socket.isOpen) {
                            val client =
                                socket.accept(
                                    (deadline - System.currentTimeMillis()).coerceAtLeast(1),
                                ) ?: continue
                            client.use {
                                accepted()
                                it.soTimeout = 2_000
                                val requestLine =
                                    try {
                                        it.getInputStream().bufferedReader().readLine()
                                    } catch (_: SocketTimeoutException) {
                                        null
                                    }
                                val target = requestLine?.split(' ')?.getOrNull(1)
                                val uri = runCatching { target?.toUri() }.getOrNull()
                                val code = runCatching {
                                    oauthCallback(
                                        provider,
                                        current,
                                        uri?.path.orEmpty(),
                                        uri?.encodedQuery.orEmpty(),
                                    )
                                }
                                    .getOrNull()
                                if (code == null) {
                                    respond(it, label, false)
                                    continue
                                }
                                // A pasted code got there first, or a newer attempt replaced this
                                // one.
                                if (!claimExchange(current)) {
                                    respond(it, label, false)
                                    error("Sign-in attempt was replaced")
                                }
                                val exchange = runCatching { exchange(id, provider, current, code) }
                                respond(it, label, exchange.isSuccess)
                                return@runCatching exchange.getOrThrow()
                            }
                        }
                        error("Sign-in callback timed out")
                    }
                }
                main.post {
                    if (id == sequence) {
                        listener = null
                        result(outcome)
                    }
                }
            } finally {
                closed.countDown()
            }
        }
        return current
    }

    /**
     * Finishes the attempt with the code the person pasted. A paste while the attempt's code is
     * being exchanged, pasted or from the browser, does nothing, and a newer attempt replaces this
     * one's result.
     */
    fun completePastedCode(pasted: String, result: (Result<OAuthTokens>) -> Unit) {
        val current = requireNotNull(attempt) { "No sign-in in progress. Tap Sign in first." }
        val forProvider = requireNotNull(provider) { "No sign-in in progress. Tap Sign in first." }
        if (!claimExchange(current)) return
        val id = replaceAttempt()
        sharedExecutor.execute {
            val outcome = runCatching {
                exchange(id, forProvider, current, pastedCode(current, pasted))
            }
            main.post { if (id == sequence) result(outcome) }
        }
    }

    /** Forgets the attempt, so one that ended, however it ended, isn't restored after a restart. */
    fun clearPending() {
        attempt = null
        provider = null
        pending.edit(commit = true) { clear() }
    }

    /** The saved attempt; null when there is none, or its verifier can no longer be decrypted. */
    private fun restoredPending(): OAuthAttempt? {
        val verifier =
            pending.getString("verifier", null)?.let {
                runCatching { tokenStore.decrypt(it) }.getOrNull()
            } ?: return null
        val state = pending.getString("state", null) ?: return null
        return restoredAttempt(verifier, state)
    }

    private fun restoredProvider(): OAuthProvider? =
        pending.getString("provider", null)?.let { name ->
            OAuthProvider.entries.firstOrNull { it.name == name }
        }

    /**
     * Exchanges [code] for attempt [id]'s tokens and saves them, unless a newer attempt replaced it
     * meanwhile: that one's sign-in and pending state stay as they are.
     */
    private fun exchange(
        id: Int,
        provider: OAuthProvider,
        attempt: OAuthAttempt,
        code: String,
    ): OAuthTokens {
        val exchanged = exchangeTokens(http, provider, attempt, code)
        val saved =
            if (provider == OAuthProvider.Gemini)
                exchanged.copy(projectId = geminiProject(http, exchanged))
            else exchanged
        synchronized(this) {
            check(id == sequence) { "Sign-in attempt was replaced" }
            tokenStore.save(provider, saved)
            pending.edit(commit = true) { clear() }
        }
        return saved
    }

    private fun respond(client: Socket, label: String, success: Boolean) {
        val status = if (success) "200 OK" else "400 Bad Request"
        client
            .getOutputStream()
            .write(
                ("HTTP/1.1 $status\r\nContent-Type: text/html; charset=utf-8\r\n" +
                        "Connection: close\r\n\r\n${signInPage(label, success)}")
                    .toByteArray(),
            )
    }

    /**
     * Claims [attempt]'s one exchange; false when it was claimed already, or a newer attempt
     * replaced it, as when a stale browser callback arrives.
     */
    @Synchronized
    private fun claimExchange(attempt: OAuthAttempt): Boolean {
        if (attempt !== this.attempt || exchanging === attempt) return false
        exchanging = attempt
        return true
    }

    /**
     * Ends the current attempt's listener and returns the id of the attempt that replaces it. Under
     * the lock that binding a listener and saving an exchange's result check the id under.
     */
    @Synchronized
    private fun replaceAttempt(): Int {
        listener?.close()
        listener = null
        return ++sequence
    }

    override fun close() {
        replaceAttempt()
    }
}

/**
 * Listens for the sign-in redirect on [port] of both loopback addresses, as the browser may resolve
 * `localhost` to either, so nothing off the device can connect or hold the one queued connection.
 * Closing it from another thread ends a waiting [accept].
 */
private class LoopbackListener(port: Int) : AutoCloseable {
    private val selector = Selector.open()
    private val channels = mutableListOf<ServerSocketChannel>()

    init {
        try {
            listen(InetAddress.getByName("127.0.0.1"), port)
        } catch (error: IOException) {
            close()
            throw error
        }
        // Some network stacks have no IPv6; the browser then uses 127.0.0.1. Another app holding
        // ::1 could only stall the sign-in: its code is useless without this attempt's verifier.
        val _ = runCatching { listen(InetAddress.getByName("::1"), port) }
    }

    val isOpen: Boolean
        get() = selector.isOpen

    /** The next connection, blocking; null when none came within [timeoutMillis]. */
    fun accept(timeoutMillis: Long): Socket? {
        selector.select(timeoutMillis)
        val key = selector.selectedKeys().firstOrNull() ?: return null
        selector.selectedKeys().remove(key)
        val client = (key.channel() as ServerSocketChannel).accept() ?: return null
        return client.apply { configureBlocking(true) }.socket()
    }

    private fun listen(address: InetAddress, port: Int) {
        val channel = ServerSocketChannel.open()
        try {
            channel.bind(InetSocketAddress(address, port), 1)
            channel.configureBlocking(false)
            channel.register(selector, SelectionKey.OP_ACCEPT)
        } catch (error: IOException) {
            channel.close()
            throw error
        }
        channels += channel
    }

    override fun close() {
        selector.close()
        channels.forEach { it.close() }
    }
}

/**
 * The page the browser shows after the redirect to Speecher's loopback listener. Custom Tabs
 * usually ignore `window.close()`, so the page also says how to leave.
 */
internal fun signInPage(provider: String, success: Boolean): String {
    val message =
        if (success)
            "<h1>Signed in to $provider</h1><p>You can close this tab. It closes in 5 seconds.</p>" +
                "<p>Tap the X in the top-left corner to go back to Speecher.</p>" +
                "<script>setTimeout(() => window.close(), 5000)</script>"
        else "<h1>Sign-in didn't complete</h1><p>Go back to Speecher and try again.</p>"
    // The app icon's geometry, from packaging/io.github.firemonster612.speecher.svg.
    val mark =
        """<svg viewBox="0 0 128 128" width="72" height="72" aria-hidden="true">""" +
            """<rect width="128" height="128" rx="28" fill="#1f1f1f"/>""" +
            """<rect x="26" y="36" width="76" height="56" rx="28" fill="#f2f0e6"/>""" +
            """<rect x="43" y="52" width="7" height="24" rx="3.5" fill="#202020"/>""" +
            """<rect x="56" y="44" width="7" height="40" rx="3.5" fill="#202020"/>""" +
            """<rect x="69" y="48" width="7" height="32" rx="3.5" fill="#202020"/>""" +
            """<rect x="82" y="56" width="7" height="16" rx="3.5" fill="#202020"/></svg>"""
    return """<!doctype html><html><head><meta charset="utf-8">""" +
        """<meta name="viewport" content="width=device-width, initial-scale=1">""" +
        "<title>Speecher</title><style>" +
        ":root{color-scheme:light dark}" +
        "body{margin:0;padding:48px 24px;font:18px/1.5 system-ui,sans-serif;text-align:center;" +
        "background:#faf9f4;color:#1c1b18}" +
        "h1{font-size:28px;line-height:1.25;margin:24px 0 16px}p{margin:8px 0;color:#5f5c53}" +
        "@media (prefers-color-scheme:dark){body{background:#131312;color:#e6e4da}" +
        "p{color:#bab7ab}}" +
        "</style></head><body>$mark$message</body></html>"
}

/**
 * Saves the sign-in a CLI Proxy API account file, its [text], holds, and returns whose it is.
 * Throws [IllegalArgumentException], saying why, when it holds none.
 */
internal fun importAccountFile(text: String, store: TokenStore): Provider {
    val (owner, tokens) = cliProxyAccount(text)
    store.save(owner, tokens)
    return Provider.entries.first { it.oauth == owner }
}

private const val MOST_ACCOUNT_FILE_BYTES = 1_000_000L

/**
 * The sign-in attempt the screens show. While one waits in the browser, [SignInListenerService]
 * keeps the process from being frozen; every way the attempt ends stops it.
 */
class SignInViewModel(application: Application) : AndroidViewModel(application) {
    private val tokens = TokenStore(application)
    private val signIn = SignIn(application, tokenStore = tokens)
    private val main = Handler(Looper.getMainLooper())
    var activeProvider by mutableStateOf<Provider?>(null)
        private set

    var error by mutableStateOf<String?>(null)
        private set

    fun start(activity: Activity, provider: Provider) {
        activeProvider = provider
        error = null
        // Before the browser covers us: Android only lets a foreground app start the service.
        SignInListenerService.start(activity, provider, ::timedOut)
        val attempt = signIn.start(provider.oauth, provider.label, ::finish)
        CustomTabsIntent.Builder()
            .build()
            .launchUrl(activity, attempt.authorizeUrl.toString().toUri())
    }

    /**
     * After the app was killed mid-sign-in, bring back the paste field for the pending provider. An
     * attempt for an account in [working] is one an earlier release left behind, so it is dropped.
     */
    fun restore(working: Set<Provider>) {
        if (activeProvider != null) return
        val pending =
            signIn.pendingProvider?.let { pending ->
                Provider.entries.firstOrNull { it.oauth == pending }
            }
        if (pending in working) signIn.clearPending() else activeProvider = pending
    }

    fun paste(pasted: String) {
        signIn.completePastedCode(pasted, ::finish)
    }

    /** Signs in to [provider] with the CLI Proxy API account file [uri]. */
    fun importAccount(uri: Uri) {
        error = null
        sharedExecutor.execute {
            val imported = runCatching { importAccountFile(readAccountFile(uri), tokens) }
            val failure =
                imported.exceptionOrNull()?.let {
                    if (it is IllegalArgumentException) it.message else "Could not import the file."
                }
            main.post {
                error = failure
                // A browser still open for this account has nothing left to do.
                if (imported.isSuccess && activeProvider == imported.getOrNull()) {
                    signIn.close()
                    end()
                }
            }
        }
    }

    private fun readAccountFile(uri: Uri): String {
        val stream =
            getApplication<Application>().contentResolver.openInputStream(uri)
                ?: throw IOException("no stream for $uri")
        return stream.source().buffer().use {
            // Any file can be picked, so read no more than an account file could be.
            it.request(MOST_ACCOUNT_FILE_BYTES)
            it.buffer.readUtf8()
        }
    }

    private fun timedOut() {
        signIn.close()
        finish(Result.failure(IllegalStateException("Sign-in callback timed out")))
    }

    private fun finish(result: Result<OAuthTokens>) {
        error = result.exceptionOrNull()?.let(::signInErrorMessage)
        end()
    }

    private fun end() {
        SignInListenerService.stop(getApplication())
        signIn.clearPending()
        activeProvider = null
    }

    // Some failures (dropped sockets, cancellations) carry no message; never leave the user with
    // no feedback, and turn the few known technical strings into plain copy.
    private fun signInErrorMessage(cause: Throwable): String {
        val message = cause.message?.trim()
        return when {
            message.isNullOrEmpty() -> "Sign-in didn't complete. Try again."
            message.contains("Address already in use", ignoreCase = true) ->
                "Couldn't start sign-in — another attempt may still be open. Try again in a moment."
            message.contains("timed out", ignoreCase = true) -> "Sign-in timed out. Try again."
            else -> "Sign-in failed: $message"
        }
    }

    override fun onCleared() {
        signIn.close()
        SignInListenerService.stop(getApplication())
    }
}
