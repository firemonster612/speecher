package app.speecher.protocol

import java.time.OffsetDateTime
import kotlinx.serialization.json.JsonNull
import kotlinx.serialization.json.JsonObject
import kotlinx.serialization.json.JsonPrimitive

// The account files CLI Proxy API keeps, one JSON object each. The desktop's
// src/providers/CliProxyCredentials.cpp, with expiry read as CLI Proxy API reads it.

/**
 * The sign-in the account file [text] holds and whose it is. Throws [IllegalArgumentException],
 * saying why, for a file that holds none.
 */
fun cliProxyAccount(text: String): Pair<OAuthProvider, OAuthTokens> {
    val account = jsonObject(text)
    val provider =
        when (account?.text("type")) {
            "claude" -> OAuthProvider.Claude
            "codex" -> OAuthProvider.ChatGpt
            "antigravity" -> OAuthProvider.Gemini
            else -> null
        }
    requireNotNull(provider) {
        "That isn't a CLI Proxy API account file for Claude, ChatGPT or Gemini."
    }
    requireNotNull(account)
    require(account["disabled"] != JsonPrimitive(true)) {
        "That account is turned off in CLI Proxy API."
    }
    val access = account.text("access_token")
    val refresh = account.text("refresh_token")
    require(access.isNotEmpty() || refresh.isNotEmpty()) { "That account file has no sign-in." }
    // One that doesn't say when it expires is refreshed on first use, if it can be.
    val unknownExpiry = if (refresh.isEmpty()) Long.MAX_VALUE else 0
    val expiresAtMillis =
        if (access.isEmpty()) 0 else jwtExpiryMillis(access) ?: expiryIn(account) ?: unknownExpiry
    require(refresh.isNotEmpty() || expiresAtMillis > System.currentTimeMillis()) {
        "That account has expired. Sign in again in CLI Proxy API, then import it."
    }
    return provider to
        OAuthTokens(
            access,
            refresh,
            account.text("id_token"),
            expiresAtMillis,
            if (account["aicode_scope_granted"] == JsonPrimitive(false)) GEMINI_BUSINESS_SCOPE
            else account.text("scope"),
            SignInSource.CliProxyApi,
            account.text("account_id"),
            geminiProjectId(account.untrimmed("project_id")).orEmpty(),
            provider != OAuthProvider.Gemini || fromUnifiedClient(account),
            account.text("account_track").lowercase() == "business",
        )
}

/** A file that doesn't name its client is from before there were two. */
private fun fromUnifiedClient(account: JsonObject): Boolean =
    when (account.text("oauth_client").lowercase()) {
        "unified",
        "enterprise",
        "gcp" -> true
        "consumer",
        "legacy" -> false
        else ->
            account["unified"] == JsonPrimitive(true) ||
                account.text("client_id") == AntigravityClients.UnifiedClientID
    }

private fun expiryIn(account: JsonObject): Long? {
    listOf("expired", "expire", "expires_at", "expiresAt", "expiry", "expires")
        .firstNotNullOfOrNull { timeMillis(account.text(it)) }
        ?.let {
            return it
        }
    val seconds = account.text("expires_in").toLongOrNull()?.takeIf { it > 0 } ?: return null
    return timeMillis(account.text("timestamp"))?.plus(seconds * 1000)
}

/** A time as an RFC 3339 date, or since 1970 in seconds or milliseconds. */
private fun timeMillis(value: String): Long? {
    val number =
        value.toLongOrNull()
            ?: return runCatching { OffsetDateTime.parse(value).toInstant().toEpochMilli() }
                .getOrNull()
    return if (number > 1_000_000_000_000) number else number * 1000
}

private fun JsonObject.text(key: String): String = untrimmed(key).trim()

private fun JsonObject.untrimmed(key: String): String =
    (this[key] as? JsonPrimitive)?.takeUnless { it is JsonNull }?.content.orEmpty()
