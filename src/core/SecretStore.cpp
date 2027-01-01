#include "core/SecretStore.h"

#include "core/CloudSpeechServices.h"
#include "core/EndpointUrl.h"
#include "core/SettingsStore.h"
#include "core/settings/SettingsKeys.h"

#include <QCoreApplication>
#include <QDebug>
#include <QMutex>
#include <QSemaphore>
#include <QStandardPaths>
#include <QThread>
#include <QTimer>

#include <algorithm>
#include <iterator>
#include <memory>
#include <optional>

#ifdef SPEECHER_WITH_QKEYCHAIN
#if __has_include(<qt6keychain/keychain.h>)
#include <qt6keychain/keychain.h>
#else
#include <keychain.h>
#endif
#endif

namespace speecher {

namespace {

constexpr int keyringTimeoutMs = 1500;
constexpr int keyringRetryDelayMs = 5000;
// Retired: the CLI Proxy API server's key (moveProxyKey).
const QString proxyKeyEntry = QStringLiteral("cliproxy-api-key");

struct SecretEntry {
    SecretStore::Secret secret;
    const char *keyringEntry;
    const QString &settingsKey;
};

// In enum order, one row per Secret.
const SecretEntry secretEntries[] = {
    {SecretStore::Secret::SpeechEndpointKey, "speech-endpoint-key", SettingsKeys::SpeechEndpointApiKey},
    {SecretStore::Secret::RefinementEndpointKey, "refinement-endpoint-key", SettingsKeys::RefinementEndpointApiKey},
    {SecretStore::Secret::VoicesKey, "voices-key", SettingsKeys::VoicesKey},
    {SecretStore::Secret::CloudSpeechKeys, "cloud-speech-keys", SettingsKeys::CloudSpeechKeys},
};
static_assert(std::size(secretEntries) == size_t(SecretStore::Secret::CloudSpeechKeys) + 1);

const SecretEntry &entryFor(SecretStore::Secret secret)
{
    return secretEntries[size_t(secret)];
}

QString pendingDeletionKey(SecretStore::Secret secret)
{
    return SecretStore::settingsKey(secret) + QStringLiteral("PendingDeletion");
}

QString keyringEntry(SecretStore::Secret secret)
{
    return QString::fromLatin1(entryFor(secret).keyringEntry);
}

#ifdef SPEECHER_WITH_QKEYCHAIN
// Test runs keep their entries apart from a real install's, the way test mode
// already keeps their settings file apart, and so does an isolated instance.
QString keyringService()
{
    return QStandardPaths::isTestModeEnabled() ? QStringLiteral("speecher-tests")
                                               : SettingsKeys::application();
}
#endif

// A test sets it on the main thread while worker threads read secrets
// (waitForKeyring), so both go through the mutex.
QMutex testKeyringMutex;
SecretStore::KeyringBackend testKeyringBackend;

SecretStore::KeyringBackend testKeyring()
{
    const QMutexLocker lock(&testKeyringMutex);
    return testKeyringBackend;
}

// Which keyring stores ask: a test's (SecretStore::setKeyringBackend), else
// none in a test run that brought no private keyring
// (tests/keyring/with_session_keyring.sh), so no test reads, writes or
// deletes an entry in the person's own credential store, else the desktop's.
enum class Keyring { Test, None, Desktop };

Keyring keyringInUse()
{
    if (testKeyring()) return Keyring::Test;
    return QStandardPaths::isTestModeEnabled() && qEnvironmentVariableIntValue("SPEECHER_TEST_PRIVATE_KEYRING") != 1
        ? Keyring::None
        : Keyring::Desktop;
}

void askDesktopKeyring(const QObject *context, SecretStore::KeyringRequest request,
                       [[maybe_unused]] const QString &entry, [[maybe_unused]] const QString &value,
                       SecretStore::KeyringDone done)
{
    using Request = SecretStore::KeyringRequest;
#ifdef SPEECHER_WITH_QKEYCHAIN
    QKeychain::Job *job = nullptr;
    if (request == Request::Read) {
        job = new QKeychain::ReadPasswordJob(keyringService());
    } else if (request == Request::Write) {
        auto *write = new QKeychain::WritePasswordJob(keyringService());
        write->setTextData(value);
        job = write;
    } else {
        job = new QKeychain::DeletePasswordJob(keyringService());
    }
    job->setKey(entry);
    // The job deletes itself once it finishes: the backend holds it until
    // then, libsecret past D-Bus's own timeout, and would crash calling back
    // a job deleted sooner.
    QObject::connect(job, &QKeychain::Job::finished, context, [done, job, request] {
        const QKeychain::Error error = job->error();
        if (error == QKeychain::NoError) {
            done({true, request == Request::Read ? static_cast<QKeychain::ReadPasswordJob *>(job)->textData().trimmed()
                                                 : QString(), {}});
        } else if (error == QKeychain::EntryNotFound && request != Request::Write) {
            done({true, {}, {}});
        } else {
            done({false, {}, job->errorString()});
        }
    });
    job->start();
#else
    const SecretStore::KeyringAnswer answer = request == Request::Write
        ? SecretStore::KeyringAnswer{false, {}, QStringLiteral("QtKeychain support was not compiled in")}
        : SecretStore::KeyringAnswer{true, {}, {}};
    QTimer::singleShot(0, context, [done, answer] { done(answer); });
#endif
}

} // namespace

void SecretStore::setKeyringBackend(KeyringBackend backend)
{
    const QMutexLocker lock(&testKeyringMutex);
    testKeyringBackend = std::move(backend);
}

QString SecretStore::settingsKey(Secret secret)
{
    return entryFor(secret).settingsKey;
}

SecretStore::SecretStore(SettingsStore *settings, QObject *parent)
    : QObject(parent)
    , m_settings(settings)
{
}

SecretStore::SecretState &SecretStore::state(Secret secret) const
{
    return m_cache[static_cast<size_t>(secret)];
}

const SecretStore::Request *SecretStore::SecretState::newest() const
{
    if (waiting) return &*waiting;
    return writing ? &*writing : nullptr;
}

std::optional<SecretStore::Request> SecretStore::SecretState::drop()
{
    std::optional<Request> dropped;
    if (const Request *request = newest()) dropped = *request;
    if (phase == Phase::Writing) phase = Phase::Dropped;
    writing.reset();
    waiting.reset();
    return dropped;
}

void SecretStore::cacheValue(Secret secret, const QString &value) const
{
    SecretState &entry = state(secret);
    entry.stored = value;
    entry.retryTimer.invalidate();
}

void SecretStore::prefetch()
{
    for (const SecretEntry &row : secretEntries) {
        if (isSecretKnown(row.secret) || !mayBeInKeyring(row.secret)
            || !settingsFallback(row.secret).isEmpty() || keyringInUse() == Keyring::None) {
            continue;
        }
        startRead(row.secret);
    }
}

void SecretStore::startRead(Secret secret)
{
    SecretState &entry = state(secret);
    // A removal's deletions would come after the read and leave its answer
    // stale.
    if (entry.reading || !m_removals.isEmpty()) {
        return;
    }
    entry.reading = true;
    askKeyring(this, KeyringRequest::Read, keyringEntry(secret), {},
               [this, secret](const KeyringAnswer &answer) { finishRead(secret, answer); });
}

void SecretStore::finishRead(Secret secret, const KeyringAnswer &answer)
{
    SecretState &entry = state(secret);
    entry.reading = false;
    // A value saved or asked for meanwhile is newer than this answer.
    if (!isSecretKnown(secret)) {
        if (answer.ok) {
            cacheValue(secret, answer.value);
        } else {
            m_lastError = answer.error;
            entry.retryTimer.start();
        }
    }
    if (secret == Secret::CloudSpeechKeys) {
        saveUnreadCloudKeys();
    }
    emit readFinished(secret);
}

QString SecretStore::settingsFallback(Secret secret) const
{
    return m_settings->raw().value(settingsKey(secret)).toString().trimmed();
}

// An entry is read only once Speecher has written it, so a locked keyring is
// not woken for a key nobody saved.
bool SecretStore::mayBeInKeyring(Secret secret) const
{
    return m_settings->raw().value(SettingsKeys::SecretsInKeyring).toStringList().contains(keyringEntry(secret));
}

void SecretStore::recordKeyringEntry(const QString &entry, bool present) const
{
    QStringList entries = m_settings->raw().value(SettingsKeys::SecretsInKeyring).toStringList();
    entries.removeAll(entry);
    if (present) {
        entries.append(entry);
    }
    if (entries.isEmpty()) {
        m_settings->raw().remove(SettingsKeys::SecretsInKeyring);
    } else {
        m_settings->raw().setValue(SettingsKeys::SecretsInKeyring, entries);
    }
}

bool SecretStore::deletionPending(Secret secret) const
{
    return m_settings->raw().value(pendingDeletionKey(secret)).toBool();
}

bool SecretStore::isSecretKnown(Secret secret) const
{
    const SecretState &entry = state(secret);
    return deletionPending(secret) || entry.stored || entry.newest();
}

// What a read answers without the keyring: the value asked for last,
// nothing behind a refused deletion's marker, the value in memory, or the
// settings file's copy, which outranks the keyring's. Nothing when only the
// keyring can tell.
std::optional<QString> SecretStore::readWithoutKeyring(Secret secret) const
{
    const SecretState &entry = state(secret);
    if (const Request *asked = entry.newest()) return asked->value;
    if (deletionPending(secret)) return QString();
    if (entry.stored) return entry.stored;
    // A save that reaches the keyring removes the settings file's copy.
    const QString fallback = settingsFallback(secret);
    if (fallback.isEmpty() && mayBeInKeyring(secret)) return std::nullopt;
    cacheValue(secret, fallback);
    return fallback;
}

QString SecretStore::secret(Secret secret)
{
    if (const std::optional<QString> value = readWithoutKeyring(secret)) return *value;
    SecretState &entry = state(secret);
    if (entry.retryTimer.isValid() && !entry.retryTimer.hasExpired(keyringRetryDelayMs)) return {};
    if (QThread::isMainThread()) {
        startRead(secret);
        return {};
    }
    const KeyringAnswer answer = waitForKeyring(secret);
    m_lastError = answer.error;
    if (!answer.ok) {
        entry.retryTimer.start();
        return {};
    }
    // A deletion marker that came during the wait hides the answer, as a
    // save made then outranks it.
    if (const std::optional<QString> value = readWithoutKeyring(secret)) return *value;
    cacheValue(secret, answer.value);
    return answer.value;
}

QString SecretStore::cachedSecret(Secret secret) const
{
    return readWithoutKeyring(secret).value_or(QString());
}

quint64 SecretStore::saveSecret(Secret secret, const QString &value)
{
    return save(secret, {value.trimmed()});
}

void SecretStore::saveSecrets(const QList<std::pair<Secret, QString>> &values)
{
    for (const SecretEntry &row : secretEntries) {
        SecretState &entry = state(row.secret);
        // A write under way, or one this edit asks for, answers itself.
        const bool asked = std::ranges::any_of(values, [&row](const auto &value) { return value.first == row.secret; });
        if (!entry.commitRefused || entry.phase != Phase::Idle || entry.waiting || asked
            || !writeRefusal().isEmpty() || !commit(row.secret)) {
            continue;
        }
        entry.commitRefused = false;
        // A refused clear's marker reached the file: still refused.
        if (!deletionPending(row.secret)) {
            emit saveFinished(row.secret, 0, cachedSecret(row.secret).isEmpty(), true, QString());
        }
    }
    for (const auto &[secret, value] : values) {
        saveSecret(secret, value);
    }
}

// Why no save may be written now, or nothing when one may: while Speecher's
// secrets are being removed, and for good once its settings are deleted, so
// neither the keyring nor the settings file gets a key back.
QString SecretStore::writeRefusal() const
{
    if (m_settings->raw().closed()) {
        return QStringLiteral("Speecher's settings were deleted");
    }
    return m_removals.isEmpty() ? QString() : QStringLiteral("Speecher's secrets are being removed");
}

quint64 SecretStore::save(Secret secret, Request request)
{
    request.number = ++m_requests;
    queue(secret, request);
    return request.number;
}

// Writes the numbered request once the secret's writes before it are done.
void SecretStore::queue(Secret secret, Request request)
{
    SecretState &entry = state(secret);
    // A marker a request still under way put in hid nothing it didn't.
    const Request *asked = entry.newest();
    request.marked = asked ? asked->marked : deletionPending(secret);
    if (const QString refusal = writeRefusal(); !refusal.isEmpty()) {
        // It replaces the requests before it.
        entry.drop();
        QTimer::singleShot(0, this, [this, secret, request, refusal] { settle(secret, request, false, refusal); });
        notifyIfWritesSettled();
        return;
    }
    // A clear hides a key a reader could find at once, so no later save of
    // the settings file, with a new server for the key say, goes to disk
    // while the key can still be read.
    if (request.value.isEmpty() && !request.migrating) {
        const bool findable = !settingsFallback(secret).isEmpty() || mayBeInKeyring(secret);
        if (entry.phase == Phase::Writing || (findable && !holds(secret, request))) {
            hide(secret);
        }
    }
    entry.waiting = request;
    if (entry.phase == Phase::Idle) {
        writeNext(secret);
    }
}

SecretStore::FileSays SecretStore::fileSays(Secret secret) const
{
    return {settingsFallback(secret), deletionPending(secret), mayBeInKeyring(secret)};
}

// Makes the settings file say that about the secret, for the file's next
// save. Returns whether it said something else before.
bool SecretStore::say(Secret secret, const FileSays &says)
{
    const FileSays before = fileSays(secret);
    if (says == before) {
        return false;
    }
    if (says.copy != before.copy) {
        if (says.copy.isEmpty()) {
            m_settings->raw().remove(settingsKey(secret));
        } else {
            m_settings->raw().setValue(settingsKey(secret), says.copy);
        }
    }
    if (says.hidden != before.hidden) {
        if (says.hidden) {
            m_settings->raw().setValue(pendingDeletionKey(secret), true);
        } else {
            m_settings->raw().remove(pendingDeletionKey(secret));
        }
    }
    if (says.inKeyring != before.inKeyring) {
        recordKeyringEntry(keyringEntry(secret), says.inKeyring);
    }
    changedInFile(secret);
    return true;
}

// Puts the secret's deletion marker in the settings file and takes out its
// copy there, for the file's next save, until a clear settles.
void SecretStore::hide(Secret secret)
{
    say(secret, fileSays(secret).withKeyHidden());
}

// Starts writing the request waiting its turn. One that needs no keyring is
// answered from the event loop too, as the keyring's answer would be.
void SecretStore::writeNext(Secret secret)
{
    SecretState &entry = state(secret);
    entry.writing = std::exchange(entry.waiting, std::nullopt);
    entry.phase = Phase::Writing;
    const auto finish = [this, secret](const std::optional<KeyringAnswer> &answer) { finishWrite(secret, answer); };
    const Request &request = *entry.writing;
    if (!writeRefusal().isEmpty() || (!request.migrating && holds(secret, request))) {
        QTimer::singleShot(0, this, [finish] { finish(std::nullopt); });
        return;
    }
    // Clearing a key that was never written to the keyring needs no keyring,
    // unless a deletion marker says the keyring may hold it.
    if (request.value.isEmpty() && !mayBeInKeyring(secret) && !request.marked) {
        QTimer::singleShot(0, this, [finish] { finish(KeyringAnswer{true, {}, {}}); });
        return;
    }
    if (request.value.isEmpty()) {
        deleteKeyringEntry(keyringEntry(secret), deletionPending(secret), finish);
    } else {
        askKeyring(this, KeyringRequest::Write, keyringEntry(secret), request.value, finish,
                   [this, secret, write = ++entry.keyringWrites, value = request.value](const KeyringAnswer &answer) {
                       if (answer.ok) keyringTookLate(secret, write, value);
                   });
    }
}

// The keyring took a key only after its timeout had answered for it, as a
// wallet does that first asks the person to create or unlock it. The copy the
// settings file kept meanwhile (keep) goes, now the keyring holds the key. An
// entry the store no longer looks up, a key cleared meanwhile, goes from the
// keyring. Only the secret's last write to the keyring counts, the keyring
// taking them in the order asked: after an older one it holds a value a
// newer one is about to replace. A request under way decides for itself.
void SecretStore::keyringTookLate(Secret secret, quint64 write, const QString &value)
{
    if (write != state(secret).keyringWrites || state(secret).newest() || !writeRefusal().isEmpty()) {
        return;
    }
    if (settingsFallback(secret) == value) {
        store(secret, {value}, KeyringAnswer{true, {}, {}});
    } else if (!mayBeInKeyring(secret)) {
        deleteKeyringEntry(keyringEntry(secret), deletionPending(secret), [](const KeyringAnswer &) {});
    }
}

// Settles the request being written, from what the keyring answered, or
// nothing when it needed no keyring, then writes the one waiting its turn,
// which replaced it and answers for it.
void SecretStore::finishWrite(Secret secret, const std::optional<KeyringAnswer> &answer)
{
    SecretState &entry = state(secret);
    entry.phase = Phase::Idle;
    // A removal or a refused request dropped it, and answered for it.
    if (const std::optional<Request> request = std::exchange(entry.writing, std::nullopt)) {
        const bool stored = store(secret, *request, answer);
        if (!entry.waiting) {
            settle(secret, *request, stored, m_lastError);
        }
    }
    // A saveFinished handler may have started the next write already.
    if (entry.phase == Phase::Idle && entry.waiting) {
        writeNext(secret);
    }
    notifyIfWritesSettled();
}

bool SecretStore::writesSettled() const
{
    return m_removals.isEmpty() && !m_unreadCloudKeys
        && std::ranges::none_of(m_cache, [](const SecretState &entry) { return entry.newest() != nullptr; });
}

void SecretStore::afterWrites(std::function<void()> done)
{
    m_afterWrites = std::move(done);
    notifyIfWritesSettled();
}

void SecretStore::notifyIfWritesSettled()
{
    if (m_afterWrites && writesSettled()) {
        std::exchange(m_afterWrites, {})();
    }
}

// Keeps what the keyring did with the request (keep), or nothing when it
// needed no keyring, and saves the settings file (commit). Returns whether
// storage holds the request, else puts why in lastError().
bool SecretStore::store(Secret secret, const Request &request, const std::optional<KeyringAnswer> &answer)
{
    // Settings deleted while the keyring took it touch neither.
    if (const QString refusal = writeRefusal(); !refusal.isEmpty()) {
        m_lastError = refusal;
        return false;
    }
    const FileSays before = fileSays(secret);
    FileSays after = before;
    m_lastError.clear();
    const bool kept = !answer || keep(secret, request, *answer, after);
    // A newer request waiting its turn behind a hidden key, such as a clear
    // or the key entered after it, keeps whatever this older request stored
    // hidden, in the same save of the settings file.
    if (state(secret).waiting && before.hidden) {
        after = after.withKeyHidden();
    }
    const bool changed = say(secret, after);
    const QString refusal = m_lastError;
    const bool committed = commit(secret);
    // A refusal that changed nothing leaves an earlier change's refused
    // commit to report.
    if (kept || changed) {
        state(secret).commitRefused = kept && !committed;
    }
    if (!kept) {
        m_lastError = refusal;
    }
    return kept && committed;
}

// Logs a refusal with why, and tells saveFinished how the request went,
// unless a migration made it.
void SecretStore::settle(Secret secret, const Request &request, bool stored, const QString &error)
{
    if (request.migrating) {
        return;
    }
    const bool cleared = request.value.isEmpty();
    if (!stored) {
        qWarning().noquote() << "Could not" << (cleared ? "clear" : "save") << keyringEntry(secret) + QLatin1Char(':')
                             << error;
    }
    m_lastError = stored ? QString() : error;
    emit saveFinished(secret, request.number, cleared, stored, m_lastError);
}

// Whether storage holds the request, as this store and a new process read it
// once the settings file saved it (commit), so it needs no write: the keyring
// holds the value (as this store last wrote or read it) and the settings file
// sends readers there, or the file keeps it. A refused deletion's marker
// always asks for another try.
bool SecretStore::holds(Secret secret, const Request &request) const
{
    if (state(secret).stored != request.value || deletionPending(secret)) {
        return false;
    }
    // A copy in the settings file outranks the keyring.
    const QString copy = settingsFallback(secret);
    return copy.isEmpty() ? request.value.isEmpty() || mayBeInKeyring(secret) : copy == request.value;
}

// Puts what the keyring did with the request in what the settings file is to
// say (file) and in this store's memory: when it refused, the settings file
// keeps the key, and a refused deletion hides the key. Returns whether
// storage then holds the request (holds), else puts why in lastError(). A
// migration's refused request changes neither.
bool SecretStore::keep(Secret secret, const Request &request, const KeyringAnswer &answer, FileSays &file)
{
    m_lastError = answer.error;
    const QString &value = request.value;
    if (answer.ok) {
        // A deleted entry is looked up no more.
        file = {{}, false, !value.isEmpty()};
        cacheValue(secret, value);
        return true;
    }
    if (request.migrating) {
        return false;
    }
    if (value.isEmpty()) {
        // Hides the old key across restarts until a deletion goes through.
        file = file.withKeyHidden();
        cacheValue(secret, {});
        return false;
    }
    if (QString unsafe; !makeSettingsPrivate(m_settings->raw(), &unsafe)) {
        // Other users could read the key there.
        m_lastError = QStringLiteral("No keyring took it (%1), and %2").arg(m_lastError, unsafe);
        return false;
    }
    qWarning().noquote() << "keyring unavailable, keeping" << keyringEntry(secret)
                         << "in the settings file:" << m_lastError;
    file = {value, false, file.inKeyring};
    cacheValue(secret, value);
    return true;
}

// Notes that the settings file now says something new about the secret,
// which its next save holds.
void SecretStore::changedInFile(Secret secret)
{
    state(secret).savedBy = m_settings->raw().saves() + 1;
}

// Whether the settings file saved what it says about the secret, any save of
// the file since its last change counting, else whether it saves now: a key
// is stored only once another process reads it. Returns false, with why in
// lastError(), when the file won't save.
bool SecretStore::commit(Secret secret)
{
    if (m_settings->raw().saves() >= state(secret).savedBy || m_settings->raw().save()) {
        return true;
    }
    m_lastError = QStringLiteral("Could not save the settings file %1").arg(m_settings->raw().fileName());
    return false;
}

std::optional<quint64> SecretStore::saveCloudSpeechKey(const QString &serviceId, const QString &key)
{
    const auto keysSecret = Secret::CloudSpeechKeys;
    const QString cleaned = key.trimmed();
    // The value asked for last, so a save waiting its turn keeps another
    // service's key saved just before. Reading it first settles what the
    // settings file alone can tell.
    const QString stored = cachedSecret(keysSecret);
    if (isSecretKnown(keysSecret)) {
        QMap<QString, QString> keys = parseCloudSpeechKeys(stored);
        keys.insert(serviceId, cleaned);
        return saveSecret(keysSecret, storedCloudSpeechKeys(keys));
    }
    if (cleaned.isEmpty()) {
        return std::nullopt;
    }
    secret(keysSecret);
    if (!state(keysSecret).reading) {
        return std::nullopt;
    }
    UnreadCloudKeys &unread = m_unreadCloudKeys ? *m_unreadCloudKeys : m_unreadCloudKeys.emplace();
    unread.keys.insert(serviceId, cleaned);
    unread.number = ++m_requests;
    return unread.number;
}

// Writes the cloud keys asked for before the keyring's read answered over
// the keys it found, or refuses them for the read's failure.
void SecretStore::saveUnreadCloudKeys()
{
    const auto keysSecret = Secret::CloudSpeechKeys;
    const std::optional<UnreadCloudKeys> unread = std::exchange(m_unreadCloudKeys, std::nullopt);
    if (!unread) {
        return;
    }
    if (!isSecretKnown(keysSecret)) {
        emit saveFinished(keysSecret, unread->number, false, false, readFailure(keysSecret));
        notifyIfWritesSettled();
        return;
    }
    QMap<QString, QString> keys = parseCloudSpeechKeys(cachedSecret(keysSecret));
    keys.insert(unread->keys);
    Request request{storedCloudSpeechKeys(keys)};
    request.number = unread->number;
    queue(keysSecret, request);
}

QString SecretStore::lastError() const
{
    return m_lastError;
}

QString SecretStore::readFailure(Secret secret) const
{
    if (isSecretKnown(secret) || !state(secret).retryTimer.isValid()) {
        return {};
    }
    return QStringLiteral("Desktop keyring unavailable for %1: %2").arg(settingsKey(secret), m_lastError);
}

void SecretStore::askKeyring(const QObject *context, KeyringRequest request, const QString &entry,
                             const QString &value, KeyringDone done, KeyringDone late)
{
    const Keyring keyring = keyringInUse();
    if (keyring == Keyring::None) {
        const QString error = request == KeyringRequest::Read ? QStringLiteral("Desktop keyring request timed out")
            : request == KeyringRequest::Write                ? QStringLiteral("Keyring write denied")
                                                              : QStringLiteral("Keyring deletion denied");
        QTimer::singleShot(0, context, [done, error] { done({false, {}, error}); });
        return;
    }
    // Whichever comes first, the answer or the timeout, is the one done
    // gets; an answer that comes after the timeout goes to late.
    const auto answered = std::make_shared<bool>(false);
    const KeyringBackend ask = keyring == Keyring::Test ? testKeyring() : KeyringBackend(askDesktopKeyring);
    ask(context, request, entry, value, [answered, done, late](const KeyringAnswer &answer) {
        const KeyringDone &tell = std::exchange(*answered, true) ? late : done;
        if (tell) tell(answer);
    });
    QTimer::singleShot(keyringTimeoutMs, context, [answered, done] {
        if (!std::exchange(*answered, true)) done({false, {}, QStringLiteral("Desktop keyring request timed out")});
    });
}

// A build without QtKeychain can't see the keyring: it can't say a key a
// deletion marker hides is gone, so that deletion stays to be retried by a
// build that can. Where no marker says a key may be there, it has nothing to
// delete.
void SecretStore::deleteKeyringEntry(const QString &entry, [[maybe_unused]] bool hidden, KeyringDone done)
{
#ifndef SPEECHER_WITH_QKEYCHAIN
    // A test's keyring answers instead, as it does in a build with QtKeychain.
    if (hidden && keyringInUse() == Keyring::Desktop) {
        QTimer::singleShot(0, this, [done] {
            done({false, {}, QStringLiteral("QtKeychain support was not compiled in")});
        });
        return;
    }
#endif
    askKeyring(this, KeyringRequest::Delete, entry, {}, std::move(done));
}

// A secret Speecher no longer keeps is an entry still listed that no Secret
// names (migrateSignIns). One the keyring won't delete stays listed for the
// next start, and fails a removal under way.
void SecretStore::deleteRetiredEntries()
{
    for (const QString &entry : m_settings->raw().value(SettingsKeys::SecretsInKeyring).toStringList()) {
        const bool kept = std::ranges::any_of(
            secretEntries, [&entry](const SecretEntry &row) { return entry == QLatin1String(row.keyringEntry); });
        const bool moving = entry == proxyKeyEntry && m_removals.isEmpty()
            && m_settings->raw().contains(SettingsKeys::CliproxyBaseUrl);
        if (kept || moving) {
            continue;
        }
        deleteKeyringEntry(entry, false, [this, entry](const KeyringAnswer &answer) {
            if (answer.ok) {
                recordKeyringEntry(entry, false);
            } else if (!m_removals.isEmpty() && !m_removalError) {
                m_removalError = answer.error;
            }
        });
    }
}

// Off the main thread: QtKeychain's process-wide executor is not
// thread-safe, so the read starts on the main thread, whose event loop runs
// it, and only this thread waits.
SecretStore::KeyringAnswer SecretStore::waitForKeyring(Secret secret)
{
    if (keyringInUse() == Keyring::None) {
        return {false, {}, QStringLiteral("Desktop keyring request timed out")};
    }
    struct Wait {
        QSemaphore answered;
        KeyringAnswer answer;
    };
    const auto wait = std::make_shared<Wait>();
    QCoreApplication *app = QCoreApplication::instance();
    QMetaObject::invokeMethod(app, [app, wait, secret] {
        askKeyring(app, KeyringRequest::Read, keyringEntry(secret), {}, [wait](const KeyringAnswer &answer) {
            wait->answer = answer;
            wait->answered.release();
        });
    });
    // The read's own timeout answers first, unless the main thread is busy.
    if (!wait->answered.tryAcquire(1, 2 * keyringTimeoutMs)) {
        return {false, {}, QStringLiteral("Desktop keyring request timed out")};
    }
    return wait->answer;
}

// QtKeychain runs one job at a time, in the order they start, so a write the
// keyring was taking when the removal began lands before its deletions.
void SecretStore::deleteKeyringSecrets(std::function<void(bool deleted, const QString &error)> done)
{
    m_removals.append(std::move(done));
    if (m_removals.size() > 1) {
        return;
    }
    m_removalError.reset();
    // Drops every request under way or waiting its turn, so none is written
    // after the deletions.
    for (const SecretEntry &row : secretEntries) {
        if (const std::optional<Request> dropped = state(row.secret).drop()) {
            settle(row.secret, *dropped, false, writeRefusal());
        }
    }
    if (const std::optional<UnreadCloudKeys> unread = std::exchange(m_unreadCloudKeys, std::nullopt)) {
        settle(Secret::CloudSpeechKeys, {storedCloudSpeechKeys(unread->keys), false, false, unread->number}, false,
               writeRefusal());
    }
    deleteRetiredEntries();
    removeNext(0);
}

// Deletes the keyring entry of secretEntries[index], then the next.
void SecretStore::removeNext(size_t index)
{
    if (index == std::size(secretEntries)) {
        finishRemoval();
        return;
    }
    const Secret secret = secretEntries[index].secret;
    deleteKeyringEntry(keyringEntry(secret), deletionPending(secret), [this, index, secret](const KeyringAnswer &answer) {
        if (answer.ok) {
            recordKeyringEntry(keyringEntry(secret), false);
            if (deletionPending(secret)) {
                m_settings->raw().remove(pendingDeletionKey(secret));
                changedInFile(secret);
            }
        } else if (!m_removalError) {
            m_removalError = answer.error;
        }
        removeNext(index + 1);
    });
}

void SecretStore::finishRemoval()
{
    // What storage held is gone, and so is what a read during the deletions
    // found.
    for (SecretState &entry : m_cache) {
        entry.stored.reset();
        entry.retryTimer.invalidate();
        entry.commitRefused = false;
    }
    m_lastError = m_removalError.value_or(QString());
    const bool deleted = !m_removalError;
    for (const auto &done : std::exchange(m_removals, {})) {
        done(deleted, m_lastError);
    }
    notifyIfWritesSettled();
}

QStringList SecretStore::deletionMarkers() const
{
    QStringList markers;
    for (const SecretEntry &row : secretEntries) {
        if (deletionPending(row.secret)) {
            markers.append(pendingDeletionKey(row.secret));
        }
    }
    return markers;
}

// Keys an older Speecher (or a machine without a keyring) left in the
// settings file move into the keyring once one accepts them, a deletion the
// keyring refused is tried again, and retired entries go. None reports a
// refusal: the settings file keeps the key, or its deletion marker, as before.
void SecretStore::migrateSettingsFallbacks()
{
    for (const SecretEntry &row : secretEntries) {
        if (deletionPending(row.secret)) {
            save(row.secret, {QString(), true});
        } else if (const QString legacy = settingsFallback(row.secret); !legacy.isEmpty()) {
            save(row.secret, {legacy, true});
        }
    }
    deleteRetiredEntries();
    moveProxyKey();
}

// Gives the refinement server the CLI Proxy API server's key, which it sent
// while it had none of its own, if it is still at the address migrateSignIns
// left for this. The proxy's entry goes once the server's key is stored; a
// start at which the keyring refuses leaves both to the next.
void SecretStore::moveProxyKey()
{
    const QString address = m_settings->raw().value(SettingsKeys::CliproxyBaseUrl).toString();
    if (address.isEmpty()) {
        return;
    }
    askKeyring(this, KeyringRequest::Read, proxyKeyEntry, {}, [this, address](const KeyringAnswer &answer) {
        if (!answer.ok || !writeRefusal().isEmpty()) {
            return;
        }
        const auto finish = [this] {
            m_settings->raw().remove(SettingsKeys::CliproxyBaseUrl);
            deleteRetiredEntries();
        };
        const Secret server = Secret::RefinementEndpointKey;
        const bool hasOwn = !isSecretKnown(server) ? mayBeInKeyring(server) : !cachedSecret(server).isEmpty();
        if (answer.value.isEmpty() || hasOwn
            || !sameOrigin(m_settings->raw().value(SettingsKeys::RefinementEndpointBaseUrl).toString(), address)) {
            finish();
            return;
        }
        auto *stored = new QObject(this);
        connect(this, &SecretStore::saveFinished, stored,
                [stored, finish](Secret saved, quint64, bool, bool kept, const QString &) {
                    if (saved != Secret::RefinementEndpointKey) return;
                    stored->deleteLater();
                    if (kept) finish();
                });
        saveSecret(server, answer.value);
    });
}

} // namespace speecher
