#include "frontend/quick/host/QuickAccounts.h"

#include "app/Accounts.h"
#include "app/ApplicationController.h"
#include "app/LocalSetup.h"
#include "core/CloudSpeechServices.h"
#include "core/SettingsStore.h"
#include "frontend/quick/host/QmlValues.h"
#include "providers/BrowserSignIn.h"
#include "providers/ChatGptAccount.h"
#include "providers/CodexAppServer.h"

#include <QDebug>


namespace speecher {

namespace {

const struct ServiceRow {
    const char *id;
    const char *name;
    SignInService service;
} serviceRows[] = {
    {"openai", "ChatGPT", SignInService::OpenAi},
    {"anthropic", "Claude", SignInService::Anthropic},
    {"gemini-ai", "Gemini", SignInService::Gemini},
    {"cliproxy", "CLI Proxy API", SignInService::CliProxy},
};

// The schema's secret rows, each one SecretStore entry.
const struct SecretRow {
    const char *id;
    SecretStore::Secret secret;
} secretRows[] = {
    {"speechEndpointApiKey", SecretStore::Secret::SpeechEndpointKey},
    {"refinementEndpointApiKey", SecretStore::Secret::RefinementEndpointKey},
};

// The services Speecher signs in to with the browser itself.
const struct BrowserRow {
    const char *id;
    BrowserSignIn *(*signIn)();
} browserRows[] = {
    {"gemini-ai", &BrowserSignIn::gemini},
    {"anthropic", &BrowserSignIn::claude},
};

constexpr IdPair<SignInState> signInStates[]{
    {SignInState::SignedIn, "signedIn"},
    {SignInState::Expired, "expired"},
    {SignInState::Missing, "missing"},
};

QString accountState(const CliProxyAccount &account)
{
    if (account.missing) {
        return QStringLiteral("missing");
    }
    if (account.disabled) {
        return QStringLiteral("disabled");
    }
    if (!account.problem.isEmpty()) {
        return QStringLiteral("unusable");
    }
    return account.expired ? QStringLiteral("expired") : QStringLiteral("signedIn");
}

// A secret map by row id, from one keyed by secret; a secret it lacks is
// absent.
template <typename Value, typename Convert>
QVariantMap bySecretRow(const QMap<SecretStore::Secret, Value> &values, Convert convert)
{
    QVariantMap rows;
    for (const SecretRow &row : secretRows) {
        if (const auto value = values.constFind(row.secret); value != values.cend()) {
            rows.insert(QLatin1String(row.id), convert(*value));
        }
    }
    return rows;
}

} // namespace

QuickAccounts::QuickAccounts(ApplicationController *controller, QObject *parent)
    : QObject(parent)
    , m_controller(controller)
    , m_accounts(controller->accounts())
{
    connect(ChatGptAccount::instance(), &ChatGptAccount::accountChanged, this, &QuickAccounts::chatGptChanged);
    for (const auto &browser : browserRows) {
        connect(browser.signIn(), &BrowserSignIn::changed, this, &QuickAccounts::browserSignInsChanged);
    }
    connect(m_accounts, &Accounts::signInsChanged, this, &QuickAccounts::readServices);
    connect(m_accounts, &Accounts::cliproxyAccountsChanged, this, &QuickAccounts::cliproxyAccountsChanged);
    connect(m_accounts, &Accounts::secretsChanged, this, &QuickAccounts::secretsChanged);
    connect(m_accounts, &Accounts::draftSettled, this, [this](SecretStore::Secret secret) {
        if (secret == SecretStore::Secret::CloudSpeechKeys) {
            for (const QString &id : m_accounts->cloudKeyServices()) {
                emit cloudKeySettled(id);
            }
        }
        for (const SecretRow &row : secretRows) {
            if (row.secret == secret) {
                emit draftSettled(QLatin1String(row.id));
            }
        }
    });
    connect(controller->settings(), &SettingsStore::snapshotApplied, this, &QuickAccounts::readServices);
    // Setup's fallback offer saves providers without a snapshot, so which
    // sign-ins are in use may change with it.
    connect(controller->localSetup(), &LocalSetup::changed, this, &QuickAccounts::readServices);
    readServices();
}

QuickAccounts *QuickAccounts::create(QQmlEngine *engine, QJSEngine *jsEngine)
{
    QuickAccounts *accounts = HostSingleton::create(engine, jsEngine);
    if (accounts) {
        accounts->m_accounts->start();
    }
    return accounts;
}

void QuickAccounts::readServices()
{
    const AppSettings settings = m_controller->settings()->dictationSnapshot();
    QVariantList services;
    for (const ServiceRow &row : serviceRows) {
        const std::optional<SignInCheck> found = m_accounts->signIn(row.service);
        const bool checking = m_accounts->checking(row.service) || !found;
        const SignInCheck check = found.value_or(SignInCheck{});
        services.append(QVariantMap{
            {QStringLiteral("id"), QLatin1String(row.id)},
            {QStringLiteral("name"), QLatin1String(row.name)},
            {QStringLiteral("state"), checking ? QStringLiteral("checking") : idOf(signInStates, check.state)},
            {QStringLiteral("found"), found ? idOf(signInStates, check.state) : QString()},
            {QStringLiteral("detail"), check.detail},
            {QStringLiteral("directory"), check.directory},
            {QStringLiteral("inUse"), signInInUse(row.service, settings)},
        });
    }
    if (services != m_services) {
        m_services = services;
        emit servicesChanged();
    }
}

QVariantList QuickAccounts::cliproxyAccounts() const
{
    QVariantList accounts;
    const auto check = m_accounts->signIn(SignInService::CliProxy);
    if (!check) return {};
    for (const auto &[type, files] : check->files.asKeyValueRange()) {
        for (const auto &file : files) {
            accounts.append(QVariantMap{{"id", file.fileName}, {"type", type}, {"label", file.label},
                                        {"state", accountState(file)}});
        }
    }
    return accounts;
}

QVariantMap QuickAccounts::savedSecrets() const
{
    return bySecretRow(m_accounts->savedSecrets(), [](bool saved) { return saved; });
}

QVariantMap QuickAccounts::pendingClears() const
{
    return bySecretRow(m_accounts->pendingClears(), [](bool pending) { return pending; });
}

QVariantMap QuickAccounts::secretErrors() const
{
    return bySecretRow(m_accounts->writeFailures(), [](const Accounts::WriteFailure &failure) {
        return QVariantMap{
            {QStringLiteral("action"), failure.clearing ? QStringLiteral("clear") : QStringLiteral("save")},
            {QStringLiteral("reason"), failure.reason},
        };
    });
}

QVariantMap QuickAccounts::chatGpt() const
{
    auto *plan = ChatGptAccount::instance();
    return {{"available", CodexAppServer::available()}, {"method", signInMethodName(plan->method())},
            {"signedIn", plan->signedIn()}, {"signingIn", plan->signingIn()}, {"signingOut", plan->signingOut()},
            {"account", plan->label()}, {"busy", plan->busy()}, {"error", plan->error()}};
}

void QuickAccounts::checkChatGptSignIn()
{
    ChatGptAccount::instance()->check(m_controller->settings()->dictationSnapshot().accounts);
}
void QuickAccounts::startChatGpt() { ChatGptAccount::instance()->signIn(); }
void QuickAccounts::cancelChatGpt() { ChatGptAccount::instance()->cancelSignIn(); }
void QuickAccounts::signOutChatGpt() { ChatGptAccount::instance()->signOut(); }

QVariantMap QuickAccounts::browserSignIns() const
{
    QVariantMap signIns;
    for (const BrowserRow &row : browserRows) {
        signIns.insert(QLatin1String(row.id),
                       QVariantMap{{"signingIn", row.signIn()->signingIn()}, {"error", row.signIn()->error()}});
    }
    return signIns;
}

void QuickAccounts::startBrowserSignIn(const QString &id)
{
    if (const BrowserRow *row = findRow(browserRows, id)) row->signIn()->signIn();
}

void QuickAccounts::cancelBrowserSignIn(const QString &id)
{
    if (const BrowserRow *row = findRow(browserRows, id)) row->signIn()->cancelSignIn();
}

void QuickAccounts::signOutBrowser(const QString &id)
{
    if (const BrowserRow *row = findRow(browserRows, id)) row->signIn()->signOut();
}

QVariantMap QuickAccounts::cloudKeyErrors() const
{
    const auto failure = m_accounts->writeFailures().constFind(SecretStore::Secret::CloudSpeechKeys);
    if (failure == m_accounts->writeFailures().cend()) {
        return {};
    }
    const QVariantMap error{
        {QStringLiteral("action"), failure->clearing ? QStringLiteral("clear") : QStringLiteral("save")},
        {QStringLiteral("reason"), failure->reason},
    };
    QVariantMap errors;
    for (const QString &id : m_accounts->cloudKeyServices()) {
        errors.insert(id, error);
    }
    return errors;
}

QStringList QuickAccounts::cloudKeysSaving() const
{
    return m_accounts->saving(SecretStore::Secret::CloudSpeechKeys) ? m_accounts->cloudKeyServices() : QStringList();
}

void QuickAccounts::saveCloudKey(const QString &id, const QString &key)
{
    if (findCloudSpeechService(id)) {
        m_accounts->saveCloudKey(id, key);
    } else {
        qWarning().noquote() << "Accounts.saveCloudKey:" << id << "is not a cloud speech service";
    }
}

void QuickAccounts::clearCloudKey(const QString &id)
{
    if (findCloudSpeechService(id)) {
        m_accounts->clearCloudKey(id);
    } else {
        qWarning().noquote() << "Accounts.clearCloudKey:" << id << "is not a cloud speech service";
    }
}

void QuickAccounts::recheck(const QString &id)
{
    if (const ServiceRow *row = findRow(serviceRows, id)) {
        m_accounts->recheck(row->service);
    } else {
        qWarning().noquote() << "Accounts: no service" << id;
    }
}

void QuickAccounts::renew(const QString &id)
{
    if (const ServiceRow *row = findRow(serviceRows, id)) {
        m_accounts->renew(row->service);
    } else {
        qWarning().noquote() << "Accounts: no service" << id;
    }
}

void QuickAccounts::saveSecret(const QString &rowId, const QString &value)
{
    if (const SecretRow *row = findRow(secretRows, rowId)) {
        m_accounts->saveSecret(row->secret, value);
    } else {
        qWarning().noquote() << "Accounts.saveSecret:" << rowId << "is not a secret";
    }
}

void QuickAccounts::clearSecret(const QString &rowId)
{
    if (const SecretRow *row = findRow(secretRows, rowId)) {
        m_accounts->clearSecret(row->secret);
    } else {
        qWarning().noquote() << "Accounts.clearSecret:" << rowId << "is not a secret";
    }
}

} // namespace speecher
