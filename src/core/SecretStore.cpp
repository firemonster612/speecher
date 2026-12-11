#include "core/SecretStore.h"

#include "core/CloudSpeechServices.h"
#include "core/SettingsStore.h"
#include "core/settings/SettingsKeys.h"

#include <QCoreApplication>
#include <QDebug>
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

struct SecretEntry {
    SecretStore::Secret secret;
    const char *keyringEntry;
    const QString &settingsKey;
};

// In enum order, one row per Secret.
const SecretEntry secretEntries[] = {
    {SecretStore::Secret::OpenAiApiKey, "openai-api-key", SettingsKeys::OpenAiApiKey},
    {SecretStore::Secret::CliproxyApiKey, "cliproxy-api-key", SettingsKeys::CliproxyApiKey},
    {SecretStore::Secret::SpeechEndpointKey, "speech-endpoint-key", SettingsKeys::SpeechEndpointApiKey},
    {SecretStore::Secret::RefinementEndpointKey, "refinement-endpoint-key", SettingsKeys::RefinementEndpointApiKey},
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

// Test runs keep their entries apart from a real install's, the way test mode
// already keeps their settings file apart, and so does an isolated instance.
QString keyringService()
{
    return QStandardPaths::isTestModeEnabled() ? QStringLiteral("speecher-tests")
                                               : SettingsKeys::application();
}

// Whether a test's keyring request fails here rather than reaching a
// keyring: always, unless the run provisioned a private keyring
// (tests/keyring/with_session_keyring.sh), so no test reads, writes or
// deletes an entry in the person's own credential store. With a private
// keyring, a test can still fail one kind of request by setting failureVariable.
bool testKeyringRefuses(const char *failureVariable)
{
    return QStandardPaths::isTestModeEnabled()
        && (qEnvironmentVariableIntValue("SPEECHER_TEST_PRIVATE_KEYRING") != 1
            || qEnvironmentVariableIntValue(failureVariable) == 1);
}

} // namespace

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
        if (row.secret == Secret::OpenAiApiKey || isSecretKnown(row.secret) || !mayBeInKeyring(row.secret)
            || !settingsFallback(row.secret).isEmpty() || testKeyringRefuses("SPEECHER_TEST_KEYRING_READ_TIMEOUT")) {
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
    // Tests that dictation reads the keyring on a worker, not the main thread.
    if (QStandardPaths::isTestModeEnabled()
        && qEnvironmentVariableIntValue("SPEECHER_TEST_KEYRING_REFUSE_GUI_THREAD") == 1) {
        QTimer::singleShot(0, this, [this, secret] {
            finishRead(secret, {false, {}, QStringLiteral("Desktop keyring read on the GUI thread")});
        });
        return;
    }
    const auto ask = [this, secret] {
        askKeyring(this, KeyringRequest::Read, secret, {},
                   [this, secret](const KeyringAnswer &answer) { finishRead(secret, answer); });
    };
    // Tests that something waits for the keyring's answer.
    const int delay = QStandardPaths::isTestModeEnabled() ? qEnvironmentVariableIntValue("SPEECHER_TEST_KEYRING_READ_DELAY_MS") : 0;
    if (delay > 0) {
        QTimer::singleShot(delay, this, ask);
        return;
    }
    ask();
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
}

QString SecretStore::settingsFallback(Secret secret) const
{
    return m_settings->raw().value(settingsKey(secret)).toString().trimmed();
}

// Every install has read the OpenAI key from the keyring, so that entry is
// always looked up. The newer entries are read only once Speecher has written
// them, so a locked keyring is not woken for a key nobody saved.
bool SecretStore::mayBeInKeyring(Secret secret) const
{
    return secret == Secret::OpenAiApiKey
        || m_settings->raw().value(SettingsKeys::SecretsInKeyring).toStringList().contains(keyringEntry(secret));
}

void SecretStore::recordKeyringEntry(Secret secret, bool present) const
{
    if (secret == Secret::OpenAiApiKey) {
        return;
    }
    QStringList entries = m_settings->raw().value(SettingsKeys::SecretsInKeyring).toStringList();
    entries.removeAll(keyringEntry(secret));
    if (present) {
        entries.append(keyringEntry(secret));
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
        recordKeyringEntry(secret, says.inKeyring);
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
        deleteKeyringEntry(secret, finish);
    } else {
        askKeyring(this, KeyringRequest::Write, secret, request.value, finish,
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
        deleteKeyringEntry(secret, [](const KeyringAnswer &) {});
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

// Whether storage holds the request where it allows, as this store and a new
// process read it once the settings file saved it (commit), so it needs no
// write: the keyring holds the value (as this store last wrote or read it)
// and the settings file sends readers there, or the file keeps it where the
// request allows. A refused deletion's marker always asks for another try.
bool SecretStore::holds(Secret secret, const Request &request) const
{
    if (state(secret).stored != request.value || deletionPending(secret)) {
        return false;
    }
    // A copy in the settings file outranks the keyring, and won't do for a
    // key only the keyring may keep.
    const QString copy = settingsFallback(secret);
    return copy.isEmpty() ? request.value.isEmpty() || mayBeInKeyring(secret)
                          : request.fallBack && copy == request.value;
}

// Puts what the keyring did with the request in what the settings file is to
// say (file) and in this store's memory: when it refused, the settings file
// keeps the key if the request allows it, and a refused deletion hides the
// key. Returns whether storage then holds the request (holds), else puts why
// in lastError(). A migration's refused request changes neither.
bool SecretStore::keep(Secret secret, const Request &request, const KeyringAnswer &answer, FileSays &file)
{
    m_lastError = answer.error;
    const QString &value = request.value;
    if (answer.ok) {
        // A deleted entry is looked up no more, but for the OpenAI one,
        // which always is (mayBeInKeyring).
        file = {{}, false, !value.isEmpty() || secret == Secret::OpenAiApiKey};
        cacheValue(secret, value);
        return true;
    }
    if (request.migrating) {
        return false;
    }
    if (value.isEmpty()) {
        // Hides the old key across restarts until a deletion goes through,
        // even a key the request keeps out of the settings file: an older
        // copy may be there.
        file = file.withKeyHidden();
        cacheValue(secret, {});
        return false;
    }
    if (!request.fallBack) {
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

QString SecretStore::apiKey()
{
    return secret(Secret::OpenAiApiKey);
}

quint64 SecretStore::saveApiKey(const QString &apiKey)
{
    return save(Secret::OpenAiApiKey, {apiKey.trimmed(), false});
}

QString SecretStore::status()
{
#ifdef SPEECHER_WITH_QKEYCHAIN
    if (!apiKey().isEmpty()) {
        return usesInsecureSettingsFallback()
            ? QStringLiteral("API key saved in Speecher's settings file, not in the keyring")
            : QStringLiteral("API key saved in the desktop keyring");
    }
    if (!m_lastError.isEmpty()) {
        return QStringLiteral("The desktop keyring is not available: %1").arg(m_lastError);
    }
    return QStringLiteral("No API key saved");
#else
    return QStringLiteral("This build cannot save an API key in the desktop keyring");
#endif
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

bool SecretStore::usesInsecureSettingsFallback() const
{
    return !settingsFallback(Secret::OpenAiApiKey).isEmpty();
}

void SecretStore::askKeyring(const QObject *context, KeyringRequest request, Secret secret, const QString &value,
                             KeyringDone done, KeyringDone late)
{
    const char *failureVariable = request == KeyringRequest::Read ? "SPEECHER_TEST_KEYRING_READ_TIMEOUT"
        : request == KeyringRequest::Write                        ? "SPEECHER_TEST_KEYRING_WRITE_FAILURE"
                                                                  : "SPEECHER_TEST_KEYRING_DELETE_FAILURE";
    if (testKeyringRefuses(failureVariable)) {
        const QString error = request == KeyringRequest::Read ? QStringLiteral("Desktop keyring request timed out")
            : request == KeyringRequest::Write                ? QStringLiteral("Keyring write denied")
                                                              : QStringLiteral("Keyring deletion denied");
        QTimer::singleShot(0, context, [done, error] { done({false, {}, error}); });
        return;
    }
#ifdef SPEECHER_WITH_QKEYCHAIN
    QKeychain::Job *job = nullptr;
    if (request == KeyringRequest::Read) {
        job = new QKeychain::ReadPasswordJob(keyringService());
    } else if (request == KeyringRequest::Write) {
        auto *write = new QKeychain::WritePasswordJob(keyringService());
        write->setTextData(value);
        job = write;
    } else {
        job = new QKeychain::DeletePasswordJob(keyringService());
    }
    job->setKey(keyringEntry(secret));
    // Whichever comes first, the answer or the timeout, is the one done
    // gets; an answer that comes after the timeout goes to late. The job
    // deletes itself once it finishes: the backend holds it until then,
    // libsecret past D-Bus's own timeout, and would crash calling back a job
    // deleted sooner.
    const auto answered = std::make_shared<bool>(false);
    QObject::connect(job, &QKeychain::Job::finished, context, [answered, done, late, job, request] {
        const KeyringDone &tell = std::exchange(*answered, true) ? late : done;
        if (!tell) return;
        const QKeychain::Error error = job->error();
        if (error == QKeychain::NoError) {
            tell({true, request == KeyringRequest::Read ? static_cast<QKeychain::ReadPasswordJob *>(job)->textData().trimmed()
                                                        : QString(), {}});
        } else if (error == QKeychain::EntryNotFound && request != KeyringRequest::Write) {
            tell({true, {}, {}});
        } else {
            tell({false, {}, job->errorString()});
        }
    });
    // Tests that a write the keyring takes after the timeout still counts:
    // the timeout answers at once, before the keyring can.
    const bool timesOutFirst = request == KeyringRequest::Write && QStandardPaths::isTestModeEnabled()
        && qEnvironmentVariableIntValue("SPEECHER_TEST_KEYRING_WRITE_ANSWERS_LATE") == 1;
    QTimer::singleShot(timesOutFirst ? 0 : keyringTimeoutMs, context, [answered, done] {
        if (!std::exchange(*answered, true)) done({false, {}, QStringLiteral("Desktop keyring request timed out")});
    });
    job->start();
#else
    Q_UNUSED(secret);
    Q_UNUSED(value);
    Q_UNUSED(late);
    const KeyringAnswer answer = request == KeyringRequest::Write
        ? KeyringAnswer{false, {}, QStringLiteral("QtKeychain support was not compiled in")}
        : KeyringAnswer{true, {}, {}};
    QTimer::singleShot(0, context, [done, answer] { done(answer); });
#endif
}

// A build without QtKeychain can't see the keyring: it can't say a key a
// deletion marker hides is gone, so that deletion stays to be retried by a
// build that can. Where no marker says a key may be there, it has nothing to
// delete.
void SecretStore::deleteKeyringEntry(Secret secret, KeyringDone done)
{
#ifndef SPEECHER_WITH_QKEYCHAIN
    // A test's refusal answers first, as it does in a build with QtKeychain.
    if (deletionPending(secret) && !testKeyringRefuses("SPEECHER_TEST_KEYRING_DELETE_FAILURE")) {
        QTimer::singleShot(0, this, [done] {
            done({false, {}, QStringLiteral("QtKeychain support was not compiled in")});
        });
        return;
    }
#endif
    askKeyring(this, KeyringRequest::Delete, secret, {}, std::move(done));
}

// Off the main thread: QtKeychain's process-wide executor is not
// thread-safe, so the read starts on the main thread, whose event loop runs
// it, and only this thread waits.
SecretStore::KeyringAnswer SecretStore::waitForKeyring(Secret secret)
{
    if (QStandardPaths::isTestModeEnabled()) {
        const int delay = qEnvironmentVariableIntValue("SPEECHER_TEST_KEYRING_READ_DELAY_MS");
        if (delay > 0) QThread::msleep(delay);
    }
    if (testKeyringRefuses("SPEECHER_TEST_KEYRING_READ_TIMEOUT")) {
        return {false, {}, QStringLiteral("Desktop keyring request timed out")};
    }
    struct Wait {
        QSemaphore answered;
        KeyringAnswer answer;
    };
    const auto wait = std::make_shared<Wait>();
    QCoreApplication *app = QCoreApplication::instance();
    QMetaObject::invokeMethod(app, [app, wait, secret] {
        askKeyring(app, KeyringRequest::Read, secret, {}, [wait](const KeyringAnswer &answer) {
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
        settle(Secret::CloudSpeechKeys, {storedCloudSpeechKeys(unread->keys), true, false, false, unread->number}, false,
               writeRefusal());
    }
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
    deleteKeyringEntry(secret, [this, index, secret](const KeyringAnswer &answer) {
        if (answer.ok) {
            recordKeyringEntry(secret, false);
            if (deletionPending(secret)) {
                m_settings->raw().remove(pendingDeletionKey(secret));
                changedInFile(secret);
            }
            removeNext(index + 1);
            return;
        }
        if (!m_removalError) {
            m_removalError = answer.error;
        }
        // Every start reads the OpenAI entry (mayBeInKeyring), so a key the
        // keyring kept would come back after a reinstall; a marker hides it
        // unless a read finds the entry gone. A keyring that can't be read
        // may hold the key still, once it answers again.
        if (secret != Secret::OpenAiApiKey) {
            removeNext(index + 1);
            return;
        }
        askKeyring(this, KeyringRequest::Read, secret, {}, [this, index, secret](const KeyringAnswer &read) {
            if (!read.ok || !read.value.isEmpty()) {
                m_settings->raw().setValue(pendingDeletionKey(secret), true);
                changedInFile(secret);
            }
            removeNext(index + 1);
        });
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
// settings file move into the keyring once one accepts them, and a deletion
// the keyring refused is tried again. CLI Proxy API keys were only ever
// stored in the settings file. Neither reports a refusal: the settings file
// keeps the key, or its deletion marker, as before.
void SecretStore::migrateSettingsFallbacks()
{
    for (const SecretEntry &row : secretEntries) {
        if (deletionPending(row.secret)) {
            save(row.secret, {QString(), true, true});
        } else if (const QString legacy = settingsFallback(row.secret); !legacy.isEmpty()) {
            save(row.secret, {legacy, true, true});
        }
    }
}

} // namespace speecher
