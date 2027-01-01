package app.speecher.android.auth

import app.speecher.android.provider.Provider
import app.speecher.protocol.GeminiModel
import app.speecher.protocol.OAuthProvider
import app.speecher.protocol.OAuthTokens
import app.speecher.protocol.ProviderFailure
import app.speecher.protocol.ProviderFailureKind
import app.speecher.protocol.SignInSource
import java.io.IOException
import java.util.concurrent.CountDownLatch
import java.util.concurrent.Executors
import java.util.concurrent.Future
import java.util.concurrent.FutureTask
import java.util.concurrent.Semaphore
import java.util.concurrent.TimeUnit
import java.util.concurrent.atomic.AtomicInteger
import javax.crypto.KeyGenerator
import okhttp3.OkHttpClient
import okhttp3.Protocol
import okhttp3.Response
import okhttp3.ResponseBody.Companion.toResponseBody
import org.junit.After
import org.junit.Assert.assertEquals
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Test
import org.junit.runner.RunWith
import org.robolectric.RobolectricTestRunner
import org.robolectric.RuntimeEnvironment

@RunWith(RobolectricTestRunner::class)
class TokenRefreshTest {
    private val app = RuntimeEnvironment.getApplication()
    // Robolectric has no Android Keystore, so every store here shares a plain AES key.
    private val key = KeyGenerator.getInstance("AES").generateKey()
    private val expired = OAuthTokens("old access", "old refresh", "id", 0, "scope")
    private val requests = AtomicInteger()
    /** A permit for each request the token endpoint received. */
    private val requested = Semaphore(0)
    private val threads = Executors.newCachedThreadPool()

    @After
    fun stopThreads() {
        threads.shutdownNow()
    }

    /** A token endpoint that answers [status] and [body] once [answer] opens. */
    private fun tokenEndpoint(
        answer: CountDownLatch,
        status: Int = 200,
        body: String = """{"access_token":"new access","expires_in":3600}""",
    ) =
        OkHttpClient.Builder()
            .addInterceptor { chain ->
                requests.incrementAndGet()
                requested.release()
                answer.await(5, TimeUnit.SECONDS)
                Response.Builder()
                    .request(chain.request())
                    .protocol(Protocol.HTTP_1_1)
                    .code(status)
                    .message("")
                    .body(body.toResponseBody())
                    .build()
            }
            .build()

    /** Refreshes the saved Claude sign-in on another thread, its request held until [answer]. */
    private fun refresh(store: TokenStore, answer: CountDownLatch): Future<OAuthTokens?> =
        threads.submit<OAuthTokens?> {
            store.validTokens(OAuthProvider.Claude, tokenEndpoint(answer))
        }

    private fun store() = TokenStore(app, lazyOf(key))

    /** Waits for the token endpoint's next request. */
    private fun awaitRequest() = assertTrue(requested.tryAcquire(5, TimeUnit.SECONDS))

    @Test
    fun `a refresh that ends after a sign-out or a new sign-in keeps that change`() {
        val store = store()
        store.save(OAuthProvider.Claude, expired)
        val signOut = CountDownLatch(1)
        val signedOut = refresh(store, signOut)
        awaitRequest()
        store.signOut(OAuthProvider.Claude)
        signOut.countDown()
        assertNull(signedOut.get(5, TimeUnit.SECONDS))
        assertNull(store.load(OAuthProvider.Claude))

        store.save(OAuthProvider.Claude, expired)
        val signIn = CountDownLatch(1)
        val replaced = refresh(store, signIn)
        awaitRequest()
        val newer = OAuthTokens("newer access", "newer refresh", "id", Long.MAX_VALUE, "scope")
        store.save(OAuthProvider.Claude, newer)
        signIn.countDown()
        assertEquals(newer, replaced.get(5, TimeUnit.SECONDS))
        assertEquals(newer, store.load(OAuthProvider.Claude))
    }

    @Test
    fun `stores refresh a provider one at a time, so its refresh token is spent once`() {
        store().save(OAuthProvider.Claude, expired)
        val answer = CountDownLatch(1)
        val first = refresh(store(), answer)
        awaitRequest()
        val second = FutureTask { store().validTokens(OAuthProvider.Claude, tokenEndpoint(answer)) }
        val worker = Thread(second).apply { start() }
        // Waiting on the first store's refresh, rather than not started yet.
        val deadline = System.nanoTime() + TimeUnit.SECONDS.toNanos(5)
        while (worker.state != Thread.State.BLOCKED) {
            assertTrue(System.nanoTime() < deadline)
            Thread.sleep(10)
        }
        answer.countDown()
        assertEquals("new access", first.get(5, TimeUnit.SECONDS)?.accessToken)
        assertEquals("new access", second.get(5, TimeUnit.SECONDS)?.accessToken)
        assertEquals(1, requests.get())
    }

    @Test
    fun `tokens are refreshed as early as each provider's own tool does`() {
        val store = store()
        val minute = 60_000
        val refreshed =
            listOf(
                    OAuthProvider.Claude to 4,
                    OAuthProvider.Claude to 6,
                    OAuthProvider.ChatGpt to 4,
                    OAuthProvider.ChatGpt to 6,
                    OAuthProvider.Gemini to 29,
                    OAuthProvider.Gemini to 31,
                )
                .map { (provider, minutes) ->
                    val expiry = System.currentTimeMillis() + minutes * minute
                    store.save(
                        provider,
                        expired.copy(expiresAtMillis = expiry, projectId = "project"),
                    )
                    store.validTokens(provider, tokenEndpoint(CountDownLatch(0)))?.accessToken
                }
        val (new, old) = "new access" to "old access"
        assertEquals(listOf(new, old, new, old, new, old), refreshed)
    }

    @Test
    fun `an account file is kept whole for the provider it is for`() {
        val store = store()
        val file =
            """{"type":"antigravity","access_token":"access","refresh_token":"refresh",
            "expired":"2100-01-01T00:00:00Z","project_id":"my-project","oauth_client":"consumer"}"""
        assertEquals(Provider.Gemini, importAccountFile(file, store))
        assertEquals(
            OAuthTokens(
                "access",
                "refresh",
                "",
                4_102_444_800_000,
                "",
                SignInSource.CliProxyApi,
                projectId = "my-project",
                unifiedClient = false,
            ),
            store().load(OAuthProvider.Gemini),
        )
    }

    @Test
    fun `a Gemini account's project and models are found once and go with its sign-in`() {
        val store = store()
        store.save(OAuthProvider.Gemini, expired.copy(expiresAtMillis = Long.MAX_VALUE))
        val asked = mutableListOf<String>()
        val google =
            OkHttpClient.Builder()
                .addInterceptor { chain ->
                    val path = chain.request().url.encodedPath
                    asked += path
                    val body =
                        if (path == "/v1internal:loadCodeAssist")
                            """{"cloudaicompanionProject":"projects/found"}"""
                        else """{"models":{"gemini-a":{"displayName":"Gemini A"}}}"""
                    Response.Builder()
                        .request(chain.request())
                        .protocol(Protocol.HTTP_1_1)
                        .code(200)
                        .message("")
                        .body(body.toResponseBody())
                        .build()
                }
                .build()
        store.refreshGeminiModels(google)
        assertEquals("found", store.validTokens(OAuthProvider.Gemini, google)?.projectId)
        assertEquals(
            listOf("/v1internal:loadCodeAssist", "/v1internal:fetchAvailableModels"),
            asked,
        )
        assertEquals(listOf(GeminiModel("gemini-a", "Gemini A")), store.geminiModels())
        store.signOut(OAuthProvider.Gemini)
        assertEquals(emptyList<GeminiModel>(), store.geminiModels())
    }

    private val revoked = """{"error":"invalid_grant"}"""

    /** How asking for tokens fails when the token endpoint answers [status] and [body]. */
    private fun failure(store: TokenStore, status: Int, body: String): ProviderFailureKind? =
        try {
            store.validTokens(
                OAuthProvider.ChatGpt,
                tokenEndpoint(CountDownLatch(0), status, body),
            )
            null
        } catch (failure: ProviderFailure) {
            failure.kind
        }

    @Test
    fun `only a refresh turned down for its grant or with 401 ends the session`() {
        val store = store()
        val outcomes =
            listOf(400 to revoked, 401 to "{}", 400 to """{"error":"invalid_request"}""", 500 to "")
                .map { (status, body) ->
                    store.save(OAuthProvider.ChatGpt, expired)
                    failure(store, status, body) to (Provider.ChatGpt in store.sessionEnded())
                }
        assertEquals(
            listOf(
                ProviderFailureKind.Authentication to true,
                ProviderFailureKind.Authentication to true,
                ProviderFailureKind.Unavailable to false,
                ProviderFailureKind.Server to false,
            ),
            outcomes,
        )
    }

    @Test
    fun `a token that still works outlives a refresh that fails early`() {
        val store = store()
        val working = expired.copy(expiresAtMillis = System.currentTimeMillis() + 120_000)
        store.save(OAuthProvider.ChatGpt, working)
        val offline = OkHttpClient.Builder().addInterceptor { throw IOException("offline") }.build()
        val refused = tokenEndpoint(CountDownLatch(0), 400, revoked)
        assertEquals(working, store.validTokens(OAuthProvider.ChatGpt, refused))
        assertEquals(working, store.validTokens(OAuthProvider.ChatGpt, offline))
        assertEquals(emptySet<Provider>(), store.sessionEnded())
    }

    @Test
    fun `a sign-in without a refresh token is used until it runs out, never refreshed`() {
        val store = store()
        val working =
            expired.copy(
                refreshToken = "",
                expiresAtMillis = System.currentTimeMillis() + 120_000,
            )
        store.save(OAuthProvider.ChatGpt, working)
        val endpoint = tokenEndpoint(CountDownLatch(0), 400, revoked)
        assertEquals(working, store.validTokens(OAuthProvider.ChatGpt, endpoint))
        store.save(OAuthProvider.ChatGpt, expired.copy(refreshToken = ""))
        assertEquals(ProviderFailureKind.Unavailable, failure(store, 400, revoked))
        assertEquals(0, requests.get())
        assertEquals(emptySet<Provider>(), store.sessionEnded())
    }
}
