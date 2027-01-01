package app.speecher.android.auth

import android.content.Context
import android.security.keystore.KeyGenParameterSpec
import android.security.keystore.KeyProperties
import androidx.core.content.edit
import app.speecher.android.provider.Provider
import app.speecher.android.provider.oauth
import app.speecher.protocol.CloudSpeechService
import app.speecher.protocol.GeminiModel
import app.speecher.protocol.OAuthHttpException
import app.speecher.protocol.OAuthProvider
import app.speecher.protocol.OAuthTokens
import app.speecher.protocol.ProviderFailure
import app.speecher.protocol.ProviderFailureKind
import app.speecher.protocol.SignInSource
import app.speecher.protocol.cloudSpeechServices
import app.speecher.protocol.geminiModels
import app.speecher.protocol.geminiProject
import app.speecher.protocol.refreshFailureKind
import app.speecher.protocol.refreshLeadMillis
import app.speecher.protocol.refreshTokens
import java.security.KeyStore
import java.util.Base64
import javax.crypto.Cipher
import javax.crypto.KeyGenerator
import javax.crypto.SecretKey
import javax.crypto.spec.GCMParameterSpec
import kotlinx.serialization.json.Json
import okhttp3.OkHttpClient
import org.json.JSONObject

/** A key the person typed for a server or an API, by the [name] it is saved under. */
sealed class ApiKey(val name: String) {
    data object SpeechEndpoint : ApiKey("SpeechEndpoint")

    data class CloudSpeech(val service: CloudSpeechService) : ApiKey(service.id)
}

/**
 * Sign-ins and [ApiKey]s, encrypted with [secretKey]: an Android Keystore key that never leaves the
 * keystore, which tests replace.
 */
class TokenStore(context: Context, secretKey: Lazy<SecretKey> = lazy(::keystoreKey)) {
    private val preferences = context.getSharedPreferences("accounts", Context.MODE_PRIVATE)
    private val key: SecretKey by secretKey

    /**
     * The accounts with a saved sign-in. Read without decrypting, so the chip tap that resolves the
     * providers waits on no Keystore; a sign-in the Keystore can no longer decrypt still counts,
     * and the dictation that uses it asks for a sign-in.
     */
    fun signedIn(): Set<Provider> =
        Provider.entries.filterTo(mutableSetOf()) { preferences.contains(it.oauth.name) }

    /** Saves a new sign-in in place of [provider]'s old one. */
    fun save(provider: OAuthProvider, tokens: OAuthTokens) =
        synchronized(signIns) {
            if (provider == OAuthProvider.Gemini)
                preferences.edit(commit = true) { remove(GEMINI_MODELS) }
            write(provider, tokens)
        }

    private fun write(provider: OAuthProvider, tokens: OAuthTokens) {
        val value =
            encrypt(
                JSONObject()
                    .put("access", tokens.accessToken)
                    .put("refresh", tokens.refreshToken)
                    .put("id", tokens.idToken)
                    .put("expiry", tokens.expiresAtMillis)
                    .put("scope", tokens.scope)
                    .put("source", tokens.source.name)
                    .put("account", tokens.accountId)
                    .put("project", tokens.projectId)
                    .put("unified", tokens.unifiedClient)
                    .put("business", tokens.businessTrack)
                    .toString(),
            )
        synchronized(signIns) {
            preferences.edit(commit = true) {
                putString(provider.name, value)
                remove(sessionEndedKey(provider))
            }
        }
    }

    fun load(provider: OAuthProvider): OAuthTokens? {
        val stored = preferences.getString(provider.name, null) ?: return null
        return try {
            val data = JSONObject(decrypt(stored))
            OAuthTokens(
                data.getString("access"),
                data.getString("refresh"),
                data.getString("id"),
                data.getLong("expiry"),
                data.optString("scope"),
                // A sign-in an earlier release saved has none of these.
                SignInSource.valueOf(data.optString("source", SignInSource.Browser.name)),
                data.optString("account"),
                data.optString("project"),
                data.optBoolean("unified", true),
                data.optBoolean("business"),
            )
        } catch (_: Exception) {
            null
        }
    }

    /** The key saved in [slot], or empty when there is none or it can no longer be read. */
    fun apiKey(slot: ApiKey): String =
        preferences.getString(slot.preference, null)?.let {
            runCatching { decrypt(it) }.getOrNull()
        } ?: ""

    /** The cloud services with a saved key, read without decrypting as [signedIn] is. */
    fun keyedCloudSpeech(): Set<CloudSpeechService> =
        cloudSpeechServices.filterTo(mutableSetOf()) {
            preferences.contains(ApiKey.CloudSpeech(it).preference)
        }

    /**
     * Saves [key], trimmed, in [slot] encrypted, or clears the slot when it is blank. Throws when
     * it can't.
     */
    fun saveApiKey(slot: ApiKey, key: String) {
        val trimmed = key.trim()
        preferences.edit(commit = true) {
            if (trimmed.isEmpty()) remove(slot.preference)
            else putString(slot.preference, encrypt(trimmed))
        }
    }

    private val ApiKey.preference: String
        get() = "api-key-$name"

    /** [plain] encrypted with the store's key, for a secret kept outside it. */
    internal fun encrypt(plain: String): String {
        val cipher = Cipher.getInstance("AES/GCM/NoPadding")
        cipher.init(Cipher.ENCRYPT_MODE, key)
        val encrypted = cipher.doFinal(plain.toByteArray(Charsets.UTF_8))
        return Base64.getEncoder().encodeToString(cipher.iv + encrypted)
    }

    /** What [encrypt] encrypted; throws when the key can't read [stored]. */
    internal fun decrypt(stored: String): String {
        val bytes = Base64.getDecoder().decode(stored)
        val cipher = Cipher.getInstance("AES/GCM/NoPadding")
        cipher.init(Cipher.DECRYPT_MODE, key, GCMParameterSpec(128, bytes.copyOfRange(0, 12)))
        return String(cipher.doFinal(bytes.copyOfRange(12, bytes.size)), Charsets.UTF_8)
    }

    fun signOut(provider: OAuthProvider) =
        synchronized(signIns) {
            preferences.edit(commit = true) {
                remove(provider.name)
                remove(sessionEndedKey(provider))
                if (provider == OAuthProvider.Gemini) remove(GEMINI_MODELS)
            }
        }

    /**
     * Providers that rejected their saved sign-in during a dictation, until it is replaced or a
     * later dictation is accepted.
     */
    fun sessionEnded(): Set<Provider> =
        Provider.entries.filterTo(mutableSetOf()) {
            preferences.getBoolean(sessionEndedKey(it.oauth), false)
        }

    /**
     * Marks [provider]'s session ended because it turned down the [rejected] sign-in, unless
     * another sign-in replaced that one since.
     */
    fun endSession(provider: OAuthProvider, rejected: OAuthTokens) =
        synchronized(signIns) {
            if (load(provider) != rejected) return@synchronized
            preferences.edit(commit = true) { putBoolean(sessionEndedKey(provider), true) }
        }

    fun clearSessionEnded(provider: OAuthProvider) {
        val key = sessionEndedKey(provider)
        if (preferences.contains(key)) preferences.edit(commit = true) { remove(key) }
    }

    private fun sessionEndedKey(provider: OAuthProvider) = "${provider.name}-session-ended"

    /**
     * Call on a worker thread before a provider request. As on the desktop, a token that still
     * works outlives a refresh that fails. Once it has run out, a refresh the token endpoint turns
     * down fails as a rejected sign-in and ends the session; one that fails for no reason of its
     * own leaves no usable sign-in. One refresh per provider runs at a time across every store, so
     * a rotating refresh token is spent once; a sign-out or sign-in during it wins over its result.
     * A Gemini account that came without its project gets it here.
     */
    fun validTokens(provider: OAuthProvider, http: OkHttpClient): OAuthTokens? {
        synchronized(refreshes.getValue(provider)) {
            var tokens = load(provider) ?: return null
            if (tokens.expiresAtMillis - provider.refreshLeadMillis <= System.currentTimeMillis())
                tokens = replace(provider, tokens, refreshed(provider, tokens, http)) ?: return null
            if (provider == OAuthProvider.Gemini && tokens.projectId.isEmpty()) {
                val project = geminiProject(http, tokens)
                tokens = replace(provider, tokens, tokens.copy(projectId = project)) ?: return null
            }
            return tokens
        }
    }

    /** New tokens for [stored], or itself while it still works and can't be refreshed. */
    private fun refreshed(
        provider: OAuthProvider,
        stored: OAuthTokens,
        http: OkHttpClient,
    ): OAuthTokens {
        fun works() = stored.expiresAtMillis > System.currentTimeMillis()
        if (stored.refreshToken.isEmpty()) {
            if (works()) return stored
            throw ProviderFailure(
                ProviderFailureKind.Unavailable,
                "The sign-in ran out and has no refresh token",
            )
        }
        return try {
            refreshTokens(http, provider, stored)
        } catch (error: Exception) {
            if (works()) return stored
            if (error !is OAuthHttpException) throw error
            val kind = refreshFailureKind(error)
            if (kind == ProviderFailureKind.Authentication) endSession(provider, stored)
            throw ProviderFailure(kind, "Sign-in refresh failed", error.status, error)
        }
    }

    /**
     * Saves [next], where it is new, in place of [stored]; or returns what replaced that since,
     * null if signed out.
     */
    private fun replace(
        provider: OAuthProvider,
        stored: OAuthTokens,
        next: OAuthTokens,
    ): OAuthTokens? =
        synchronized(signIns) {
            val now = load(provider)
            if (now != stored || next == stored) return now
            write(provider, next)
            next
        }

    /** The models the Gemini account listed last; empty until it has. */
    fun geminiModels(): List<GeminiModel> =
        Json.decodeFromString(preferences.getString(GEMINI_MODELS, null) ?: "[]")

    /** Asks the Gemini account for its models and keeps them. Call on a worker thread. */
    fun refreshGeminiModels(http: OkHttpClient): List<GeminiModel> {
        val tokens = validTokens(OAuthProvider.Gemini, http) ?: return emptyList()
        val models = geminiModels(http, tokens)
        synchronized(signIns) {
            if (load(OAuthProvider.Gemini) == tokens)
                preferences.edit(commit = true) {
                    putString(GEMINI_MODELS, Json.encodeToString(models))
                }
        }
        return models
    }

    private companion object {
        const val GEMINI_MODELS = "gemini-models"
        /** Held through each provider's refresh, its request included. */
        val refreshes = OAuthProvider.entries.associateWith { Any() }
        /**
         * Held for each sign-in write, and by a refresh from checking its sign-in is still the one
         * saved until it saves the result. Never held through a request, so a sign-out never waits.
         */
        val signIns = Any()
    }
}

private fun keystoreKey(): SecretKey {
    val store = KeyStore.getInstance("AndroidKeyStore").apply { load(null) }
    return (store.getKey("speecher-oauth", null) as? SecretKey)
        ?: KeyGenerator.getInstance(KeyProperties.KEY_ALGORITHM_AES, "AndroidKeyStore")
            .apply {
                init(
                    KeyGenParameterSpec.Builder(
                            "speecher-oauth",
                            KeyProperties.PURPOSE_ENCRYPT or KeyProperties.PURPOSE_DECRYPT,
                        )
                        .setBlockModes(KeyProperties.BLOCK_MODE_GCM)
                        .setEncryptionPaddings(KeyProperties.ENCRYPTION_PADDING_NONE)
                        .build(),
                )
            }
            .generateKey()
}
