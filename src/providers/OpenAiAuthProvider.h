#pragma once

#include "core/ProviderFailure.h"

#include <QString>

#include <optional>

namespace speecher {

class SecretStore;
struct AccountSettings;
struct RefinementSettings;
enum class OpenAiAuthMode;
enum class ChatGptSignIn;

struct OpenAiAuth {
    bool ok = false;
    QString bearerToken{};
    QString status{};
    QString organization{};
    QString project{};
    QString endpointBase{};
    QString accountId{};
    bool chatgptBackend = false;
    // Why there is no usable credential: a missing or expired sign-in unless
    // a refresh said otherwise.
    ProviderFailureKind kind = ProviderFailureKind::Unavailable;
    int httpStatus = 0;
    // The sign-in Automatic settled on; Auto (the first value) for any
    // other mode, and when nothing was found.
    OpenAiAuthMode source{};

    std::optional<ProviderFailure> failure() const
    {
        return ok ? std::nullopt : std::optional(ProviderFailure{kind, status, httpStatus});
    }
};

// What the Accounts page says about the sign-in, and whether it can be used.
struct OpenAiAuthStatus {
    QString text;
    bool ready = false;
    // As OpenAiAuth's: the sign-in Automatic settled on.
    OpenAiAuthMode source{};
};

class OpenAiAuthProvider {
public:
    explicit OpenAiAuthProvider(SecretStore *secretStore,
                                OpenAiAuthMode mode,
                                const QString &cliproxyAccount = {},
                                const QString &cliproxyDir = {},
                                const QString &settingsApiKey = {},
                                const QString &settingsStatus = {},
                                const QString &cliproxyBaseUrl = {},
                                const QString &cliproxyApiKey = {});

    // The ChatGPT sign-in every ChatGPT feature uses: Speecher's own login in
    // its helper profile, the Codex CLI's login, or a local CLI Proxy API
    // account file.
    static OpenAiAuthProvider forChatGptSignIn(const AccountSettings &accounts);
    // What to do when the sign-in is missing or refused.
    static QString signInMessage(ChatGptSignIn method);
    // Managed plan requests go through the helper, never through an HTTP credential.
    static bool usesChatGptPlan(const AccountSettings &accounts);
    // The sign-in OpenAI refinement uses with these settings; secretStore
    // reads the saved API key.
    static OpenAiAuthProvider forRefinement(SecretStore *secretStore, const AccountSettings &accounts);

    OpenAiAuth resolve(bool refreshExpired = true) const;
    OpenAiAuthStatus status() const;
    // Whether the ChatGPT sign-in last read for the mode has expired
    // by now, without reading anything: what the GUI thread asks.
    bool codexOauthExpiredAsLastRead() const;

private:
    SecretStore *m_secretStore = nullptr;
    OpenAiAuthMode m_mode;
    // CodexOauth reads Speecher's helper profile instead of the Codex CLI's login.
    bool m_speecherProfile = false;
    QString m_cliproxyAccount;
    QString m_cliproxyDir;
    QString m_settingsApiKey;
    QString m_settingsStatus;
    QString m_cliproxyBaseUrl;
    QString m_cliproxyApiKey;
};

} // namespace speecher
