package app.speecher.android.auth

import android.content.Context
import app.speecher.protocol.cloudSpeechService
import javax.crypto.KeyGenerator
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Test
import org.junit.runner.RunWith
import org.robolectric.RobolectricTestRunner
import org.robolectric.RuntimeEnvironment

@RunWith(RobolectricTestRunner::class)
class ApiKeysTest {
    @Test
    fun `each service keeps its own key, encrypted`() {
        val app = RuntimeEnvironment.getApplication()
        // Robolectric has no Android Keystore.
        val secret = lazyOf(KeyGenerator.getInstance("AES").generateKey())
        val groq = ApiKey.CloudSpeech(cloudSpeechService("groq")!!)
        val mistral = ApiKey.CloudSpeech(cloudSpeechService("mistral")!!)
        fun keys() =
            listOf(ApiKey.SpeechEndpoint, groq, mistral).map { TokenStore(app, secret).apiKey(it) }
        TokenStore(app, secret).run {
            saveApiKey(ApiKey.SpeechEndpoint, "own-server")
            saveApiKey(groq, "gsk_one")
        }
        assertEquals(listOf("own-server", "gsk_one", ""), keys())
        assertEquals(setOf(groq.service), TokenStore(app, secret).keyedCloudSpeech())
        val stored = app.getSharedPreferences("accounts", Context.MODE_PRIVATE).all
        assertEquals(setOf("api-key-SpeechEndpoint", "api-key-groq"), stored.keys)
        assertFalse(stored.values.any { "gsk_one" in it.toString() })

        // A key of only spaces is no key, as on the desktop.
        TokenStore(app, secret).saveApiKey(groq, " ")
        assertEquals(listOf("own-server", "", ""), keys())
    }
}
