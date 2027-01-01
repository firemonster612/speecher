package app.speecher.protocol

import mockwebserver3.MockResponse
import mockwebserver3.MockWebServer
import mockwebserver3.RecordedRequest
import okhttp3.HttpUrl
import okhttp3.OkHttpClient
import org.junit.jupiter.api.Assertions.assertEquals
import org.junit.jupiter.api.Assertions.assertThrows
import org.junit.jupiter.api.Test

class OAuthTest {
    @Test
    fun `Claude authorization uses fixed redirect and PKCE`() {
        val claude = oauthAttempt(OAuthProvider.Claude)
        assertEquals(
            "http://localhost:54545/callback",
            claude.authorizeUrl.queryParameter("redirect_uri"),
        )
        assertEquals("S256", claude.authorizeUrl.queryParameter("code_challenge_method"))
        assertEquals("true", claude.authorizeUrl.queryParameter("code"))
        assertEquals("claude.com/cai/oauth/authorize", claude.authorizeUrl.endpoint())
        assertEquals(
            "org:create_api_key user:profile user:inference user:sessions:claude_code user:mcp_servers user:file_upload",
            claude.authorizeUrl.queryParameter("scope"),
        )
    }

    private fun HttpUrl.endpoint() = host + encodedPath

    @Test
    fun `Gemini authorization is Antigravity's`() {
        val url = oauthAttempt(OAuthProvider.Gemini).authorizeUrl
        assertEquals("accounts.google.com/o/oauth2/v2/auth", url.endpoint())
        assertEquals(
            mapOf(
                "client_id" to
                    "884354919052-36trc1jjb3tguiac32ov6cod268c5blh.apps.googleusercontent.com",
                "response_type" to "code",
                "redirect_uri" to "http://localhost:51121/oauth-callback",
                "scope" to "https://www.googleapis.com/auth/flexible-api",
                "code_challenge_method" to "S256",
                "access_type" to "offline",
                "prompt" to "consent",
            ),
            (url.queryParameterNames - setOf("state", "code_challenge")).associateWith {
                url.queryParameter(it)
            },
        )
    }

    /** What the token endpoint is posted by [block], given [answers] as status to body. */
    private fun posted(
        vararg answers: Pair<Int, String>,
        block: (tokenUrl: String) -> Unit,
    ): List<RecordedRequest> =
        MockWebServer().use { server ->
            answers.forEach { (status, body) ->
                server.enqueue(MockResponse.Builder().code(status).body(body).build())
            }
            server.start()
            block(server.url("/token").toString())
            List(server.requestCount) { server.takeRequest() }
        }

    private fun RecordedRequest.grantBody() =
        body!!.utf8().replace(Regex("client_secret=[^&]+"), "client_secret=<set>")

    private val unified =
        "client_id=884354919052-36trc1jjb3tguiac32ov6cod268c5blh.apps.googleusercontent.com&" +
            "client_secret=<set>"

    private fun scopes(vararg names: String) =
        names.joinToString("+", "scope=") { "https%3A%2F%2Fwww.googleapis.com%2Fauth%2F$it" }

    @Test
    fun `Gemini exchanges its code, then asks for its scopes, without AI Code if refused`() {
        val attempt = oauthAttempt(OAuthProvider.Gemini)
        lateinit var tokens: OAuthTokens
        val requests =
            posted(
                200 to """{"access_token":"a","refresh_token":"r","scope":"narrow"}""",
                403 to """{"error":"admin_policy_enforced"}""",
                200 to """{"access_token":"b","expires_in":3600}""",
            ) {
                tokens =
                    exchangeTokens(
                        OkHttpClient(),
                        OAuthProvider.Gemini,
                        attempt,
                        "code",
                        { 0 },
                        it,
                    )
            }
        val refresh = "grant_type=refresh_token&refresh_token=r&$unified&"
        assertEquals(
            listOf(
                "grant_type=authorization_code&code=code&redirect_uri=http%3A%2F%2Flocalhost%3A51121%2Foauth-callback&client_id=884354919052-36trc1jjb3tguiac32ov6cod268c5blh.apps.googleusercontent.com&code_verifier=${attempt.verifier}&client_secret=<set>",
                refresh +
                    scopes(
                        "cloud-platform",
                        "userinfo.email",
                        "userinfo.profile",
                        "aicode",
                        "cclog",
                        "experimentsandconfigs",
                    ),
                refresh +
                    scopes(
                        "cloud-platform",
                        "userinfo.email",
                        "userinfo.profile",
                        "cclog",
                        "experimentsandconfigs",
                    ),
            ),
            requests.map { it.grantBody() },
        )
        assertEquals("b", tokens.accessToken)
        assertEquals("r", tokens.refreshToken)
        assertEquals(3_600_000, tokens.expiresAtMillis)
    }

    @Test
    fun `Gemini's first client refreshes without scopes`() {
        val tokens = OAuthTokens("a", "r", "", 0, "", unifiedClient = false)
        val client =
            "client_id=1071006060591-tmhssin2h21lcre235vtolojh4g403ep.apps.googleusercontent.com&" +
                "client_secret=<set>"
        val request =
            posted(200 to """{"access_token":"b"}""") {
                    refreshTokens(OkHttpClient(), OAuthProvider.Gemini, tokens, { 0 }, it)
                }
                .single()
        assertEquals("grant_type=refresh_token&refresh_token=r&$client", request.grantBody())
    }

    @Test
    fun `an imported ChatGPT account refreshes as CLI Proxy API does`() {
        val tokens = OAuthTokens("a", "r", "", 0, "", SignInSource.CliProxyApi)
        val request =
            posted(200 to """{"access_token":"b"}""") {
                    refreshTokens(OkHttpClient(), OAuthProvider.ChatGpt, tokens, { 0 }, it)
                }
                .single()
        assertEquals("application/x-www-form-urlencoded", request.headers["Content-Type"])
        assertEquals("application/json", request.headers["Accept"])
        assertEquals(
            "grant_type=refresh_token&refresh_token=r&client_id=app_EMoamEEZ73f0CkXaXp7hrann&scope=openid+profile+email",
            request.body!!.utf8(),
        )
    }

    @Test
    fun `ChatGPT authorization uses fixed redirect and originator`() {
        val chatGpt = oauthAttempt(OAuthProvider.ChatGpt)
        assertEquals(
            "http://localhost:1455/auth/callback",
            chatGpt.authorizeUrl.queryParameter("redirect_uri"),
        )
        assertEquals("codex_cli_rs", chatGpt.authorizeUrl.queryParameter("originator"))
    }

    @Test
    fun `Claude callback and pasted code require matching state`() {
        val claude = oauthAttempt(OAuthProvider.Claude)
        assertEquals(
            "code",
            oauthCallback(
                OAuthProvider.Claude,
                claude,
                "/callback",
                "code=code&state=${claude.state}",
            ),
        )
        assertEquals("code", pastedCode(claude, "code#${claude.state}"))
        assertThrows(IllegalArgumentException::class.java) { pastedCode(claude, "code#wrong") }
    }

    @Test
    fun `pasted code accepts a full redirect URL, a raw query, or a bare code`() {
        val attempt = oauthAttempt(OAuthProvider.ChatGpt)
        val state = attempt.state
        assertEquals(
            "abc",
            pastedCode(attempt, "http://localhost:1455/auth/callback?code=abc&state=$state"),
        )
        assertEquals("abc", pastedCode(attempt, "code=abc&state=$state"))
        assertEquals(
            "a b",
            pastedCode(attempt, "http://localhost:1455/auth/callback?code=a%20b&state=$state"),
        )
        assertEquals("bare", pastedCode(attempt, "  bare  "))
        assertThrows(IllegalArgumentException::class.java) {
            pastedCode(attempt, "http://localhost:1455/auth/callback?code=abc&state=wrong")
        }
    }

    @Test
    fun `an attempt restored from disk still validates a pasted callback`() {
        val attempt = oauthAttempt(OAuthProvider.ChatGpt)
        val restored = restoredAttempt(attempt.verifier, attempt.state)
        assertEquals(attempt.verifier, restored.verifier)
        assertEquals(
            "abc",
            pastedCode(
                restored,
                "http://localhost:1455/auth/callback?code=abc&state=${attempt.state}",
            ),
        )
    }

    @Test
    fun `Claude exchanges JSON and refreshes JSON`() {
        MockWebServer().use { server ->
            server.enqueue(
                MockResponse.Builder()
                    .body(
                        """{"access_token":"a","refresh_token":"r","expires_in":60,"scope":"returned-scope"}""",
                    )
                    .build(),
            )
            server.enqueue(
                MockResponse.Builder().body("""{"access_token":"b","expires_in":90}""").build(),
            )
            server.start()

            val attempt = oauthAttempt(OAuthProvider.Claude)
            val first =
                exchangeTokens(
                    OkHttpClient(),
                    OAuthProvider.Claude,
                    attempt,
                    "code",
                    { 1000 },
                    server.url("/token").toString(),
                )
            val request = server.takeRequest()
            assertEquals("application/json", request.headers["Content-Type"])
            assertEquals(
                "{\"grant_type\":\"authorization_code\",\"code\":\"code\",\"redirect_uri\":\"http://localhost:54545/callback\",\"client_id\":\"9d1c250a-e61b-44d9-88ed-5944d1962f5e\",\"code_verifier\":\"${attempt.verifier}\",\"state\":\"${attempt.state}\"}",
                request.body!!.utf8(),
            )
            // The Claude Code Axios header set that clears Cloudflare on Anthropic domains.
            // Accept-Encoding is left to the client's brotli interceptor so the reply is decoded.
            assertEquals("axios/1.15.2", request.headers["User-Agent"])
            assertEquals("application/json, text/plain, */*", request.headers["Accept"])
            assertEquals("close", request.headers["Connection"])
            val refreshed =
                refreshTokens(
                    OkHttpClient(),
                    OAuthProvider.Claude,
                    first,
                    { 1000 },
                    server.url("/token").toString(),
                )
            assertEquals("r", refreshed.refreshToken)
            assertEquals(91000, refreshed.expiresAtMillis)
            val refreshRequest = server.takeRequest()
            assertEquals("application/json", refreshRequest.headers["Content-Type"])
            assertEquals(
                "{\"grant_type\":\"refresh_token\",\"refresh_token\":\"r\",\"client_id\":\"9d1c250a-e61b-44d9-88ed-5944d1962f5e\",\"scope\":\"user:profile user:inference user:sessions:claude_code user:mcp_servers user:file_upload\"}",
                refreshRequest.body!!.utf8(),
            )
        }
    }

    @Test
    fun `ChatGPT exchanges form and refreshes JSON like Codex`() {
        MockWebServer().use { server ->
            server.enqueue(
                MockResponse.Builder()
                    .body("""{"access_token":"a","refresh_token":"r","id_token":"id"}""")
                    .build(),
            )
            server.enqueue(
                MockResponse.Builder()
                    // {"exp":1900000000}
                    .body(
                        """{"access_token":"e30.eyJleHAiOjE5MDAwMDAwMDB9.c2ln","refresh_token":"r2"}""",
                    )
                    .build(),
            )
            server.start()

            val attempt = oauthAttempt(OAuthProvider.ChatGpt)
            val first =
                exchangeTokens(
                    OkHttpClient(),
                    OAuthProvider.ChatGpt,
                    attempt,
                    "code",
                    { 0 },
                    server.url("/token").toString(),
                )
            val request = server.takeRequest()
            assertEquals("application/x-www-form-urlencoded", request.headers["Content-Type"])
            assertEquals(
                "grant_type=authorization_code&code=code&redirect_uri=http%3A%2F%2Flocalhost%3A1455%2Fauth%2Fcallback&client_id=app_EMoamEEZ73f0CkXaXp7hrann&code_verifier=${attempt.verifier}",
                request.body!!.utf8(),
            )
            val second =
                refreshTokens(
                    OkHttpClient(),
                    OAuthProvider.ChatGpt,
                    first,
                    { 0 },
                    server.url("/token").toString(),
                )
            assertEquals("id", second.idToken)
            assertEquals("r2", second.refreshToken)
            // Eight days for a token that doesn't say, as Codex has it.
            assertEquals(691_200_000, first.expiresAtMillis)
            assertEquals(1_900_000_000_000, second.expiresAtMillis)
            val refreshRequest = server.takeRequest()
            assertEquals("application/json", refreshRequest.headers["Content-Type"])
            assertEquals("codex_cli_rs", refreshRequest.headers["originator"])
            assertEquals(
                "codex_cli_rs/0.177.3 (Android 16; arm64) unknown",
                refreshRequest.headers["User-Agent"],
            )
            assertEquals(
                "{\"grant_type\":\"refresh_token\",\"refresh_token\":\"r\",\"client_id\":\"app_EMoamEEZ73f0CkXaXp7hrann\",\"refresh_reason\":\"scheduled\"}",
                refreshRequest.body!!.utf8(),
            )
            server.enqueue(MockResponse.Builder().body("""{"access_token":"c"}""").build())
            refreshTokens(
                OkHttpClient(),
                OAuthProvider.ChatGpt,
                second,
                { 0 },
                server.url("/token").toString(),
            )
            assertEquals(
                "{\"grant_type\":\"refresh_token\",\"refresh_token\":\"r2\",\"client_id\":\"app_EMoamEEZ73f0CkXaXp7hrann\",\"refresh_reason\":\"proactive_expiry\"}",
                server.takeRequest().body!!.utf8(),
            )
        }
    }

    @Test
    fun `a token request follows no redirect, which would take the grant elsewhere`() {
        val answers =
            MockWebServer().use { server ->
                server.enqueue(
                    MockResponse.Builder().code(307).addHeader("Location", "/elsewhere").build(),
                )
                server.enqueue(MockResponse.Builder().body("""{"access_token":"stray"}""").build())
                server.start()
                val tokens = OAuthTokens("a", "r", "", 0, "")
                val url = server.url("/token").toString()
                runCatching {
                    refreshTokens(OkHttpClient(), OAuthProvider.Claude, tokens, tokenUrl = url)
                }
                    .exceptionOrNull() to server.requestCount
            }
        assertEquals(307 to 1, (answers.first as? OAuthHttpException)?.status to answers.second)
    }

    @Test
    fun `refresh exposes revoked token status`() {
        MockWebServer().use { server ->
            server.enqueue(MockResponse.Builder().code(401).build())
            server.start()
            val error =
                assertThrows(OAuthHttpException::class.java) {
                    refreshTokens(
                        OkHttpClient(),
                        OAuthProvider.Claude,
                        OAuthTokens("a", "r", "", 0, ""),
                        tokenUrl = server.url("/token").toString(),
                    )
                }
            assertEquals(401, error.status)
        }
    }
}
