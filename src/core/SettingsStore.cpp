#include "core/SettingsStore.h"

#include "core/ChatGptProfile.h"
#include "core/CloudSpeechServices.h"
#include "core/EndpointUrl.h"
#include "core/DeliverySteps.h"
#include "core/ProviderTable.h"
#include "core/SecretStore.h"
#include "core/WritingProfileEdits.h"
#include "core/settings/AppsMigration.h"
#include "core/settings/CleanupLevelMigration.h"
#include "core/settings/ServiceOrderMigration.h"
#include "core/settings/ServiceOrderSettingsCodec.h"
#include "core/settings/RulesMigration.h"
#include "core/settings/VocabularyMigration.h"
#include "core/settings/CorrectionSettingsCodec.h"
#include "core/settings/SettingsKeys.h"

#include <QDebug>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QStandardPaths>

#include <memory>
#include <optional>
#include <utility>

namespace speecher {

namespace {

constexpr int identityMigrationVersion = 1;

// The settings Speecher kept before its app id changed (ADR 0002), which the
// identity migration imports. Opened in the format SettingsFile opens, which
// tests point at a folder of their own; QSettings(organization, application)
// would always open the person's file.
std::unique_ptr<QSettings> olderSettings()
{
    return std::make_unique<QSettings>(QSettings::defaultFormat(), QSettings::UserScope,
                                       QStringLiteral("local.speecher"), SettingsKeys::application());
}

// Deletes those settings, which a start that finds no settings of its own
// imports again, keys and all, and their emptied folder. Returns false, with
// their file in path, when they won't go.
bool deleteOlderSettings(QString *path)
{
    QString file;
    {
        const std::unique_ptr<QSettings> older = olderSettings();
        older->clear();
        older->sync();
        file = older->fileName();
    }
    // Judged by the file alone: QSettings keeps the error a read-only or
    // malformed file gave it, though the folder lets the file go. A folder
    // that can't be searched hides whether the file is still there.
#ifdef Q_OS_UNIX
    const QFileInfo folder(QFileInfo(file).absolutePath());
    const bool hidden = folder.exists() && !folder.isExecutable();
#else
    const bool hidden = false;
#endif
    if (hidden || (QFile::exists(file) && !QFile::remove(file))) {
        if (path) {
            *path = file;
        }
        return false;
    }
    QDir().rmdir(QFileInfo(file).absolutePath());
    return true;
}

// The files that wouldn't go or save, for a removal's error: the older
// settings' file, then the current one's.
QString failedFiles(const QString &olderFile, const QString &file)
{
    return olderFile.isEmpty() || file.isEmpty() ? olderFile + file
                                                 : olderFile + QStringLiteral(" or the one at ") + file;
}

bool hasCodexLoginFile()
{
    const QString home = qEnvironmentVariable("CODEX_HOME");
    const QDir codexHome(home.isEmpty() ? QDir::homePath() + QStringLiteral("/.codex") : home);
    return QFileInfo(codexHome.filePath(QStringLiteral("auth.json"))).isFile();
}

// The sign-in every ChatGPT feature uses. Settings from before there was one
// get Speecher's own where it was ever used, else the sign-in Codex dictation
// had.
SignInMethod migratedChatGptSignIn(const QSettings &settings)
{
    if (settings.contains(SettingsKeys::ChatGptSignIn)) {
        const QString name = settings.value(SettingsKeys::ChatGptSignIn).toString();
        return name == QStringLiteral("codex") ? SignInMethod::Cli
                                               : signInMethodFromName(name, SignInMethod::Speecher);
    }
    // Older releases left this file once ChatGPT confirmed a sign-in.
    if (QFileInfo(ChatGptProfile::path() + QStringLiteral("/speecher-plan")).isFile()) {
        return SignInMethod::Speecher;
    }
    // Before Codex dictation had a sign-in of its own, it used OpenAI's.
    const QVariant codexDictation = settings.value(SettingsKeys::CodexSpeechAuthMode,
                                                   settings.value(SettingsKeys::OpenAiAuthMode));
    if (codexDictation.toString() == QStringLiteral("cliproxy")) {
        return SignInMethod::Cliproxy;
    }
    if (ServiceOrderSettingsCodec::speech(settings).order.contains(providerKey(ProviderId::Codex))
        || hasCodexLoginFile()) {
        return SignInMethod::Cli;
    }
    return SignInMethod::Speecher;
}

// A refinement server at the CLI Proxy API server's address with no key of its
// own sent the proxy's, which becomes its own. One in the keyring moves at
// startup (SecretStore::moveProxyKey), and the proxy's address stays until then
// to say so.
void keepProxyKey(QSettings &settings)
{
    const auto hidden = [&settings](const QString &key) {
        return settings.value(key + QStringLiteral("PendingDeletion")).toBool();
    };
    const QStringList inKeyring = settings.value(SettingsKeys::SecretsInKeyring).toStringList();
    const QString own = SettingsKeys::RefinementEndpointApiKey;
    const bool hasOwn = !hidden(own)
        && (!settings.value(own).toString().trimmed().isEmpty()
            || inKeyring.contains(QStringLiteral("refinement-endpoint-key")));
    const bool sentProxyKey = !hasOwn && !hidden(SettingsKeys::CliproxyApiKey)
        && sameOrigin(settings.value(SettingsKeys::RefinementEndpointBaseUrl).toString(),
                      settings.value(SettingsKeys::CliproxyBaseUrl).toString());
    const QString proxyKey = settings.value(SettingsKeys::CliproxyApiKey).toString().trimmed();
    if (sentProxyKey && !proxyKey.isEmpty()) {
        settings.setValue(own, proxyKey);
        settings.remove(own + QStringLiteral("PendingDeletion"));
    }
    if (!sentProxyKey || !proxyKey.isEmpty() || !inKeyring.contains(QStringLiteral("cliproxy-api-key"))) {
        settings.remove(SettingsKeys::CliproxyBaseUrl);
    }
}

// Claude's Fast was the default, saved with every order, and did nothing
// through Claude Code. Left on, it would spend usage credits nobody chose to
// wherever the sign-in's token is used.
void dropInheritedClaudeFast(QSettings &settings)
{
    if (!settings.contains(SettingsKeys::RefinementServices)
        || settings.value(SettingsKeys::AnthropicAuthMode).toString() == QStringLiteral("cliproxy")) {
        return;
    }
    ServiceOrder refinement = ServiceOrderSettingsCodec::refinement(settings);
    QString &speed = refinement.choice(providerKey(ProviderId::Anthropic)).speed;
    if (speed == QStringLiteral("fast")) {
        speed = QStringLiteral("standard");
        ServiceOrderSettingsCodec::storeChosenRefinement(settings, refinement);
    }
}

// Each provider's one sign-in method replaces its auth mode. The OpenAI API
// key and the CLI Proxy API server, with its key, that a mode could name go.
void migrateSignIns(QSettings &settings, bool existingInstall)
{
    constexpr int currentMigrationVersion = 1;
    if (settings.value(SettingsKeys::SignInMigrationVersion).toInt() >= currentMigrationVersion) {
        return;
    }
    settings.setValue(SettingsKeys::SignInMigrationVersion, currentMigrationVersion);
    settings.setValue(SettingsKeys::ChatGptSignIn, signInMethodName(migratedChatGptSignIn(settings)));
    const std::pair<QString, QString> modes[] = {{SettingsKeys::AnthropicAuthMode, SettingsKeys::ClaudeSignIn},
                                                 {SettingsKeys::GeminiAuthMode, SettingsKeys::GeminiSignIn}};
    for (const auto &[mode, signIn] : modes) {
        if (settings.contains(mode)) {
            const bool cliproxy = settings.value(mode).toString() == QStringLiteral("cliproxy");
            settings.setValue(signIn, signInMethodName(cliproxy ? SignInMethod::Cliproxy : SignInMethod::Cli));
        }
    }
    dropInheritedClaudeFast(settings);
    keepProxyKey(settings);
    for (const QString &key : {SettingsKeys::CodexSpeechAuthMode, SettingsKeys::OpenAiAuthMode,
                               SettingsKeys::AnthropicAuthMode, SettingsKeys::GeminiAuthMode,
                               SettingsKeys::RefinementEndpointUseCliproxyKey}) {
        settings.remove(key);
    }
    for (const QString &key : {SettingsKeys::OpenAiApiKey, SettingsKeys::CliproxyApiKey}) {
        settings.remove(key);
        settings.remove(key + QStringLiteral("PendingDeletion"));
    }
    if (existingInstall) {
        // Listed, they are deleted at startup (SecretStore::deleteRetiredEntries).
        QStringList inKeyring = settings.value(SettingsKeys::SecretsInKeyring).toStringList();
        for (const QString &entry : {QStringLiteral("openai-api-key"), QStringLiteral("cliproxy-api-key")}) {
            if (!inKeyring.contains(entry)) inKeyring.append(entry);
        }
        settings.setValue(SettingsKeys::SecretsInKeyring, inKeyring);
    }
}

// Keeps one-pass cleanup for installs that had Astra first in the speech Service Order.
void migrateAstraCleanup(QSettings &settings)
{
    constexpr int currentMigrationVersion = 1;
    if (settings.value(SettingsKeys::AstraCleanupMigrationVersion, 0).toInt() >= currentMigrationVersion) {
        return;
    }
    if (settings.contains(SettingsKeys::SpeechServices)) {
        const ServiceOrder speech = ServiceOrderSettingsCodec::speech(settings);
        if (usesAstraSpeech(speech, speech.main())) {
            const QString openAi = providerKey(ProviderId::OpenAi);
            ServiceOrder refinement = ServiceOrderSettingsCodec::refinement(settings).withMain(openAi);
            refinement.choice(openAi).model = kAstraModel;
            ServiceOrderSettingsCodec::storeChosenRefinement(settings, refinement);
        }
    }
    settings.setValue(SettingsKeys::AstraCleanupMigrationVersion, currentMigrationVersion);
}

} // namespace

bool migrateSettingsIdentity(QSettings &newSettings, QSettings &oldSettings, QString *error)
{
    newSettings.setFallbacksEnabled(false);
    oldSettings.setFallbacksEnabled(false);
    if (newSettings.value(SettingsKeys::IdentityMigrationVersion).toInt() >= identityMigrationVersion) {
        return true;
    }

    const QStringList oldKeys = oldSettings.allKeys();
    const bool existingConfig = !newSettings.allKeys().isEmpty() || !oldKeys.isEmpty();
    for (const QString &key : oldKeys) {
        if (!newSettings.contains(key)) {
            newSettings.setValue(key, oldSettings.value(key));
        }
    }
    if (existingConfig && !newSettings.contains(SettingsKeys::UpdatesLastRunVersion)) {
        newSettings.setValue(SettingsKeys::UpdatesLastRunVersion, QStringLiteral("0.1.0"));
    }
    newSettings.sync();
    if (newSettings.status() != QSettings::NoError) {
        if (error) {
            *error = QStringLiteral("Could not persist migrated settings");
        }
        return false;
    }

    newSettings.setValue(SettingsKeys::IdentityMigrationVersion, identityMigrationVersion);
    newSettings.sync();
    if (newSettings.status() != QSettings::NoError) {
        if (error) {
            *error = QStringLiteral("Could not record settings migration");
        }
        return false;
    }
    return true;
}

void migrateRefinementModels(QSettings &settings)
{
    constexpr int currentMigrationVersion = 2;
    const int version = settings.value(SettingsKeys::RefinementModelMigrationVersion).toInt();
    if (version >= currentMigrationVersion) {
        return;
    }
    const auto replace = [&settings](const QString &key, const QString &from, const QString &to) {
        if (settings.value(key).toString().trimmed() == from) {
            settings.setValue(key, to);
        }
    };
    if (version < 1) {
        replace(SettingsKeys::OpenAiModel, QStringLiteral("gpt-5.6-luna"), QStringLiteral("gpt-6-luna"));
        replace(SettingsKeys::AnthropicModel, QStringLiteral("claude-sonnet-5"),
                QStringLiteral("claude-opus-5-5"));
    }
    // Someone who picked Sonnet 5 after the first migration keeps Sonnet, on
    // the model that replaced it in the picker.
    replace(SettingsKeys::AnthropicModel, QStringLiteral("claude-sonnet-5"),
            QStringLiteral("claude-sonnet-5-5"));
    settings.setValue(SettingsKeys::RefinementModelMigrationVersion, currentMigrationVersion);
}

// What Speecher Keeps replaces Keep insights, which promised "never text or
// audio". So an existing install, whether or not it finished setup, keeps
// stats (nothing where insights were off) until the person chooses text; a
// new install, which had no settings at all, keeps the default.
void migrateHistory(QSettings &settings, bool existingInstall)
{
    constexpr int currentMigrationVersion = 1;
    if (settings.value(SettingsKeys::HistoryMigrationVersion).toInt() >= currentMigrationVersion) {
        return;
    }
    settings.setValue(SettingsKeys::HistoryMigrationVersion, currentMigrationVersion);
    if (settings.contains(SettingsKeys::HistoryKeeps)) {
        return;
    }
    const QVariant insights = settings.value(SettingsKeys::InsightsEnabled);
    if (insights.isValid() && !insights.toBool()) {
        settings.setValue(SettingsKeys::HistoryKeeps, historyKeepName(HistoryKeep::Nothing));
    } else if (existingInstall) {
        settings.setValue(SettingsKeys::HistoryKeeps, historyKeepName(HistoryKeep::Stats));
    }
}

// New installs save recordings in Documents/Speecher. An install that has
// recorded already keeps them where they went, the data folder's recordings,
// unless a folder was chosen.
void migrateRecording(QSettings &settings)
{
    constexpr int currentMigrationVersion = 1;
    if (settings.value(SettingsKeys::RecordingMigrationVersion).toInt() >= currentMigrationVersion) {
        return;
    }
    settings.setValue(SettingsKeys::RecordingMigrationVersion, currentMigrationVersion);
    const QString older =
        QDir(QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation)).filePath(QStringLiteral("recordings"));
    if (settings.value(SettingsKeys::RecordingFolder).toString().isEmpty() && QFileInfo(older).isDir()) {
        settings.setValue(SettingsKeys::RecordingFolder, older);
    }
}

void migrateSavedSettings()
{
    // The format SettingsFile opens, as olderSettings does.
    QSettings newSettings(QSettings::defaultFormat(), QSettings::UserScope,
                          QString::fromLatin1(SettingsKeys::Organization), SettingsKeys::application());
    QString error;
    // Before anything is written: the identity migration copies in the keys
    // the older settings kept.
    if (!makeSettingsPrivate(newSettings, &error)) {
        qWarning().noquote() << "Settings: not migrated, since" << error;
        return;
    }
    const std::unique_ptr<QSettings> older = olderSettings();
    // Before any migration writes its marker: whether an earlier Speecher
    // left settings at all.
    const bool existingInstall = !newSettings.allKeys().isEmpty() || !older->allKeys().isEmpty();
    // An older Speecher left its file, keys and all, open to others.
    if (QFile::exists(older->fileName()) && !makeSettingsPrivate(*older, &error)) {
        qWarning().noquote() << "Settings: the older settings stay readable, since" << error;
    }
    if (!migrateSettingsIdentity(newSettings, *older, &error)) {
        qWarning().noquote() << error;
    }
    migrateRefinementModels(newSettings);
    // Apps first: their paste rules deliver as they did under the output
    // settings migrateDeliverySteps removes.
    migrateApps(newSettings);
    migrateDeliverySteps(newSettings);
    migrateVocabulary(newSettings);
    migrateRules(newSettings);
    migrateCleanupLevel(newSettings);
    migrateHistory(newSettings, existingInstall);
    migrateRecording(newSettings);
    // After the model renames, which it carries into the orders.
    migrateServiceOrder(newSettings, existingInstall);
    // After the order's, which reads the CLI Proxy API server's address; this
    // asks whether Codex dictation was in use.
    migrateSignIns(newSettings, existingInstall);
    migrateAstraCleanup(newSettings);
}

SettingsStore::SettingsStore(QObject *parent)
    : QObject(parent)
    , SettingsCodecs()
{
    m_secrets = new SecretStore(this, this);
}

bool SettingsStore::deleteAll(QString *path)
{
    // Before close, which points every QSettings made afterwards at a
    // throwaway folder.
    QString olderFile;
    if (!deleteOlderSettings(&olderFile)) {
        QString file;
        keepOnlyDeletionMarkers(&file);
        if (path) {
            *path = failedFiles(olderFile, file);
        }
        return false;
    }
    if (m_settings.close({})) {
        return true;
    }
    if (path) {
        *path = m_settings.fileName();
    }
    return false;
}

bool SettingsStore::deleteAllButDeletionMarkers(QString *path)
{
    QString olderFile;
    const bool olderDeleted = deleteOlderSettings(&olderFile);
    QString file;
    const bool markersSaved = keepOnlyDeletionMarkers(&file);
    if (path) {
        *path = failedFiles(olderFile, file);
    }
    if (!markersSaved || !olderDeleted) {
        return false;
    }
    // As after deleteAll, nothing set from now on brings a setting or a key
    // back. Only now: a removal tried again must find the files that stayed.
    QVariantMap kept;
    for (const QString &key : m_settings.allKeys()) {
        kept.insert(key, m_settings.value(key));
    }
    m_settings.close(kept);
    return true;
}

bool SettingsStore::keepOnlyDeletionMarkers(QString *path)
{
    const QStringList markers = m_secrets->deletionMarkers();
    for (const QString &key : m_settings.allKeys()) {
        if (!markers.contains(key)) {
            m_settings.remove(key);
        }
    }
    // So the next start takes neither the markers nor older settings that
    // wouldn't go for settings to import.
    m_settings.setValue(SettingsKeys::IdentityMigrationVersion, identityMigrationVersion);
    if (m_settings.save()) {
        return true;
    }
    if (path) {
        *path = m_settings.fileName();
    }
    return false;
}

SecretStore *SettingsStore::secrets() const
{
    return m_secrets;
}

AppSettings SettingsStore::snapshot() const
{
    return snapshotReading(true);
}

AppSettings SettingsStore::dictationSnapshot() const
{
    return snapshotReading(false);
}

namespace {

// A keyring key and how its value fills the settings.
struct ProviderSecret {
    SecretStore::Secret secret;
    void (*fill)(AppSettings &, const QString &value);
};

// The keyring key a provider reads in a role, if it has one and the snapshot
// has not read it.
std::optional<ProviderSecret> unreadProviderSecret(const AppSettings &settings, ProviderRole role,
                                                   const QString &providerId)
{
    using Secret = SecretStore::Secret;
    const std::optional<ProviderId> provider = parseProviderId(providerId);
    std::optional<ProviderSecret> secret;
    if (role == ProviderRole::Speech && provider == ProviderId::Endpoint) {
        secret = {Secret::SpeechEndpointKey,
                  [](AppSettings &s, const QString &value) { s.speech.server.apiKey = value; }};
    } else if (role == ProviderRole::Speech && provider == ProviderId::Cloud) {
        secret = {Secret::CloudSpeechKeys,
                  [](AppSettings &s, const QString &value) { s.speech.cloudKeys = parseCloudSpeechKeys(value); }};
    } else if (role == ProviderRole::Refinement && provider == ProviderId::Endpoint) {
        secret = {Secret::RefinementEndpointKey,
                  [](AppSettings &s, const QString &value) { s.refinement.server.apiKey = value; }};
    }
    if (secret && !settings.unreadSecretKeys.contains(SecretStore::settingsKey(secret->secret))) {
        return std::nullopt;
    }
    return secret;
}

} // namespace

bool SettingsStore::hasUnreadProviderSecrets(const AppSettings &settings, ProviderRole role, const QString &providerId)
{
    return unreadProviderSecret(settings, role, providerId).has_value();
}

QString SettingsStore::resolveProviderSecrets(AppSettings &settings, ProviderRole role, const QString &providerId)
{
    const std::optional<ProviderSecret> unread = unreadProviderSecret(settings, role, providerId);
    if (!unread) return {};

    // Own QSettings and SecretStore in this worker; never access the GUI cache
    // or its in-flight prefetch jobs from another thread.
    SettingsStore source;
    const QString value = source.secrets()->secret(unread->secret);
    unread->fill(settings, value);
    if (const QString failure = source.secrets()->readFailure(unread->secret); value.isEmpty() && !failure.isEmpty()) {
        return failure;
    }
    settings.unreadSecretKeys.removeAll(SecretStore::settingsKey(unread->secret));
    return {};
}

// Preserve unread state in the draft even if prefetch completes before save.
AppSettings SettingsStore::snapshotReading(bool waitForKeyring) const
{
    AppSettings settings = SettingsCodecs::snapshot();
    const auto read = [this, &settings, waitForKeyring](SecretStore::Secret secret) {
        const QString value = waitForKeyring ? m_secrets->secret(secret) : m_secrets->cachedSecret(secret);
        if (!m_secrets->isSecretKnown(secret)) {
            settings.unreadSecretKeys.append(SecretStore::settingsKey(secret));
        }
        return value;
    };
    settings.refinement.server.apiKey = read(SecretStore::Secret::RefinementEndpointKey);
    settings.speech.server.apiKey = read(SecretStore::Secret::SpeechEndpointKey);
    settings.speech.cloudKeys = parseCloudSpeechKeys(read(SecretStore::Secret::CloudSpeechKeys));
    return settings;
}

bool SettingsStore::edit(const std::function<bool(AppSettings &)> &change)
{
    AppSettings draft = dictationSnapshot();
    const AppSettings before = draft;
    if (!change(draft)) {
        return false;
    }
    // Saving the rest would drop that change without a word.
    if (const QString field = changedUnstoredField(before, draft); !field.isEmpty()) {
        qCritical().noquote() << "Settings: not saved, since the edit changed " + field + ", which is never stored";
        return false;
    }
    return applySnapshot(std::move(draft), before);
}

void SettingsStore::applySnapshot(const AppSettings &draft)
{
    applySnapshot(draft, dictationSnapshot());
}

bool SettingsStore::applySnapshot(AppSettings draft, const AppSettings &previous)
{
    if (m_settings.closed()) {
        qWarning().noquote() << "Settings: not saved, since removing Speecher deleted them";
        return false;
    }
    if (followDefaultCleanupLevel(draft, previous) != EditRefusal::None) {
        qWarning().noquote() << "Settings: not saved, since" << draft.refinement.cleanupLevel
                             << "is not a default Cleanup Level";
        return false;
    }
    using Secret = SecretStore::Secret;
    // A key belongs to its server: moved to another one, a key the edit
    // didn't enter goes, with any save of it waiting its turn, as
    // editRefinementEndpoint drops the refinement endpoint's. A first server
    // keeps a key entered before it.
    const auto moved = [](const QString &from, const QString &to) {
        return !QUrl(from.trimmed()).host().isEmpty() && !sameOrigin(from, to);
    };
    const std::tuple<Secret, QString, QString, bool> keys[] = {
        {Secret::SpeechEndpointKey, draft.speech.server.apiKey, previous.speech.server.apiKey,
         moved(previous.speech.server.baseUrl, draft.speech.server.baseUrl)},
        {Secret::RefinementEndpointKey, draft.refinement.server.apiKey, previous.refinement.server.apiKey, false},
    };
    QList<std::pair<Secret, QString>> secrets;
    for (const auto &[secret, value, before, movedServer] : keys) {
        const QString key = SecretStore::settingsKey(secret);
        // An empty key the draft never read came from a skipped read, not
        // from the person. A key the edit left as it read it stays as it is:
        // saving it again would replace a field's save waiting its turn.
        const bool unchanged = draft.unreadSecretKeys.contains(key)
            ? value.trimmed().isEmpty()
            : !previous.unreadSecretKeys.contains(key) && value.trimmed() == before.trimmed();
        // The clear first, even under a key the edit entered: a clear hides
        // the old key at once, a save only once the keyring answers, after
        // the new server reached the file.
        if (movedServer) {
            secrets.append({secret, QString()});
        }
        if (!unchanged) {
            secrets.append({secret, value});
        }
    }
    // First: a key cleared here is hidden before the settings saved with
    // it, such as a new server for it, can reach the file.
    m_secrets->saveSecrets(secrets);
    writeSnapshot(draft);
    reconcileLaunchAtLogin();
    const AppSettings saved = SettingsCodecs::snapshot();
    if (saved.audio != previous.audio) {
        emit audioCaptureSettingsChanged(saved.audio);
    }
    if (saved.updates != previous.updates) {
        emit updateSettingsChanged();
    }
    emit snapshotApplied(previous);
    return true;
}

void SettingsStore::setLaunchAtLoginReconciler(LaunchAtLoginReconciler reconcile)
{
    m_reconcileLaunchAtLogin = std::move(reconcile);
}

void SettingsStore::reconcileLaunchAtLogin()
{
    if (!m_reconcileLaunchAtLogin) {
        return;
    }
    QString error;
    if (!m_reconcileLaunchAtLogin(SettingsCodecs::launchAtLogin(), &error)) {
        qWarning().noquote() << "launch at login reconciliation failed message=" + error;
    }
}

std::optional<QStringList> SettingsStore::addVocabularyTerms(const QStringList &terms)
{
    // It saves through a QSettings of its own, which would save this one's
    // changes too.
    if (m_settings.closed()) {
        return std::nullopt;
    }
    const std::optional<QStringList> held = SettingsCodecs::addVocabularyTerms(terms);
    if (held && held->size() < terms.size()) {
        emit vocabularyAdded();
    }
    return held;
}

bool SettingsStore::recordCorrectionEvidence(const CorrectionEvidence &evidence,
                                             const QString &applicationId)
{
    if (!SettingsCodecs::correctionLearningEnabled()) {
        return false;
    }
    if (!CorrectionSettingsCodec::recordEvidence(m_settings, evidence, applicationId)) {
        return false;
    }
    emit learnedCorrectionsChanged();
    return true;
}

bool SettingsStore::recordVocabularyUsage(const QString &text)
{
    if (!SettingsCodecs::recordVocabularyUsage(text)) {
        return false;
    }
    emit vocabularyUsageRecorded();
    return true;
}

SettingsFile &SettingsStore::raw()
{
    return m_settings;
}

} // namespace speecher
