package app.speecher.protocol

import java.security.cert.CertificateException
import kotlinx.serialization.json.Json
import kotlinx.serialization.json.jsonObject
import mockwebserver3.MockWebServer
import okhttp3.tls.HandshakeCertificates
import okhttp3.tls.HeldCertificate
import org.junit.jupiter.api.Assertions.assertEquals
import org.junit.jupiter.api.Assertions.assertInstanceOf
import org.junit.jupiter.api.Assertions.assertThrows
import org.junit.jupiter.api.Test

class ProviderFailureTest {
    @Test
    fun `HTTP statuses are classified as on the desktop`() {
        assertEquals(
            listOf(
                ProviderFailureKind.Authentication,
                ProviderFailureKind.Authentication,
                ProviderFailureKind.RateLimited,
                ProviderFailureKind.Server,
                ProviderFailureKind.Other,
                ProviderFailureKind.Other,
            ),
            listOf(401, 403, 429, 503, 400, 404).map(::failureKindForHttpStatus),
        )
    }

    @Test
    fun `a streamed error's code decides before its type`() {
        assertEquals(
            listOf(
                ProviderFailureKind.Authentication,
                ProviderFailureKind.RateLimited,
                ProviderFailureKind.RateLimited,
                ProviderFailureKind.Server,
                ProviderFailureKind.Other,
            ),
            listOf(
                    """{"type":"invalid_request_error","code":"invalid_api_key"}""",
                    """{"type":"server_error","code":429}""",
                    """{"type":"rate_limit_error"}""",
                    """{"type":"overloaded_error"}""",
                    """{"type":"invalid_request_error","code":"model_not_found"}""",
                )
                .map { streamedErrorKind(Json.parseToJsonElement(it).jsonObject) },
        )
    }

    @Test
    fun `only failures another provider could avoid move a dictation on`() {
        assertEquals(
            setOf(
                ProviderFailureKind.Unavailable,
                ProviderFailureKind.Authentication,
                ProviderFailureKind.Network,
                ProviderFailureKind.Timeout,
                ProviderFailureKind.Server,
                ProviderFailureKind.RateLimited,
                ProviderFailureKind.TooLong,
            ),
            ProviderFailureKind.entries.filter { it.permitsFallback }.toSet(),
        )
    }

    @Test
    fun `a server whose certificate the system does not trust is a network failure`() {
        val selfSigned = HeldCertificate.Builder().addSubjectAlternativeName("localhost").build()
        MockWebServer().use { server ->
            server.useHttps(
                HandshakeCertificates.Builder()
                    .heldCertificate(selfSigned)
                    .build()
                    .sslSocketFactory(),
            )
            server.start()
            val error =
                assertThrows(Exception::class.java) {
                    httpPost(
                        "https://localhost:${server.port}/",
                        emptyMap(),
                        HttpBody("text/plain", byteArrayOf()),
                    )
                }
            assertInstanceOf(CertificateException::class.java, error.cause)
            assertEquals(ProviderFailureKind.Network, failureKind(error))
        }
    }
}
