#pragma once

#include "frontend/quick/host/HostSingleton.h"

#include <QObject>
#include <QQmlEngine>
#include <QVariantList>
#include <QVariantMap>

namespace speecher {

class Accounts;
class ApplicationController;
struct AppSettings;

// The UI's Accounts singleton: the daemon's Accounts as QML values, by the
// schema's row ids. It saves and clears secrets through them but never hands
// one to QML. Its wording is the UI's (Words, the Accounts page); a service's
// detail is core's status line.
class QuickAccounts final : public QObject, public HostSingleton<QuickAccounts> {
    Q_OBJECT
    QML_NAMED_ELEMENT(Accounts)
    QML_SINGLETON
    // [{ id, name, state, found, detail, directory, inUse }] for openai,
    // anthropic, gemini-ai and cliproxy. state is signedIn, expired, missing
    // or checking. found is the last check's
    // state, which the rest describe: detail is core's line and directory the
    // CLI Proxy API account directory it reads, each possibly empty; they stay
    // until the next check answers. inUse says the settings sign in through
    // it (signInInUse).
    // The speech providers' sign-ins (Codex, Claude Voice) are
    // ProviderAvailability's, which Models shows; renewing a service checks
    // those again.
    Q_PROPERTY(QVariantList services READ services NOTIFY servicesChanged)
    // [{ id, type, label, state }]: the file name, codex, claude or
    // antigravity, the account it holds, and signedIn, expired, disabled, unusable (a file
    // dictation would refuse) or missing (chosen but gone).
    Q_PROPERTY(QVariantList cliproxyAccounts READ cliproxyAccounts NOTIFY cliproxyAccountsChanged)
    // By secret row id: whether a value is saved. A secret the keyring could
    // not answer for is absent.
    Q_PROPERTY(QVariantMap savedSecrets READ savedSecrets NOTIFY secretsChanged)
    // By secret row id: whether a clear the keyring refused is still to be
    // retried. The secret reads as not saved meanwhile, though the keyring
    // may still hold it.
    Q_PROPERTY(QVariantMap pendingClears READ pendingClears NOTIFY secretsChanged)
    // By secret row id: { action, reason } for its last save or clear that
    // failed. action is save or clear, reason the keyring's words, possibly
    // empty.
    Q_PROPERTY(QVariantMap secretErrors READ secretErrors NOTIFY secretsChanged)
    // By cloud speech service id: { action, reason } for the last save or
    // clear of its key that failed, as secretErrors. Only the services the
    // failed request carried have one: the one saved or cleared last, and
    // any whose save still waited when it was asked for.
    Q_PROPERTY(QVariantMap cloudKeyErrors READ cloudKeyErrors NOTIFY secretsChanged)
    // The cloud speech services whose key a save under way carries.
    Q_PROPERTY(QStringList cloudKeysSaving READ cloudKeysSaving NOTIFY secretsChanged)
    // The ChatGPT sign-in's account: { available, method (as chatGptSignIn
    // names it), signedIn, signingIn, signingOut, account, busy, error }.
    Q_PROPERTY(QVariantMap chatGpt READ chatGpt NOTIFY chatGptChanged)
    // Speecher's own sign-ins under way, by service id (gemini-ai and
    // anthropic): { signingIn, error }. services says which are signed in.
    Q_PROPERTY(QVariantMap browserSignIns READ browserSignIns NOTIFY browserSignInsChanged)

public:
    explicit QuickAccounts(ApplicationController *controller, QObject *parent = nullptr);

    // The engine's instance: the one the host made before loading any QML.
    // The first page to ask starts the checks, so a daemon whose window never
    // opens never reads the keyring for them.
    static QuickAccounts *create(QQmlEngine *, QJSEngine *);

    QVariantList services() const { return m_services; }
    QVariantList cliproxyAccounts() const;
    QVariantMap savedSecrets() const;
    QVariantMap pendingClears() const;
    QVariantMap secretErrors() const;
    QVariantMap chatGpt() const;
    Q_INVOKABLE void checkChatGptSignIn();
    Q_INVOKABLE void startChatGpt();
    Q_INVOKABLE void cancelChatGpt();
    Q_INVOKABLE void signOutChatGpt();
    QVariantMap browserSignIns() const;
    Q_INVOKABLE void startBrowserSignIn(const QString &id);
    Q_INVOKABLE void cancelBrowserSignIn(const QString &id);
    Q_INVOKABLE void signOutBrowser(const QString &id);
    QVariantMap cloudKeyErrors() const;
    QStringList cloudKeysSaving() const;

    // Accounts::recheck, renew, saveSecret and clearSecret by id.
    Q_INVOKABLE void recheck(const QString &id);
    Q_INVOKABLE void renew(const QString &id);
    Q_INVOKABLE void saveSecret(const QString &rowId, const QString &value);
    Q_INVOKABLE void clearSecret(const QString &rowId);
    // A cloud speech service's key, by its id (Models.cloudServices),
    // through Accounts::saveCloudKey and clearCloudKey. Write-only, as the
    // other secrets: QML never reads a key back, only whether one is saved
    // (Models.cloudServices' keySaved).
    Q_INVOKABLE void saveCloudKey(const QString &id, const QString &key);
    Q_INVOKABLE void clearCloudKey(const QString &id);

signals:
    void chatGptChanged();
    void browserSignInsChanged();
    void servicesChanged();
    void cliproxyAccountsChanged();
    void secretsChanged();
    // The row's field is done with the value it submitted (Accounts::draftSettled).
    void draftSettled(const QString &rowId);
    // A cloud service's key field is done with the key it submitted.
    void cloudKeySettled(const QString &id);

private:
    // Reads services again, as a check, a save or Local setup changed them,
    // and says servicesChanged when they did. QML reads services many
    // times a page, and each read of the settings decodes all of them.
    void readServices();

    ApplicationController *m_controller;
    Accounts *m_accounts;
    QVariantList m_services;
};

} // namespace speecher
