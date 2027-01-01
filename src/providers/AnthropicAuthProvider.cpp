#include "providers/AnthropicAuthProvider.h"

#include "providers/ClaudeCredentials.h"
#include "providers/CliProxyCredentials.h"
#include "providers/SignInExpiry.h"

namespace speecher {

namespace {

const QString cliproxyAccountType = QStringLiteral("claude");

} // namespace

AnthropicAuth AnthropicAuthProvider::resolve(bool refreshExpired) const
{
    if (m_accounts.claudeSignIn != SignInMethod::Cliproxy) {
        const ClaudeCredentialResult credentials = ClaudeCredentials::load(credentialsPath(), refreshExpired);
        SignInExpiry::record(signInKey(), credentials.expiresAt);
        if (credentials.ok) return {true, credentials.accessToken};
        return {false, {}, !credentials.refreshToken.isEmpty(), credentials.error, credentials.kind, credentials.httpStatus};
    }
    const QString &account = m_accounts.anthropicCliproxyAccount;
    const CliProxyCredentialResult credentials = refreshExpired
        ? CliProxyCredentials::loadWithRefresh(m_accounts.cliproxyOauthDir, cliproxyAccountType, account)
        : CliProxyCredentials::load(m_accounts.cliproxyOauthDir, cliproxyAccountType, account);
    SignInExpiry::record(signInKey(), credentials.expiresAt);
    if (credentials.ok) return {true, credentials.accessToken};
    return {false, {}, !credentials.account.value(QStringLiteral("refresh_token")).toString().isEmpty(),
            credentials.error, credentials.kind, credentials.httpStatus};
}

bool AnthropicAuthProvider::expiredAsLastRead() const
{
    return SignInExpiry::lapsed(signInKey());
}

QString AnthropicAuthProvider::credentialsPath() const
{
    return m_accounts.claudeSignIn == SignInMethod::Speecher ? ClaudeCredentials::ownPath()
                                                             : m_accounts.claudeCredentialsPath;
}

QString AnthropicAuthProvider::signInKey() const
{
    if (m_accounts.claudeSignIn != SignInMethod::Cliproxy) return QStringLiteral("claude:") + credentialsPath();
    return QStringLiteral("cliproxy:claude:%1/%2").arg(m_accounts.cliproxyOauthDir, m_accounts.anthropicCliproxyAccount);
}

} // namespace speecher
