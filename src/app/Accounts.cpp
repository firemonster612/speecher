#include "app/Accounts.h"

#include "app/ProviderAvailability.h"
#include "core/ProviderTable.h"
#include "core/SettingsStore.h"
#include "core/ProviderReadiness.h"
#include "providers/AntigravityApi.h"
#include "providers/AntigravityAuth.h"
#include "providers/BrowserSignIn.h"
#include "providers/ChatGptAccount.h"
#include "providers/ProviderProbe.h"

#include <tuple>
#include <utility>

namespace speecher {

namespace {

constexpr SignInService services[] = {
    SignInService::OpenAi, SignInService::Anthropic, SignInService::Gemini, SignInService::CliProxy};

// The providers a check of the service's sign-in answers for.
QList<ProviderId> checkedProviders(SignInService service)
{
    switch (service) {
    case SignInService::OpenAi:
        return {ProviderId::OpenAi};
    case SignInService::Anthropic:
        return {ProviderId::Claude, ProviderId::Anthropic};
    case SignInService::Gemini:
        return {ProviderId::Gemini};
    case SignInService::CliProxy:
        break;
    }
    return {};
}

// Which secrets a read found saved, and which wait for a refused clear to be
// retried; a secret the keyring did not answer for is in neither.
struct SecretPresence {
    QMap<SecretStore::Secret, bool> saved;
    QMap<SecretStore::Secret, bool> pendingClears;
};

// Tells ProviderAvailability what a check found of a provider's sign-in, for
// fallbacks and `speecher providers`. Only a definite answer counts: an
// expired token dictation may still renew says nothing.
void noteSignIn(ProviderAvailability &availability, SignInService service, const SignInCheck &check)
{
    if (check.state == SignInState::Expired) return;
    for (const ProviderId provider : checkedProviders(service)) {
        availability.noteSignIn(providerKey(provider), check.state == SignInState::SignedIn);
    }
}

} // namespace

Accounts::Accounts(SettingsStore &settings, ProviderAvailability &availability, ProviderRegistry &registry, QObject *parent)
    : QObject(parent)
    , m_settings(settings)
    , m_availability(availability)
    , m_registry(registry)
{
    auto *plan = ChatGptAccount::instance();
    connect(plan, &ChatGptAccount::accountChanged, this, [this, plan] {
        if (m_started && !plan->busy()) {
            run(SignInService::OpenAi, checkSignIn);
        }
    });
    for (const auto &[signIn, service] : {std::pair(BrowserSignIn::gemini(), SignInService::Gemini),
                                          std::pair(BrowserSignIn::claude(), SignInService::Anthropic)}) {
        connect(signIn, &BrowserSignIn::changed, this, [this, signIn, service] {
            if (m_started && !signIn->signingIn()) run(service, checkSignIn);
        });
    }
    connect(&settings, &SettingsStore::snapshotApplied, this, &Accounts::settingsSaved);
    connect(settings.secrets(), &SecretStore::saveFinished, this, &Accounts::secretSaveFinished);
}

void Accounts::start()
{
    if (std::exchange(m_started, true)) {
        return;
    }
    ChatGptAccount::instance()->check(m_settings.dictationSnapshot().accounts);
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

void Accounts::observeSignIn(const QString &providerId, bool signedIn)
{
    const std::optional<ProviderId> provider = parseProviderId(providerId);
    if (isClaude(provider)) {
        // Claude Voice and cleanup use one token.
        m_availability.noteSignIn(providerKey(ProviderId::Claude), signedIn);
        m_availability.noteSignIn(providerKey(ProviderId::Anthropic), signedIn);
        return;
    }
    m_availability.noteSignIn(providerId, signedIn);
    if (provider != ProviderId::Gemini) return;
    // Keep the panel in step. A check reads only the saved sign-in, so Google
    // is asked about one it turned down.
    const auto shown = signIn(SignInService::Gemini);
    if (signedIn == (shown && shown->state == SignInState::SignedIn)) return;
    if (signedIn) run(SignInService::Gemini, checkSignIn);
    else readGeminiModels();
}

void Accounts::renew(SignInService service)
{
    run(service, renewSignIn);
}

void Accounts::run(SignInService service, SignInRun signIn)
{
    if (service == SignInService::OpenAi) {
        // ChatGptAccount checks this account for speech, and its answer runs
        // this again.
        auto *plan = ChatGptAccount::instance();
        if (plan->busy()) {
            m_pending.insert(service, ++m_lastCheck);
            emit signInsChanged();
            return;
        }
        m_pending.remove(service);
        const SignInCheck check{plan->signedIn() ? SignInState::SignedIn : SignInState::Missing,
                                plan->signedIn() ? plan->label() : plan->error()};
        m_checks.insert(service, check);
        noteSignIn(m_availability, service, check);
        emit signInsChanged();
        return;
    }
    const quint64 number = ++m_lastCheck;
    m_pending.insert(service, number);
    emit signInsChanged();
    runProviderProbe<SignInCheck>(
        this, this,
        [service, signIn, accounts = m_settings.dictationSnapshot().accounts] { return signIn(service, accounts); },
        [this, service, number, renewing = signIn == renewSignIn](const SignInCheck &answer) {
            const bool latest = m_pending.value(service) == number;
            if (latest) {
                m_pending.remove(service);
                const bool filesChanged = service == SignInService::CliProxy && m_checks.value(service).files != answer.files;
                m_checks.insert(service, answer);
                if (filesChanged) emit cliproxyAccountsChanged();
                noteSignIn(m_availability, service, answer);
                emit signInsChanged();
                if (service == SignInService::Gemini && answer.state == SignInState::SignedIn) {
                    if (!answer.models.isEmpty()) {
                        setGeminiModels(answer.models, true);
                    } else {
                        if (m_geminiRunsOnlyListed) setGeminiModels({});
                        readGeminiModels();
                    }
                }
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

// Asks Google, which also shows a sign-in it has since turned down.
void Accounts::readGeminiModels()
{
    const AccountSettings accounts = m_settings.dictationSnapshot().accounts;
    runProviderProbe<GeminiCatalog>(
        this, this,
        [accounts] {
            const AntigravityAuthResult loaded = AntigravityAuth::load(accounts);
            return loaded.failure ? GeminiCatalog{.failure = loaded.failure} : AntigravityApi::listModels(loaded.login);
        },
        [this, accounts](const GeminiCatalog &listed) {
            if (!sameGeminiSignIn(accounts, m_settings.dictationSnapshot().accounts)) return;
            if (listed.failure && listed.failure->kind == ProviderFailureKind::Authentication) {
                const SignInCheck refused{SignInState::Missing, listed.failure->message};
                m_checks.insert(SignInService::Gemini, refused);
                noteSignIn(m_availability, SignInService::Gemini, refused);
                emit signInsChanged();
            }
            if (!listed.models.isEmpty()) setGeminiModels(listed.models);
        });
}

void Accounts::setGeminiModels(const QList<RefinementModel> &models, bool onlyThese)
{
    if (models == m_geminiModels && onlyThese == m_geminiRunsOnlyListed) return;
    m_geminiModels = models;
    m_geminiRunsOnlyListed = onlyThese;
    emit geminiModelsChanged();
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
    const std::optional<quint64> request = m_settings.secrets()->saveCloudSpeechKey(serviceId, key);
    // A save asked for while another waits carries that one's keys too.
    if (!m_saving.contains(secret)) {
        m_cloudKeyServices.clear();
    }
    m_cloudKeyServices.removeAll(serviceId);
    m_cloudKeyServices.append(serviceId);
    if (request) {
        m_saving.insert(secret, *request);
        emit secretsChanged();
        return true;
    }
    const QString failure = m_settings.secrets()->readFailure(secret);
    finishWrite(secret, false, !key.isEmpty(),
                failure.isEmpty() ? QStringLiteral("Speecher has not read your other keys from the keyring yet") : failure);
    return false;
}

void Accounts::write(SecretStore::Secret secret, const QString &value)
{
    m_saving.insert(secret, m_settings.secrets()->saveSecret(secret, value));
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
    if (fieldWaited) {
        emit secretsChanged();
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
}

void Accounts::settingsSaved(const AppSettings &previous)
{
    const AppSettings settings = m_settings.dictationSnapshot();
    const AccountSettings &accounts = settings.accounts;
    const AccountSettings &before = previous.accounts;
    const bool geminiChanged = !sameGeminiSignIn(accounts, before);
    const bool claudeChanged = !sameClaudeSignIn(accounts, before) || accounts.claudeCredentialsPath != before.claudeCredentialsPath;
    if (geminiChanged) {
        m_checks.remove(SignInService::Gemini);
        setGeminiModels({});
        m_availability.forgetSignIn(providerKey(ProviderId::Gemini));
    }
    if (claudeChanged) {
        m_checks.remove(SignInService::Anthropic);
        m_availability.forgetSignIn(providerKey(ProviderId::Claude));
        m_availability.forgetSignIn(providerKey(ProviderId::Anthropic));
    }
    if (!sameChatGptSignIn(accounts, before)) {
        m_availability.recheckChatGptSignIn(m_registry, settings);
    }

    if (!m_started) return;
    if (geminiChanged) run(SignInService::Gemini, checkSignIn);
    if (claudeChanged) run(SignInService::Anthropic, checkSignIn);
    if (accounts.cliproxyOauthDir != before.cliproxyOauthDir
        || accounts.openAiCliproxyAccount != before.openAiCliproxyAccount
        || accounts.anthropicCliproxyAccount != before.anthropicCliproxyAccount
        || accounts.geminiCliproxyAccount != before.geminiCliproxyAccount
        || (signInInUse(SignInService::CliProxy, settings) && !signInInUse(SignInService::CliProxy, previous))) {
        run(SignInService::CliProxy, checkSignIn);
    }
}

} // namespace speecher
