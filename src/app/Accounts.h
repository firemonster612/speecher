#pragma once

#include "core/SecretStore.h"
#include "providers/CliProxyCredentials.h"
#include "providers/SignInCheck.h"

#include <QList>
#include <QMap>
#include <QSet>
#include <QObject>
#include <QStringList>

#include <optional>

namespace speecher {

class ProviderAvailability;
class ProviderRegistry;
class SettingsStore;

// The daemon's accounts: each service's sign-in as its latest check found it,
// CLI Proxy API's account files, and which secrets are saved. Checks and
// secret reads run on workers, so the keyring and credential files never
// block the GUI thread; what a check definitely finds of a provider's sign-in
// is noted in ProviderAvailability. Nothing is read until start().
class Accounts final : public QObject {
    Q_OBJECT

public:
    // One of CLI Proxy API's account files and the login it holds, codex or
    // claude.
    struct CliProxyAccountFile {
        QString type;
        CliProxyAccount account;
        bool operator==(const CliProxyAccountFile &) const = default;
    };
    // Why a save or clear of a secret did not go through.
    struct WriteFailure {
        bool clearing = false;
        // The keyring's words, possibly empty.
        QString reason;
        bool operator==(const WriteFailure &) const = default;
    };

    Accounts(SettingsStore &settings,
             ProviderAvailability &availability,
             ProviderRegistry &registry,
             QObject *parent = nullptr);

    // Checks every sign-in, reads which secrets are saved, and from then on
    // checks the sign-ins again whenever a setting they read is saved or a
    // secret is written. Later calls do nothing.
    void start();

    // The service's latest answered check, or nothing before one answers.
    std::optional<SignInCheck> signIn(SignInService service) const;
    // Whether a check of the service is on its way; its answer replaces
    // signIn's.
    bool checking(SignInService service) const { return m_pending.contains(service); }
    // As CLI Proxy API's latest check read them.
    const QList<CliProxyAccountFile> &cliproxyAccounts() const { return m_cliproxyAccounts; }
    // By secret: whether a value is saved. A secret the keyring has not
    // answered for is absent.
    const QMap<SecretStore::Secret, bool> &savedSecrets() const { return m_savedSecrets; }
    // By secret: whether a clear the keyring refused is still to be retried.
    // The secret reads as not saved meanwhile, though the keyring may still
    // hold it. Absent like savedSecrets.
    const QMap<SecretStore::Secret, bool> &pendingClears() const { return m_pendingClears; }
    // By secret: why its last save or clear failed, until one succeeds.
    const QMap<SecretStore::Secret, WriteFailure> &writeFailures() const { return m_writeFailures; }

    // Checks the service's sign-in again, for CLI Proxy API with its account
    // files, and reads which secrets are saved again. Only the latest check
    // of a service counts.
    void recheck(SignInService service);
    // Renews an expired sign-in with its refresh token, then checks it and,
    // since renewing rewrites credentials they may share, the other services
    // and the speech providers' sign-ins.
    void renew(SignInService service);
    // Saves a secret (trimmed; an empty value changes nothing) to the
    // keychain, or for all but the OpenAI key to the settings file when no
    // keychain works, then checks the sign-ins again.
    void saveSecret(SecretStore::Secret secret, const QString &value);
    void clearSecret(SecretStore::Secret secret);
    // Saves or clears one cloud speech service's key in the secret that holds
    // them all (SecretStore::saveCloudSpeechKey), as saveSecret and
    // clearSecret do. Refused, as a write failure of CloudSpeechKeys, while
    // the keyring has not answered for the keys it would keep; clearCloudKey
    // then returns false. A save waits for that answer instead
    // (cloudKeysWaiting), and fails as the read did.
    void saveCloudKey(const QString &serviceId, const QString &key);
    bool clearCloudKey(const QString &serviceId);
    // The cloud speech services whose key waits for the keyring to answer
    // for the other services' keys before it is saved, which it then is.
    QStringList cloudKeysWaiting() const { return m_cloudKeysWaiting.keys(); }
    // The services whose keys the last save or clear of CloudSpeechKeys
    // carried, the last asked for last: those a failure or draftSettled of
    // CloudSpeechKeys is about. A save asked for while another waits carries
    // the waiting one's keys, so its services join the list.
    QStringList cloudKeyServices() const { return m_cloudKeyServices; }

signals:
    // A service's check started or answered.
    void signInsChanged();
    void cliproxyAccountsChanged();
    void secretsChanged();
    // The field is done with the value it submitted for the secret, which it
    // drops, though not what was typed since: the save went through with no
    // newer write of it waiting, or a clear from elsewhere, such as moving
    // the Custom endpoint to another server, replaced it.
    void draftSettled(SecretStore::Secret secret);

private:
    using SignInRun = SignInCheck (*)(SignInService, AppSettings, SecretStore *);

    void run(SignInService service, SignInRun signIn);
    void recheckAll();
    void readSavedSecrets();
    // Saves value, or clears the secret when it is empty. The answer comes
    // with SecretStore::saveFinished.
    void write(SecretStore::Secret secret, const QString &value);
    bool writeCloudKey(const QString &serviceId, const QString &key);
    // Saves the cloud keys that waited for the keyring's answer, or fails
    // them as the read failed.
    void saveWaitingCloudKeys(SecretStore::Secret secret, bool read);
    void secretSaveFinished(SecretStore::Secret secret, quint64 request, bool cleared, bool stored,
                            const QString &error);
    void finishWrite(SecretStore::Secret secret, bool done, bool saved, const QString &error);
    // Shows on the secret's row what a write no field asked for, or one that
    // replaced a field's, left in storage, checking no sign-in again.
    void noteOtherWrite(SecretStore::Secret secret, bool cleared, bool stored, const QString &error);
    void settingsSaved();

    SettingsStore &m_settings;
    ProviderAvailability &m_availability;
    ProviderRegistry &m_registry;
    bool m_started = false;
    QMap<SignInService, SignInCheck> m_checks;
    // The check each service waits for, by its number.
    QMap<SignInService, quint64> m_pending;
    quint64 m_lastCheck = 0;
    QList<CliProxyAccountFile> m_cliproxyAccounts;
    QMap<SecretStore::Secret, bool> m_savedSecrets;
    QMap<SecretStore::Secret, bool> m_pendingClears;
    QMap<SecretStore::Secret, WriteFailure> m_writeFailures;
    // The latest read of which secrets are saved; an earlier one's answer is
    // dropped.
    quint64 m_lastSecretRead = 0;
    // Secrets saved or cleared since that read began, which it must not
    // overwrite.
    QSet<SecretStore::Secret> m_secretsWritten;
    // Secrets whose save or clear waits for the store's answer, with the
    // number of the request each asked for last (SecretStore::saveSecret).
    QMap<SecretStore::Secret, quint64> m_saving;
    QStringList m_cloudKeyServices;
    // Keys asked to be saved before the keyring answered for the others', by
    // service.
    QMap<QString, QString> m_cloudKeysWaiting;
    // The settings the sign-ins depend on, as last checked.
    QStringList m_signInSettings;
};

} // namespace speecher
