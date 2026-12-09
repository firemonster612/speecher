#include "app/Accounts.h"

#include "app/ProviderAvailability.h"
#include "core/ProviderTable.h"
#include "core/SettingsStore.h"
#include "providers/ProviderProbe.h"
#include "providers/ProviderSignIn.h"

#include <tuple>
#include <utility>

namespace speecher {

namespace {

constexpr SignInService services[] = {SignInService::OpenAi, SignInService::Anthropic, SignInService::CliProxy};

// The refinement provider whose sign-in the service is, if any.
std::optional<ProviderId> refinementProvider(SignInService service)
{
    switch (service) {
    case SignInService::OpenAi:
        return ProviderId::OpenAi;
    case SignInService::Anthropic:
        return ProviderId::Anthropic;
    case SignInService::CliProxy:
        break;
    }
    return std::nullopt;
}

const QString cliproxyAccountTypes[] = {QStringLiteral("codex"), QStringLiteral("claude")};

// CLI Proxy API's account files. Parses each file: worker threads only.
QList<Accounts::CliProxyAccountFile> readCliproxyAccounts(SettingsStore &store)
{
    const ProviderSignIn signIn(store);
    QList<Accounts::CliProxyAccountFile> files;
    for (const QString &type : cliproxyAccountTypes) {
        for (const CliProxyAccount &account : signIn.accounts(type)) {
            files.append({type, account});
        }
    }
    return files;
}

// What a check's worker hands back.
struct ServiceAnswer {
    SignInCheck signIn;
    // CLI Proxy API's account files, read for its own check only.
    QList<Accounts::CliProxyAccountFile> accounts;
};

// Which secrets a read found saved, and which wait for a refused clear to be
// retried; a secret the keyring did not answer for is in neither.
struct SecretPresence {
    QMap<SecretStore::Secret, bool> saved;
    QMap<SecretStore::Secret, bool> pendingClears;
};

// Saves value, or clears the secret when it is empty, and returns the
// request's number. The OpenAI key never falls back to the settings file, so
// it goes through saveApiKey either way.
quint64 storeSecret(SecretStore *secrets, SecretStore::Secret secret, const QString &value)
{
    return secret == SecretStore::Secret::OpenAiApiKey ? secrets->saveApiKey(value)
                                                       : secrets->saveSecret(secret, value);
}

// Tells ProviderAvailability what a check found of a provider's sign-in, for
// fallbacks and `speecher providers`. Only a definite answer counts: an
// expired token dictation may still renew, or a keyring that did not answer,
// says nothing.
void noteSignIn(ProviderAvailability &availability, std::optional<ProviderId> provider, const SignInCheck &check)
{
    if (!provider || (check.state != SignInState::SignedIn && check.state != SignInState::Missing)) {
        return;
    }
    availability.noteSignIn(providerKey(*provider), check.state == SignInState::SignedIn);
}

// The settings a sign-in check reads, other than secrets.
QStringList signInSettings(const AppSettings &settings)
{
    const AccountSettings &accounts = settings.accounts;
    return {openAiAuthModeName(accounts.openAiAuthMode), accounts.openAiCliproxyAccount,
            anthropicAuthModeName(accounts.anthropicAuthMode),
            accounts.anthropicCliproxyAccount, accounts.cliproxyOauthDir, accounts.cliproxyBaseUrl,
            accounts.claudeCredentialsPath};
}

} // namespace

Accounts::Accounts(SettingsStore &settings, ProviderAvailability &availability, ProviderRegistry &registry, QObject *parent)
    : QObject(parent)
    , m_settings(settings)
    , m_availability(availability)
    , m_registry(registry)
{
    connect(&settings, &SettingsStore::snapshotApplied, this, &Accounts::settingsSaved);
    connect(settings.secrets(), &SecretStore::saveFinished, this, &Accounts::secretSaveFinished);
    connect(settings.secrets(), &SecretStore::readFinished, this, &Accounts::saveWaitingCloudKeys);
}

void Accounts::start()
{
    if (std::exchange(m_started, true)) {
        return;
    }
    m_signInSettings = signInSettings(m_settings.dictationSnapshot());
    readSavedSecrets();
    recheckAll();
}

std::optional<SignInCheck> Accounts::signIn(SignInService service) const
{
    const auto check = m_checks.constFind(service);
    if (check == m_checks.cend()) {
        return std::nullopt;
    }
    return *check;
}

void Accounts::recheck(SignInService service)
{
    readSavedSecrets();
    run(service, checkSignIn);
}

void Accounts::renew(SignInService service)
{
    run(service, renewSignIn);
}

void Accounts::run(SignInService service, SignInRun signIn)
{
    const quint64 number = ++m_lastCheck;
    m_pending.insert(service, number);
    emit signInsChanged();
    runProviderProbe<ServiceAnswer>(
        this,
        this,
        [service, signIn] {
            // This thread's own store, so the keyring is read here and never
            // through the daemon's cache.
            SettingsStore store;
            const AppSettings settings = store.dictationSnapshot();
            ServiceAnswer answer{signIn(service, settings, store.secrets())};
            if (service == SignInService::CliProxy) {
                answer.accounts = readCliproxyAccounts(store);
            }
            return answer;
        },
        [this, service, number, renewing = signIn == renewSignIn](const ServiceAnswer &answer) {
            const bool latest = m_pending.value(service) == number;
            if (latest) {
                m_pending.remove(service);
                m_checks.insert(service, answer.signIn);
                if (service == SignInService::CliProxy && answer.accounts != m_cliproxyAccounts) {
                    m_cliproxyAccounts = answer.accounts;
                    emit cliproxyAccountsChanged();
                }
                noteSignIn(m_availability, refinementProvider(service), answer.signIn);
                emit signInsChanged();
            }
            if (!renewing) {
                return;
            }
            // Renewing rewrote credentials the others may read: Codex's and
            // Claude's files, or CLI Proxy API's account files. A check that
            // superseded the renewal may have read them before it rewrote
            // them, so the service itself is checked again too. The speech
            // providers dictate with the same credentials.
            for (const SignInService other : services) {
                if (!latest || other != service) {
                    run(other, checkSignIn);
                }
            }
            m_availability.checkSpeechSignIns(m_registry, m_settings.dictationSnapshot());
        });
}

void Accounts::recheckAll()
{
    for (const SignInService service : services) {
        run(service, checkSignIn);
    }
}

void Accounts::readSavedSecrets()
{
    const quint64 number = ++m_lastSecretRead;
    m_secretsWritten.clear();
    runProviderProbe<SecretPresence>(
        this,
        this,
        [] {
            SettingsStore store;
            SecretPresence presence;
            // Every secret SecretStore keeps; the last one sizes the enum.
            for (int i = 0; i <= int(SecretStore::Secret::CloudSpeechKeys); ++i) {
                const auto secret = SecretStore::Secret(i);
                const bool present = !store.secrets()->secret(secret).isEmpty();
                if (store.secrets()->isSecretKnown(secret)) {
                    presence.saved.insert(secret, present);
                    presence.pendingClears.insert(secret, store.secrets()->deletionPending(secret));
                }
            }
            return presence;
        },
        [this, number](const SecretPresence &presence) {
            if (number != m_lastSecretRead) {
                return;
            }
            for (auto it = presence.saved.cbegin(); it != presence.saved.cend(); ++it) {
                if (!m_secretsWritten.contains(it.key())) {
                    m_savedSecrets.insert(it.key(), it.value());
                    m_pendingClears.insert(it.key(), presence.pendingClears.value(it.key()));
                }
            }
            emit secretsChanged();
        });
}

void Accounts::saveSecret(SecretStore::Secret secret, const QString &value)
{
    const QString cleaned = value.trimmed();
    if (!cleaned.isEmpty()) {
        write(secret, cleaned);
    }
}

void Accounts::clearSecret(SecretStore::Secret secret)
{
    write(secret, {});
}

void Accounts::saveCloudKey(const QString &serviceId, const QString &key)
{
    if (const QString cleaned = key.trimmed(); !cleaned.isEmpty()) {
        writeCloudKey(serviceId, cleaned);
    }
}

bool Accounts::clearCloudKey(const QString &serviceId)
{
    return writeCloudKey(serviceId, {});
}

bool Accounts::writeCloudKey(const QString &serviceId, const QString &key)
{
    const auto secret = SecretStore::Secret::CloudSpeechKeys;
    SecretStore *secrets = m_settings.secrets();
    const std::optional<quint64> request = secrets->saveCloudSpeechKey(serviceId, key);
    if (!request) {
        // A write now would drop the keys the keyring holds for the others,
        // so a save waits for the read this starts.
        secrets->secret(secret);
        m_cloudKeysWaiting.remove(serviceId);
        if (!key.isEmpty() && secrets->readUnderWay(secret)) {
            m_cloudKeysWaiting.insert(serviceId, key);
            emit secretsChanged();
            return true;
        }
    }
    // A save asked for while another waits carries that one's keys too.
    if (!m_saving.contains(secret)) {
        m_cloudKeyServices.clear();
    }
    m_cloudKeyServices.removeAll(serviceId);
    m_cloudKeyServices.append(serviceId);
    if (request) {
        m_saving.insert(secret, *request);
        return true;
    }
    const QString failure = secrets->readFailure(secret);
    finishWrite(secret, false, !key.isEmpty(),
                failure.isEmpty() ? QStringLiteral("Speecher has not read your other keys from the keyring yet") : failure);
    return false;
}

void Accounts::saveWaitingCloudKeys(SecretStore::Secret secret, bool read)
{
    if (secret != SecretStore::Secret::CloudSpeechKeys || m_cloudKeysWaiting.isEmpty()) {
        return;
    }
    const QMap<QString, QString> waiting = std::exchange(m_cloudKeysWaiting, {});
    if (!read) {
        m_cloudKeyServices = waiting.keys();
        finishWrite(secret, false, true, m_settings.secrets()->readFailure(secret));
        return;
    }
    for (auto it = waiting.cbegin(); it != waiting.cend(); ++it) {
        writeCloudKey(it.key(), it.value());
    }
    emit secretsChanged();
}

void Accounts::write(SecretStore::Secret secret, const QString &value)
{
    m_saving.insert(secret, storeSecret(m_settings.secrets(), secret, value));
}

// The store answers only a secret's newest request, so a field lets go of
// its key once the save it asked for last is kept. One a newer request from
// elsewhere replaced was never written: the field stops waiting and keeps
// its key, unless what replaced it was a clear, as a server change makes:
// the key the field still holds was entered for the server before.
void Accounts::secretSaveFinished(SecretStore::Secret secret, quint64 request, bool cleared, bool stored,
                                  const QString &error)
{
    const auto waiting = m_saving.constFind(secret);
    const bool fieldWaited = waiting != m_saving.cend();
    const bool own = fieldWaited && *waiting == request;
    if (fieldWaited) {
        m_saving.erase(waiting);
    }
    if (own) {
        finishWrite(secret, stored, !cleared, error);
        if (stored && !cleared) {
            emit draftSettled(secret);
        }
        return;
    }
    noteOtherWrite(secret, cleared, stored, error);
    if (fieldWaited && cleared) {
        emit draftSettled(secret);
    }
}

void Accounts::noteOtherWrite(SecretStore::Secret secret, bool cleared, bool stored, const QString &error)
{
    const auto state = [this, secret] {
        return std::tuple(m_savedSecrets.value(secret, true), m_savedSecrets.contains(secret),
                          m_pendingClears.value(secret), m_writeFailures.contains(secret),
                          m_writeFailures.value(secret));
    };
    const auto before = state();
    m_secretsWritten.insert(secret);
    m_pendingClears.insert(secret, m_settings.secrets()->deletionPending(secret));
    if (stored) {
        m_writeFailures.remove(secret);
        m_savedSecrets.insert(secret, !cleared);
    } else {
        // A refused clear still hides the key (deletionPending).
        if (cleared) {
            m_savedSecrets.insert(secret, false);
        }
        m_writeFailures.insert(secret, {cleared, error});
    }
    if (state() != before) {
        emit secretsChanged();
    }
}

void Accounts::finishWrite(SecretStore::Secret secret, bool done, bool saved, const QString &error)
{
    m_secretsWritten.insert(secret);
    SecretStore *secrets = m_settings.secrets();
    m_pendingClears.insert(secret, secrets->deletionPending(secret));
    if (done) {
        m_savedSecrets.insert(secret, saved);
        m_writeFailures.remove(secret);
    } else {
        m_writeFailures.insert(secret, {!saved, error});
    }
    emit secretsChanged();
    if (done && m_started) {
        recheckAll();
    }
}

void Accounts::settingsSaved()
{
    if (!m_started) {
        return;
    }
    const QStringList settings = signInSettings(m_settings.dictationSnapshot());
    if (settings == m_signInSettings) {
        return;
    }
    m_signInSettings = settings;
    recheckAll();
}

} // namespace speecher
