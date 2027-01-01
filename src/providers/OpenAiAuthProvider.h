#pragma once

#include "core/AppSettings.h"
#include "core/ProviderFailure.h"

#include <QString>

#include <optional>

namespace speecher {

struct OpenAiAuth {
    bool ok = false;
    QString bearerToken{};
    QString status{};
    QString accountId{};
    // Where the Codex CLI sends this login's requests, when not to OpenAI.
    QString baseUrl{};
    // Why there is no usable credential: a missing or expired sign-in unless
    // a refresh said otherwise.
    ProviderFailureKind kind = ProviderFailureKind::Unavailable;
    int httpStatus = 0;
};

// The ChatGPT sign-in every ChatGPT feature uses: Speecher's own login in its
// helper profile, the Codex CLI's login, or a local CLI Proxy API account file.
class OpenAiAuthProvider {
public:
    explicit OpenAiAuthProvider(const AccountSettings &accounts);

    // What to do when the sign-in is missing or refused.
    static QString signInMessage(SignInMethod method);

    OpenAiAuth resolve(bool refreshExpired = true) const;
    // Whether the sign-in last read has expired by now, without reading
    // anything: what the GUI thread asks.
    bool expiredAsLastRead() const;

private:
    QString signInKey() const;

    SignInMethod m_method;
    QString m_cliproxyAccount;
    QString m_cliproxyDir;
};

} // namespace speecher
