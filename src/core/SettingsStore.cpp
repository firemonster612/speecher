#include "core/SettingsStore.h"

#include "core/ChatGptProfile.h"
#include "core/CloudSpeechServices.h"
#include "core/EndpointSettings.h"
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

bool couldHaveUsedCodexPlan()
{
#if defined(Q_OS_MACOS) || defined(Q_OS_WIN)
    // Native sign-ins can outlive both the CLI and its files. Automatic never
    // saved the resolved source. Don't read another app's secrets to decide.
    return true;
#else
    return hasCodexLoginFile();
#endif
}

void migrateOpenAiAuth(QSettings &settings, bool existingInstall)
{
    if (settings.contains(SettingsKeys::CodexSpeechAuthMode) || settings.contains(SettingsKeys::ChatGptSignIn)) {
        return;
    }
    const auto previous = openAiAuthModeFromName(settings.value(SettingsKeys::OpenAiAuthMode).toString());
    if (existingInstall && previous == OpenAiAuthMode::Auto && couldHaveUsedCodexPlan()) {
        settings.setValue(SettingsKeys::OpenAiAuthMode, openAiAuthModeName(OpenAiAuthMode::ChatGpt));
    }
}

// The one ChatGPT sign-in replaces the Codex dictation one: Speecher's own
// where it was ever used, else the sign-in Codex dictation had.
ChatGptSignIn migratedChatGptSignIn(const QSettings &settings)
{
    if (ChatGptProfile::hasUsedPlan()) {
        return ChatGptSignIn::Speecher;
    }
    // Before Codex dictation had a sign-in of its own, it used OpenAI's.
    const QVariant codexDictation = settings.value(SettingsKeys::CodexSpeechAuthMode,
                                                   settings.value(SettingsKeys::OpenAiAuthMode));
    if (codexDictation.toString() == openAiAuthModeName(OpenAiAuthMode::Cliproxy)) {
        return ChatGptSignIn::Cliproxy;
    }
    if (ServiceOrderSettingsCodec::speech(settings).order.contains(providerKey(ProviderId::Codex))
        || hasCodexLoginFile()) {
        return ChatGptSignIn::CodexCli;
    }
    return ChatGptSignIn::Speecher;
}

void migrateChatGptSignIn(QSettings &settings)
{
    if (settings.contains(SettingsKeys::ChatGptSignIn)) {
        return;
    }
    settings.setValue(SettingsKeys::ChatGptSignIn, chatGptSignInName(migratedChatGptSignIn(settings)));
    settings.remove(SettingsKeys::CodexSpeechAuthMode);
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
    migrateOpenAiAuth(newSettings, existingInstall);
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
    // After the order's, as it asks whether Codex dictation was in use.
    migrateChatGptSignIn(newSettings);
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

void loadCloudKeys(AppSettings &settings, const QString &value)
{
    settings.speech.cloudKeys = parseCloudSpeechKeys(value);
    const auto &gemini = *findCloudSpeechService(QStringLiteral("gemini"));
    settings.accounts.geminiApiKey = cloudServiceKey(settings.speech, gemini.id);
    settings.accounts.geminiBaseUrl = cloudServiceAddress(gemini, settings.speech);
}

// The keyring keys a provider reads in a role that the snapshot has not read.
QList<ProviderSecret> unreadProviderSecrets(const AppSettings &settings, ProviderRole role,
                                            const QString &providerId)
{
    using Secret = SecretStore::Secret;
    const std::optional<ProviderId> provider = parseProviderId(providerId);
    const bool endpoint = provider == ProviderId::Endpoint;
    QList<ProviderSecret> secrets;
    const bool gemini = provider == ProviderId::Gemini;
    if (role == ProviderRole::Speech && endpoint) {
        secrets.append({Secret::SpeechEndpointKey,
                        [](AppSettings &s, const QString &value) { s.speech.server.apiKey = value; }});
    }
    if ((role == ProviderRole::Speech && provider == ProviderId::Cloud)
        || (gemini && settings.accounts.geminiAuthMode == GeminiAuthMode::ApiKey)) {
        secrets.append({Secret::CloudSpeechKeys, &loadCloudKeys});
    }
    const RefinementSettings &refinement = settings.refinement;
    const bool refines = role == ProviderRole::Refinement;
    const auto endpointKey = SecretStore::settingsKey(Secret::RefinementEndpointKey);
    if (refines && endpoint) {
        secrets.append({Secret::RefinementEndpointKey,
                        [](AppSettings &s, const QString &value) { s.refinement.server.apiKey = value; }});
    }
    // The server needs the proxy's key only once its own is known to be
    // empty, as refinementEndpointKey picks.
    const bool endpointProxyKey =
        endpoint && !settings.unreadSecretKeys.contains(endpointKey) && usesProxyKey(refinement, settings.accounts);
    const bool remoteProxy = !settings.accounts.cliproxyBaseUrl.isEmpty()
        && ((provider == ProviderId::OpenAi && settings.accounts.openAiAuthMode == OpenAiAuthMode::Cliproxy)
            || (provider == ProviderId::Anthropic && settings.accounts.anthropicAuthMode == AnthropicAuthMode::Cliproxy));
    if ((refines && (endpointProxyKey || remoteProxy))
        || (gemini && settings.accounts.geminiAuthMode == GeminiAuthMode::Cliproxy)) {
        secrets.append({Secret::CliproxyApiKey,
                        [](AppSettings &s, const QString &value) { s.accounts.cliproxyApiKey = value; }});
    }
    secrets.removeIf([&settings](const ProviderSecret &secret) {
        return !settings.unreadSecretKeys.contains(SecretStore::settingsKey(secret.secret));
    });
    return secrets;
}

} // namespace

bool SettingsStore::hasUnreadProviderSecrets(const AppSettings &settings, ProviderRole role, const QString &providerId)
{
    return !unreadProviderSecrets(settings, role, providerId).isEmpty();
}

QString SettingsStore::resolveProviderSecrets(AppSettings &settings, ProviderRole role, const QString &providerId)
{
    if (!hasUnreadProviderSecrets(settings, role, providerId)) return {};

    // Own QSettings and SecretStore in this worker; never access the GUI cache
    // or its in-flight prefetch jobs from another thread.
    SettingsStore source;
    // One at a time: what one read finds decides the next, as the Custom
    // endpoint's own key decides whether the proxy's is needed.
    for (QList<ProviderSecret> unread = unreadProviderSecrets(settings, role, providerId); !unread.isEmpty();
         unread = unreadProviderSecrets(settings, role, providerId)) {
        const auto &[secret, fill] = unread.first();
        const QString value = source.secrets()->secret(secret);
        fill(settings, value);
        if (const QString failure = source.secrets()->readFailure(secret); value.isEmpty() && !failure.isEmpty()) {
            return failure;
        }
        settings.unreadSecretKeys.removeAll(SecretStore::settingsKey(secret));
    }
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
    settings.accounts.cliproxyApiKey = read(SecretStore::Secret::CliproxyApiKey);
    settings.refinement.server.apiKey = read(SecretStore::Secret::RefinementEndpointKey);
    settings.speech.server.apiKey = read(SecretStore::Secret::SpeechEndpointKey);
    loadCloudKeys(settings, read(SecretStore::Secret::CloudSpeechKeys));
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
        {Secret::CliproxyApiKey, draft.accounts.cliproxyApiKey, previous.accounts.cliproxyApiKey,
         moved(previous.accounts.cliproxyBaseUrl, draft.accounts.cliproxyBaseUrl)},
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
