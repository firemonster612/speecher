package app.speecher.protocol

import java.security.MessageDigest
import java.security.SecureRandom
import java.util.Base64
import kotlinx.serialization.json.JsonNull
import kotlinx.serialization.json.JsonObject
import kotlinx.serialization.json.JsonPrimitive
import okhttp3.FormBody
import okhttp3.HttpUrl
import okhttp3.HttpUrl.Companion.toHttpUrl
import okhttp3.MediaType.Companion.toMediaType
import okhttp3.OkHttpClient
import okhttp3.Request
import okhttp3.RequestBody.Companion.toRequestBody

enum class OAuthProvider {
    Claude,
    ChatGpt,
    Gemini,
}

/** Where a sign-in came from, which decides how it is refreshed. */
enum class SignInSource {
    Browser,
    /** An imported CLI Proxy API account file. */
    CliProxyApi,
}

data class OAuthTokens(
    val accessToken: String,
    val refreshToken: String,
    val idToken: String,
    val expiresAtMillis: Long,
    val scope: String,
    val source: SignInSource = SignInSource.Browser,
    /** ChatGPT's account, from an account file; a browser sign-in has it in [idToken]. */
    val accountId: String = "",
    /** The Google Cloud project Gemini requests go to. */
    val projectId: String = "",
    /** Whether Google's newer Antigravity client issued the sign-in, rather than its first one. */
    val unifiedClient: Boolean = true,
    /** Whether CLI Proxy API marks the Google account as a business one. */
    val businessTrack: Boolean = false,
)

data class OAuthAttempt(val verifier: String, val state: String, val authorizeUrl: HttpUrl)

/** [error] is the OAuth error code the endpoint gave, such as `invalid_grant`, or empty. */
class OAuthHttpException(val status: Int, val error: String = "") :
    Exception("OAuth token endpoint returned HTTP $status")

/** What a refresh that failed with [error] means for the sign-in. */
fun refreshFailureKind(error: OAuthHttpException): ProviderFailureKind =
    if (error.error == "invalid_grant") ProviderFailureKind.Authentication
    else
        failureKindForHttpStatus(error.status).takeUnless { it == ProviderFailureKind.Other }
            ?: ProviderFailureKind.Unavailable

private const val CLAUDE_CLIENT_ID = "9d1c250a-e61b-44d9-88ed-5944d1962f5e"
private const val CHATGPT_CLIENT_ID = "app_EMoamEEZ73f0CkXaXp7hrann"
private const val CLAUDE_SCOPE =
    "user:profile user:inference user:sessions:claude_code user:mcp_servers user:file_upload"
private const val CHATGPT_SCOPE =
    "openid profile email offline_access api.connectors.read api.connectors.invoke"

/** Codex's user agent, as of the release the desktop bundles. */
private const val CODEX_USER_AGENT = "codex_cli_rs/0.177.3 (Android 16; arm64) unknown"

private const val MINUTE_MILLIS = 60_000L

/** How long Codex keeps an access token that doesn't say when it expires. */
private const val CHATGPT_REFRESH_INTERVAL_MILLIS = 8 * 24 * 60 * MINUTE_MILLIS

/** How long before it expires an access token is refreshed, as each provider's own tool does. */
val OAuthProvider.refreshLeadMillis: Long
    get() = if (this == OAuthProvider.Gemini) 30 * MINUTE_MILLIS else 5 * MINUTE_MILLIS

fun oauthAttempt(provider: OAuthProvider, random: SecureRandom = SecureRandom()): OAuthAttempt {
    fun secret(): String = ByteArray(32).also(random::nextBytes).base64Url()
    val verifier = secret()
    val state = secret()
    val challenge = MessageDigest.getInstance("SHA-256").digest(verifier.toByteArray()).base64Url()
    val (endpoint, clientId, scope, extras) =
        when (provider) {
            OAuthProvider.Claude ->
                Authorization(
                    "https://claude.com/cai/oauth/authorize",
                    CLAUDE_CLIENT_ID,
                    "org:create_api_key $CLAUDE_SCOPE",
                    mapOf("code" to "true"),
                )
            OAuthProvider.ChatGpt ->
                Authorization(
                    "https://auth.openai.com/oauth/authorize",
                    CHATGPT_CLIENT_ID,
                    CHATGPT_SCOPE,
                    mapOf(
                        "id_token_add_organizations" to "true",
                        "codex_cli_simplified_flow" to "true",
                        "originator" to "codex_cli_rs",
                    ),
                )
            OAuthProvider.Gemini ->
                Authorization(
                    "https://accounts.google.com/o/oauth2/v2/auth",
                    AntigravityClients.UnifiedClientID,
                    AntigravityClients.FlexibleAPIScope,
                    mapOf("access_type" to "offline", "prompt" to "consent"),
                )
        }
    val url = endpoint.toHttpUrl().newBuilder()
    (mapOf(
            "client_id" to clientId,
            "response_type" to "code",
            "redirect_uri" to oauthRedirect(provider),
            "scope" to scope,
            "code_challenge" to challenge,
            "code_challenge_method" to "S256",
            "state" to state,
        ) + extras)
        .forEach { (name, value) -> url.addQueryParameter(name, value) }
    return OAuthAttempt(verifier, state, url.build())
}

/** What a provider's sign-in page is asked with, besides what every attempt sends. */
private data class Authorization(
    val endpoint: String,
    val clientId: String,
    val scope: String,
    val extras: Map<String, String>,
)

fun oauthRedirect(provider: OAuthProvider): String =
    when (provider) {
        OAuthProvider.Claude -> "http://localhost:54545/callback"
        OAuthProvider.ChatGpt -> "http://localhost:1455/auth/callback"
        OAuthProvider.Gemini -> "http://localhost:${AntigravityClients.CallbackPort}/oauth-callback"
    }

/**
 * Rebuild a pending attempt from a persisted verifier and state so a pasted callback can finish
 * even after the app was killed during the browser trip. The authorize URL is not restored, since
 * only the code exchange (which uses the verifier and state) remains.
 */
fun restoredAttempt(verifier: String, state: String): OAuthAttempt =
    OAuthAttempt(verifier, state, "https://localhost/".toHttpUrl())

fun oauthCallback(
    provider: OAuthProvider,
    attempt: OAuthAttempt,
    path: String,
    query: String,
): String {
    val callback = "http://localhost$path?$query".toHttpUrl()
    require(path == oauthRedirect(provider).toHttpUrl().encodedPath) {
        "Unexpected OAuth callback path"
    }
    require(callback.queryParameter("state") == attempt.state) { "OAuth state mismatch" }
    return callback.queryParameter("code")?.takeIf(String::isNotEmpty)
        ?: error("OAuth callback has no code")
}

/**
 * The authorization code out of whatever the user pasted after a browser sign-in: the whole
 * redirect URL (`http://localhost:1455/auth/callback?code=...&state=...`), a bare
 * `code=...&state=...` query, Anthropic's `code#state`, or just the code. Any state that travels
 * with it must match this attempt, so a code from someone else's sign-in is rejected.
 */
fun pastedCode(attempt: OAuthAttempt, pasted: String): String {
    val text = pasted.trim().trim('"')
    require(text.isNotEmpty()) { "Paste the code or the sign-in link from your browser." }

    if ("code=" in text) {
        val params =
            text.substringAfter('?', missingDelimiterValue = text).split('&').mapNotNull {
                val eq = it.indexOf('=')
                if (eq <= 0) null else it.take(eq) to urlDecode(it.substring(eq + 1))
            }
        val code = params.firstOrNull { it.first == "code" }?.second?.substringBefore('#').orEmpty()
        val state =
            params.firstOrNull { it.first == "state" }?.second?.ifEmpty { null }
                ?: text.substringAfter('#', missingDelimiterValue = "").ifEmpty { null }
        require(code.isNotEmpty()) { "That link has no sign-in code." }
        require(state == null || state == attempt.state) { "That link is for a different sign-in." }
        return code
    }
    if ('#' in text) {
        val code = text.substringBefore('#')
        require(code.isNotEmpty() && text.substringAfter('#') == attempt.state) {
            "That code is for a different sign-in."
        }
        return code
    }
    return text
}

private fun urlDecode(value: String): String = runCatching {
    java.net.URLDecoder.decode(value, "UTF-8")
}
    .getOrDefault(value)

fun exchangeTokens(
    http: OkHttpClient,
    provider: OAuthProvider,
    attempt: OAuthAttempt,
    code: String,
    nowMillis: () -> Long = System::currentTimeMillis,
    tokenUrl: String = tokenUrl(provider),
): OAuthTokens {
    val grant =
        mapOf(
            "grant_type" to "authorization_code",
            "code" to code,
            "redirect_uri" to oauthRedirect(provider),
            "client_id" to
                when (provider) {
                    OAuthProvider.Claude -> CLAUDE_CLIENT_ID
                    OAuthProvider.ChatGpt -> CHATGPT_CLIENT_ID
                    OAuthProvider.Gemini -> AntigravityClients.UnifiedClientID
                },
            "code_verifier" to attempt.verifier,
        )
    val request =
        when (provider) {
            OAuthProvider.Claude ->
                jsonRequest(tokenUrl, grant + ("state" to attempt.state)).anthropicAxiosHeaders()
            OAuthProvider.ChatGpt -> formRequest(tokenUrl, grant)
            OAuthProvider.Gemini ->
                formRequest(
                    tokenUrl,
                    grant + ("client_secret" to AntigravityClients.UnifiedClientSecret),
                )
        }
    val exchanged = requestTokens(http, provider, request, nowMillis)
    // Google's sign-in page asks for one narrow scope; the refresh that follows names the rest.
    return if (provider == OAuthProvider.Gemini)
        refreshTokens(http, provider, exchanged.copy(scope = ""), nowMillis, tokenUrl)
    else exchanged
}

/**
 * New tokens for [tokens], asked for the way the tool they came from does: Claude Code, Codex, or
 * CLI Proxy API for an imported account and for Gemini.
 */
fun refreshTokens(
    http: OkHttpClient,
    provider: OAuthProvider,
    tokens: OAuthTokens,
    nowMillis: () -> Long = System::currentTimeMillis,
    tokenUrl: String = tokenUrl(provider),
): OAuthTokens {
    val grant = mapOf("grant_type" to "refresh_token", "refresh_token" to tokens.refreshToken)
    val refreshed =
        when (provider) {
            OAuthProvider.Claude ->
                requestTokens(
                    http,
                    provider,
                    jsonRequest(
                            tokenUrl,
                            grant + mapOf("client_id" to CLAUDE_CLIENT_ID, "scope" to CLAUDE_SCOPE),
                        )
                        .anthropicAxiosHeaders(),
                    nowMillis,
                )
            OAuthProvider.ChatGpt -> {
                val fields = grant + ("client_id" to CHATGPT_CLIENT_ID)
                val request =
                    if (tokens.source == SignInSource.CliProxyApi)
                        formRequest(tokenUrl, fields + ("scope" to "openid profile email"))
                            .header("Accept", "application/json")
                    else {
                        val reason =
                            if (jwtExpiryMillis(tokens.accessToken) == null) "scheduled"
                            else "proactive_expiry"
                        jsonRequest(tokenUrl, fields + ("refresh_reason" to reason))
                            .header("originator", "codex_cli_rs")
                            .header("User-Agent", CODEX_USER_AGENT)
                    }
                requestTokens(http, provider, request, nowMillis)
            }
            OAuthProvider.Gemini -> refreshGemini(http, tokens, grant, nowMillis, tokenUrl)
        }
    return tokens.copy(
        accessToken = refreshed.accessToken,
        refreshToken = refreshed.refreshToken.ifEmpty { tokens.refreshToken },
        idToken = refreshed.idToken.ifEmpty { tokens.idToken },
        expiresAtMillis = refreshed.expiresAtMillis,
        scope = refreshed.scope.ifEmpty { tokens.scope },
    )
}

/**
 * The first Antigravity client takes no scopes here. The newer one names them, without AI Code for
 * an account whose organization refuses it.
 */
private fun refreshGemini(
    http: OkHttpClient,
    tokens: OAuthTokens,
    grant: Map<String, String>,
    nowMillis: () -> Long,
    tokenUrl: String,
): OAuthTokens {
    val fields =
        grant +
            if (tokens.unifiedClient)
                mapOf(
                    "client_id" to AntigravityClients.UnifiedClientID,
                    "client_secret" to AntigravityClients.UnifiedClientSecret,
                )
            else
                mapOf(
                    "client_id" to AntigravityClients.ClientID,
                    "client_secret" to AntigravityClients.ClientSecret,
                )
    fun refresh(scope: String): OAuthTokens {
        val request = formRequest(tokenUrl, fields + ("scope" to scope))
        return requestTokens(http, OAuthProvider.Gemini, request, nowMillis).let {
            // Google may leave out a scope it granted as asked.
            it.copy(scope = it.scope.ifEmpty { scope })
        }
    }
    if (!tokens.unifiedClient)
        return requestTokens(
            http,
            OAuthProvider.Gemini,
            formRequest(tokenUrl, fields),
            nowMillis,
        )
    if (tokens.scope.isNotEmpty() && AI_CODE_SCOPE !in tokens.scope.split(' '))
        return refresh(GEMINI_BUSINESS_SCOPE)
    return try {
        refresh(GEMINI_SCOPE)
    } catch (refused: OAuthHttpException) {
        if (!refused.refusesScope) throw refused
        refresh(GEMINI_BUSINESS_SCOPE)
    }
}

/** The account or its organization won't grant a scope, where a narrower request may succeed. */
internal val OAuthHttpException.refusesScope: Boolean
    get() =
        status in setOf(400, 403) &&
            error in
                setOf(
                    "org_internal",
                    "access_denied",
                    "invalid_scope",
                    "policy_enforced",
                    "restricted_client",
                    "access_not_configured",
                    "admin_policy_enforced",
                    "insufficient_scope_authorize",
                )

private fun formRequest(url: String, fields: Map<String, String>): Request.Builder {
    val form = FormBody.Builder()
    fields.forEach { (name, value) -> form.add(name, value) }
    return Request.Builder().url(url).post(form.build())
}

private fun jsonRequest(url: String, fields: Map<String, String>): Request.Builder {
    val body = JsonObject(fields.mapValues { JsonPrimitive(it.value) })
    return Request.Builder()
        .url(url)
        .post(body.toString().toByteArray().toRequestBody(JSON_MEDIA_TYPE))
}

private fun requestTokens(
    http: OkHttpClient,
    provider: OAuthProvider,
    request: Request.Builder,
    nowMillis: () -> Long,
): OAuthTokens =
    // A grant goes to no other address, so a redirect fails.
    http.newBuilder().followRedirects(false).build().newCall(request.build()).execute().use {
        response ->
        val json = jsonObject(response.body.string())
        if (!response.isSuccessful)
            throw OAuthHttpException(
                response.code,
                (json?.get("error") as? JsonPrimitive)?.content.orEmpty(),
            )
        if (json == null) error("OAuth token endpoint returned invalid JSON")
        val access = json.string("access_token")
        if (access.isEmpty()) error("OAuth token endpoint returned no access token")
        OAuthTokens(
            access,
            json.string("refresh_token"),
            json.string("id_token"),
            if (provider == OAuthProvider.ChatGpt)
                jwtExpiryMillis(access) ?: (nowMillis() + CHATGPT_REFRESH_INTERVAL_MILLIS)
            else nowMillis() + (json.string("expires_in").toLongOrNull() ?: 3600L) * 1000,
            json.string("scope"),
        )
    }

/** When the JWT [token] says it expires, or null when it is no JWT or doesn't say. */
internal fun jwtExpiryMillis(token: String): Long? =
    (jwtClaims(token)?.get("exp") as? JsonPrimitive)?.content?.toDoubleOrNull()?.let {
        (it * 1000).toLong()
    }

/** What the JWT [token] says, unchecked, or null when it is none. */
internal fun jwtClaims(token: String): JsonObject? = runCatching {
    jsonObject(String(Base64.getUrlDecoder().decode(token.split('.')[1])))
}
    .getOrNull()

/**
 * The header set Claude Code's Axios OAuth client sends, which CLI Proxy API replays to clear
 * Cloudflare's bot checks on Anthropic domains. Accept-Encoding is left to the shared client's
 * brotli interceptor, which advertises br/gzip and, crucially, decodes the reply; setting it here
 * ourselves would make the interceptor pass the compressed bytes through undecoded. OkHttp owns the
 * TLS handshake, so the JA3 fingerprint is Conscrypt's, not Node's.
 */
private fun Request.Builder.anthropicAxiosHeaders(): Request.Builder =
    header("Accept", "application/json, text/plain, */*")
        .header("User-Agent", "axios/1.15.2")
        .header("Connection", "close")

private val JSON_MEDIA_TYPE = "application/json".toMediaType()

private fun ByteArray.base64Url(): String =
    Base64.getUrlEncoder().withoutPadding().encodeToString(this)

private fun JsonObject.string(key: String): String =
    (this[key] as? JsonPrimitive)?.takeUnless { it is JsonNull }?.content.orEmpty()

private fun tokenUrl(provider: OAuthProvider): String =
    when (provider) {
        OAuthProvider.Claude -> "https://platform.claude.com/v1/oauth/token"
        OAuthProvider.ChatGpt -> "https://auth.openai.com/oauth/token"
        OAuthProvider.Gemini -> "https://oauth2.googleapis.com/token"
    }

private const val AI_CODE_SCOPE = "https://www.googleapis.com/auth/aicode"
private const val GEMINI_SCOPE =
    "https://www.googleapis.com/auth/cloud-platform " +
        "https://www.googleapis.com/auth/userinfo.email " +
        "https://www.googleapis.com/auth/userinfo.profile " +
        "https://www.googleapis.com/auth/aicode " +
        "https://www.googleapis.com/auth/cclog " +
        "https://www.googleapis.com/auth/experimentsandconfigs"
/** [GEMINI_SCOPE] without [AI_CODE_SCOPE]. */
internal const val GEMINI_BUSINESS_SCOPE =
    "https://www.googleapis.com/auth/cloud-platform " +
        "https://www.googleapis.com/auth/userinfo.email " +
        "https://www.googleapis.com/auth/userinfo.profile " +
        "https://www.googleapis.com/auth/cclog " +
        "https://www.googleapis.com/auth/experimentsandconfigs"
