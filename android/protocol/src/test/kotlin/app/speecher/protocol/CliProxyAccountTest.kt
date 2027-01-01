package app.speecher.protocol

import org.junit.jupiter.api.Assertions.assertEquals
import org.junit.jupiter.api.Assertions.assertThrows
import org.junit.jupiter.api.Test

class CliProxyAccountTest {
    @Test
    fun `a Codex file is a ChatGPT sign-in, which expires when its token says`() {
        // {"exp":1900000000}, later than the file's own "expired".
        val access = "e30.eyJleHAiOjE5MDAwMDAwMDB9.c2ln"
        assertEquals(
            OAuthProvider.ChatGpt to
                OAuthTokens(
                    access,
                    "refresh",
                    "id",
                    1_900_000_000_000,
                    "",
                    SignInSource.CliProxyApi,
                    accountId = "account",
                ),
            cliProxyAccount(
                """{"type":"codex","id_token":"id","access_token":"$access",
                "refresh_token":"refresh","account_id":"account","email":"a@example.com",
                "last_refresh":"2026-12-31T00:00:00Z","expired":"2027-01-01T00:00:00Z"}""",
            ),
        )
    }

    @Test
    fun `a Claude file expires when it says`() {
        assertEquals(
            OAuthProvider.Claude to
                OAuthTokens(
                    "access",
                    "refresh",
                    "",
                    1_798_768_800_000,
                    "",
                    SignInSource.CliProxyApi,
                ),
            cliProxyAccount(
                """{"type":"claude","access_token":"access","refresh_token":"refresh",
                "email":"a@example.com","expired":"2027-01-01T02:00:00+00:00"}""",
            ),
        )
    }

    @Test
    fun `an Antigravity file keeps its project and the client that issued it`() {
        val file =
            """"type":"antigravity","access_token":"access","refresh_token":"refresh",
            "expires_in":3600,"timestamp":1798761600000,"project_id":"my-project""""
        val unified =
            OAuthTokens(
                "access",
                "refresh",
                "",
                1_798_765_200_000,
                "",
                SignInSource.CliProxyApi,
                projectId = "my-project",
            )
        assertEquals(
            OAuthProvider.Gemini to unified,
            cliProxyAccount("""{$file,"oauth_client":"unified"}"""),
        )
        // A file from before there were two clients names none.
        assertEquals(
            OAuthProvider.Gemini to unified.copy(unifiedClient = false),
            cliProxyAccount("{$file}"),
        )
    }

    @Test
    fun `an Antigravity file's project is a bare id, as CLI Proxy API reads it`() {
        fun project(stored: String) =
            cliProxyAccount(
                    """{"type":"antigravity","access_token":"a","project_id":"$stored"}""",
                )
                .second
                .projectId
        val ids =
            listOf(
                " Projects/my-project ",
                "projects/default-cli-project",
                "AGY-SOBI-PROJECT",
                "projects/a/b",
                "my project",
                "my-project\\n",
            )
        assertEquals(listOf("my-project", "", "", "", "", ""), ids.map(::project))
    }

    @Test
    fun `a file without a known expiry is refreshed on first use`() {
        val (_, tokens) =
            cliProxyAccount("""{"type":"claude","access_token":"a","refresh_token":"r"}""")
        assertEquals(0, tokens.expiresAtMillis)
    }

    @Test
    fun `a file that holds no usable sign-in says why`() {
        fun refusal(text: String) =
            assertThrows(IllegalArgumentException::class.java) { cliProxyAccount(text) }.message
        val other = "That isn't a CLI Proxy API account file for Claude, ChatGPT or Gemini."
        assertEquals(other, refusal("not json"))
        assertEquals(other, refusal("""{"type":"kimi","access_token":"a"}"""))
        assertEquals(
            "That account is turned off in CLI Proxy API.",
            refusal("""{"type":"claude","access_token":"a","disabled":true}"""),
        )
        assertEquals("That account file has no sign-in.", refusal("""{"type":"codex"}"""))
    }
}
