#include "providers/AnthropicAuthProvider.h"

#include "providers/ClaudeCredentials.h"
#include "providers/CliProxyCredentials.h"
#include "providers/SignInExpiry.h"

namespace speecher {

namespace {

const QString cliproxyAccountType = QStringLiteral("claude");

} // namespace

AnthropicAuthProvider AnthropicAuthProvider::forSpeech(const AccountSettings &accounts)
{
    return AnthropicAuthProvider(accounts);
}

AnthropicAuth AnthropicAuthProvider::resolve(bool refreshExpired) const
{
    if (m_accounts.anthropicAuthMode != AnthropicAuthMode::Cliproxy) {
        const ClaudeCredentialResult credentials =
            ClaudeCredentials::load(m_accounts.claudeCredentialsPath, refreshExpired);
        SignInExpiry::record(signInKey(), credentials.expiresAt);
        if (!credentials.ok) {
            return {false, {}, credentials.error, credentials.kind, credentials.httpStatus};
        }
        return {true, credentials.accessToken};
    }
    const CliProxyCredentialResult credentials = refreshExpired
        ? CliProxyCredentials::loadWithRefresh(m_accounts.cliproxyOauthDir, cliproxyAccountType,
                                               m_accounts.anthropicCliproxyAccount)
        : CliProxyCredentials::load(m_accounts.cliproxyOauthDir, cliproxyAccountType,
                                    m_accounts.anthropicCliproxyAccount);
    SignInExpiry::record(signInKey(), credentials.expiresAt);
    return {credentials.ok, credentials.ok ? credentials.accessToken : QString(), credentials.error, credentials.kind,
            credentials.httpStatus};
}

bool AnthropicAuthProvider::expiredAsLastRead() const
{
    return SignInExpiry::lapsed(signInKey());
}

QString AnthropicAuthProvider::signInKey() const
{
    if (m_accounts.anthropicAuthMode != AnthropicAuthMode::Cliproxy) {
        return QStringLiteral("claude:") + m_accounts.claudeCredentialsPath;
    }
    return QStringLiteral("cliproxy:claude:%1/%2").arg(m_accounts.cliproxyOauthDir, m_accounts.anthropicCliproxyAccount);
}

} // namespace speecher
