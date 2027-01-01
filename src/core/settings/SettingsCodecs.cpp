#include "core/settings/SettingsCodecs.h"

#include "core/CloudSpeechServices.h"
#include "core/EndpointUrl.h"
#include "core/ProviderChain.h"
#include "core/RefinementRules.h"
#include "core/settings/SettingsKeys.h"

#include "core/Vocabulary.h"
#include "core/settings/CorrectionSettingsCodec.h"
#include "core/settings/AppsSettingsCodec.h"
#include "core/settings/ServiceOrderSettingsCodec.h"
#include "core/settings/VocabularySettingsCodec.h"

#include <QDateTime>
#include <QDir>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLockFile>

#include <algorithm>

namespace speecher {
namespace {

QString normalizedAudioCaptureMode(const QString &value)
{
    const QString mode = value.trimmed();
    if (mode == QStringLiteral("warm") || mode == QStringLiteral("always_open")) {
        return QStringLiteral("warm");
    }
    return QStringLiteral("on_demand");
}

AudioCaptureSettings normalizedAudioCaptureSettings(AudioCaptureSettings settings)
{
    settings.deviceId = settings.deviceId.trimmed();
    settings.mode = normalizedAudioCaptureMode(settings.mode);
    settings.preRollMs = std::clamp(settings.preRollMs, 0, 1500);
    settings.postRollMs = std::clamp(settings.postRollMs, 0, 1500);
    // A cold microphone routinely needs 100-300 ms to deliver its first samples
    // through PulseAudio, so anything shorter than half a second fails at the margin.
    settings.readinessTimeoutMs = std::clamp(settings.readinessTimeoutMs, 500, 3000);
    settings.vadThresholdPercent = std::clamp(settings.vadThresholdPercent, 1, 20);
    return settings;
}

QString normalizedEndpointPath(const QString &path)
{
    const QString trimmed = path.trimmed();
    if (trimmed.isEmpty()) {
        return ServerSettings{}.path;
    }
    return trimmed.startsWith(QLatin1Char('/')) ? trimmed : QLatin1Char('/') + trimmed;
}

QString profileKey(ProviderRole role, const char *field)
{
    return QLatin1String(role == ProviderRole::Speech ? "speech" : "refinement") + QLatin1String(field);
}

// A Writing Profile's own provider for a role and its model. An id no chain
// can hold reads as the page's choice, and a model as the provider's own
// without a provider of the profile's to go with.
std::optional<ServiceChoice> readProfileProvider(const QJsonObject &object, ProviderRole role)
{
    const QString provider = object.value(profileKey(role, "Provider")).toString();
    if (!isChainProviderId(role, provider)) {
        return std::nullopt;
    }
    ServiceChoice first{provider, object.value(profileKey(role, "Model")).toString().trimmed()};
    if (parseProviderId(provider) == ProviderId::Anthropic) {
        first.model = ServiceOrderSettingsCodec::replacedAnthropicModel(first.model);
    }
    return first;
}

// Stored under the keys a profile's provider and model always had, so an
// older release reads them.
void writeProfileProvider(QJsonObject &object, ProviderRole role, const std::optional<ServiceChoice> &first)
{
    if (!first || !isChainProviderId(role, first->service)) {
        return;
    }
    object.insert(profileKey(role, "Provider"), first->service);
    if (!first->model.trimmed().isEmpty()) {
        object.insert(profileKey(role, "Model"), first->model.trimmed());
    }
}

} // namespace

SettingsCodecs::SettingsCodecs()
    : m_settings(QString::fromLatin1(SettingsKeys::Organization),
                 SettingsKeys::application())
{
}

bool SettingsCodecs::launchAtLogin() const
{
#if defined(Q_OS_MACOS) || defined(Q_OS_WIN)
    constexpr bool defaultValue = true;
#else
    constexpr bool defaultValue = false;
#endif
    return m_settings.value(SettingsKeys::LaunchAtLogin, defaultValue).toBool();
}

static std::optional<LocalRunsOn> jobRunsOn(const QSettings &settings, const QString &key)
{
    const QString id = settings.value(key).toString();
    return id.isEmpty() ? std::nullopt : std::optional(localRunsOnFromId(id));
}

static void setJobRunsOn(QSettings &settings, const QString &key, const std::optional<LocalRunsOn> &runsOn)
{
    runsOn ? settings.setValue(key, localRunsOnId(*runsOn)) : settings.remove(key);
}

LocalSpeechSettings SettingsCodecs::localSpeechSettings() const
{
    const LocalSpeechSettings defaults;
    LocalSpeechSettings settings;
    settings.modelChosen = m_settings.value(SettingsKeys::LocalModelChosen, m_settings.contains(SettingsKeys::LocalModel)).toBool();
    // A graphics card saved before the backend was chosen too has no backend
    // saved, and reads as Automatic on that card.
    settings.runsOn.backend = m_settings.value(SettingsKeys::LocalBackend, defaults.runsOn.backend).toString();
    settings.runsOn.deviceId = m_settings.value(SettingsKeys::LocalDevice, QString()).toString();
    settings.dictationRunsOn = jobRunsOn(m_settings, SettingsKeys::LocalDictationRunsOn);
    settings.idleUnloadMinutes =
        std::max(0, m_settings.value(SettingsKeys::LocalIdleUnloadMinutes, defaults.idleUnloadMinutes).toInt());
    const QString speedTestPrefix = SettingsKeys::LocalSpeedTest + QLatin1Char('/');
    for (const QString &key : m_settings.allKeys()) {
        if (!key.startsWith(speedTestPrefix)) {
            continue;
        }
        // Results saved before they were kept per Runs on choice ran on
        // Automatic, the only choice there was.
        QString speedKey = key.mid(speedTestPrefix.size());
        if (!speedKey.contains(QLatin1Char('/'))) {
            speedKey = localSpeedTestKey(speedKey, {});
        }
        settings.speedTestSeconds.insert(speedKey, m_settings.value(key).toDouble());
    }
    return settings;
}

void SettingsCodecs::setLocalSpeechSettings(const LocalSpeechSettings &value)
{
    const auto previous = localSpeechSettings();
    m_settings.setValue(SettingsKeys::LocalModelChosen, value.modelChosen || previous.modelChosen);
    m_settings.setValue(SettingsKeys::LocalBackend, value.runsOn.backend);
    m_settings.setValue(SettingsKeys::LocalDevice, value.runsOn.deviceId);
    setJobRunsOn(m_settings, SettingsKeys::LocalDictationRunsOn, value.dictationRunsOn);
    m_settings.setValue(SettingsKeys::LocalIdleUnloadMinutes, std::max(0, value.idleUnloadMinutes));
    m_settings.remove(SettingsKeys::LocalSpeedTest);
    m_settings.beginGroup(SettingsKeys::LocalSpeedTest);
    for (auto it = value.speedTestSeconds.cbegin(); it != value.speedTestSeconds.cend(); ++it) {
        m_settings.setValue(it.key(), it.value());
    }
    m_settings.endGroup();
}

ServerSettings SettingsCodecs::speechServer() const
{
    ServerSettings settings;
    settings.baseUrl = endpointServerBase(m_settings.value(SettingsKeys::SpeechEndpointBaseUrl, QString()).toString());
    settings.path = normalizedEndpointPath(m_settings.value(SettingsKeys::SpeechEndpointPath, settings.path).toString());
    return settings;
}

void SettingsCodecs::setSpeechServer(const ServerSettings &value)
{
    m_settings.setValue(SettingsKeys::SpeechEndpointBaseUrl, endpointServerBase(value.baseUrl));
    m_settings.setValue(SettingsKeys::SpeechEndpointPath, normalizedEndpointPath(value.path));
}

QMap<QString, QString> SettingsCodecs::cloudSpeechAddresses() const
{
    QMap<QString, QString> addresses;
    const QJsonObject stored =
        QJsonDocument::fromJson(m_settings.value(SettingsKeys::CloudSpeechAddresses, QString()).toString().toUtf8()).object();
    for (auto it = stored.constBegin(); it != stored.constEnd(); ++it) {
        if (const QString origin = cloudAddressOrigin(it.value().toString()); !origin.isEmpty()) {
            addresses.insert(it.key(), origin);
        }
    }
    return addresses;
}

void SettingsCodecs::setCloudSpeechAddresses(const QMap<QString, QString> &value)
{
    QJsonObject stored;
    for (auto it = value.cbegin(); it != value.cend(); ++it) {
        stored.insert(it.key(), it.value());
    }
    if (stored.isEmpty()) {
        m_settings.remove(SettingsKeys::CloudSpeechAddresses);
    } else {
        m_settings.setValue(SettingsKeys::CloudSpeechAddresses,
                            QString::fromUtf8(QJsonDocument(stored).toJson(QJsonDocument::Compact)));
    }
}

ServerSettings SettingsCodecs::refinementServer() const
{
    ServerSettings settings;
    const QString format = m_settings.value(SettingsKeys::RefinementEndpointFormat, settings.format).toString();
    settings.format = format == QStringLiteral("anthropic") ? format : QStringLiteral("openai");
    settings.baseUrl = withoutTrailingSlashes(m_settings.value(SettingsKeys::RefinementEndpointBaseUrl, QString()).toString());
    return settings;
}

void SettingsCodecs::setRefinementServer(const ServerSettings &value)
{
    m_settings.setValue(SettingsKeys::RefinementEndpointFormat,
                        value.format == QStringLiteral("anthropic") ? value.format : QStringLiteral("openai"));
    m_settings.setValue(SettingsKeys::RefinementEndpointBaseUrl, withoutTrailingSlashes(value.baseUrl));
}

LocalRunnerSettings SettingsCodecs::localRunnerSettings() const
{
    LocalRunnerSettings settings;
    const QString previousDefault = m_settings.value(SettingsKeys::LocalRunnerModel, QString()).toString().isEmpty()
        ? QString() : QStringLiteral("ollama");
    const QString runner = m_settings.value(SettingsKeys::LocalRunner, previousDefault).toString();
    if (runner == QStringLiteral("ollama") || runner == QStringLiteral("lmstudio") || runner == QStringLiteral("llama-server")) {
        settings.runner = runner;
    }
    return settings;
}

void SettingsCodecs::setLocalRunnerSettings(const LocalRunnerSettings &value)
{
    const bool known = value.runner == QStringLiteral("ollama") || value.runner == QStringLiteral("lmstudio")
        || value.runner == QStringLiteral("llama-server");
    m_settings.setValue(SettingsKeys::LocalRunner, known ? value.runner : QString());
}

// Entries lose the profiles the settings no longer hold, on the way in and
// out, so a profile recreated under a deleted one's id does not inherit them.
static QList<VocabularyEntry> withOfferedProfiles(QList<VocabularyEntry> entries,
                                                  const QList<WritingProfileSettings> &profiles)
{
    for (VocabularyEntry &entry : entries) {
        entry.profiles = offeredVocabularyProfiles(entry.profiles, profiles);
    }
    return entries;
}

QList<VocabularyEntry> SettingsCodecs::vocabularyEntries() const
{
    const QByteArray saved = m_settings.value(SettingsKeys::Vocabulary).toByteArray();
    if (saved != m_vocabularySaved) {
        m_vocabulary = VocabularySettingsCodec::load(m_settings);
        m_vocabularySaved = saved;
    }
    return withOfferedProfiles(m_vocabulary, writingProfileSettings());
}

void SettingsCodecs::setVocabularyEntries(const QList<VocabularyEntry> &entries)
{
    VocabularySettingsCodec::store(m_settings, withOfferedProfiles(entries, writingProfileSettings()));
}

bool SettingsCodecs::recordVocabularyUsage(const QString &text)
{
    return VocabularySettingsCodec::recordUsage(m_settings, text);
}

std::optional<QStringList> SettingsCodecs::addVocabularyTerms(const QStringList &terms)
{
    // Its own QSettings, because one keeps reporting a failed sync forever:
    // after one failed add, every later one would report a failure too.
    SettingsCodecs settings;
    // Two `vocabulary add`s with no app running would each read the list, and
    // the second to write would drop the first one's terms. Windows keeps the
    // settings in the registry, so its lock goes in the per-user temp folder.
    // Not <file>.lock, which QSettings takes for itself while it syncs.
#ifdef Q_OS_WIN
    QLockFile lock(QDir::temp().filePath(SettingsKeys::application() + QStringLiteral("-vocabulary.lock")));
#else
    QLockFile lock(settings.m_settings.fileName() + QStringLiteral(".vocabulary.lock"));
#endif
    if (!lock.tryLock(5000)) {
        return std::nullopt;
    }
    // Re-reads what another process saved since this one opened the settings.
    settings.m_settings.sync();
    const QList<VocabularyEntry> saved = settings.vocabularyEntries();
    QList<VocabularyEntry> entries = saved;
    QStringList held;
    for (const QString &term : terms) {
        const QString cleaned = term.simplified();
        // A term limited to some Writing Profiles counts too: adding it again
        // for every profile would list it twice.
        const bool listed = std::any_of(entries.cbegin(), entries.cend(), [&cleaned](const VocabularyEntry &entry) {
            return !entry.isReplacement() && entry.term.compare(cleaned, Qt::CaseInsensitive) == 0;
        });
        if (listed) {
            held.append(term);
        } else {
            entries.append({cleaned});
        }
    }
    if (held.size() == terms.size()) {
        return held;
    }
    settings.setVocabularyEntries(entries);
    settings.m_settings.sync();
    if (settings.m_settings.status() != QSettings::NoError) {
        // Every QSettings on the file shares its unsaved values, so the
        // running app would show and use terms that were never saved.
        settings.setVocabularyEntries(saved);
        return std::nullopt;
    }
    return held;
}

AudioCaptureSettings SettingsCodecs::audioCaptureSettings() const
{
    return normalizedAudioCaptureSettings({
        m_settings.value(SettingsKeys::AudioDeviceId, QString()).toString(),
        m_settings.value(SettingsKeys::AudioCaptureMode, QStringLiteral("on_demand")).toString(),
        m_settings.value(SettingsKeys::AudioVadEnabled, false).toBool(),
        m_settings.value(SettingsKeys::AudioPreRollMs, 250).toInt(),
        m_settings.value(SettingsKeys::AudioPostRollMs, 200).toInt(),
        m_settings.value(SettingsKeys::AudioReadinessTimeoutMs, 900).toInt(),
        m_settings.value(SettingsKeys::AudioVadThresholdPercent, 2).toInt(),
    });
}

void SettingsCodecs::setAudioCaptureSettings(const AudioCaptureSettings &value)
{
    const AudioCaptureSettings settings = normalizedAudioCaptureSettings(value);
    m_settings.setValue(SettingsKeys::AudioDeviceId, settings.deviceId);
    m_settings.setValue(SettingsKeys::AudioCaptureMode, settings.mode);
    m_settings.setValue(SettingsKeys::AudioVadEnabled, settings.vadEnabled);
    m_settings.setValue(SettingsKeys::AudioPreRollMs, settings.preRollMs);
    m_settings.setValue(SettingsKeys::AudioPostRollMs, settings.postRollMs);
    m_settings.setValue(SettingsKeys::AudioReadinessTimeoutMs, settings.readinessTimeoutMs);
    m_settings.setValue(SettingsKeys::AudioVadThresholdPercent, settings.vadThresholdPercent);
}

// What names a deleted profile loses it, here where settings are read and
// written: the app or type then follows the wider place instead.
static AppsSettings withoutDeletedProfiles(AppsSettings apps, const QList<WritingProfileSettings> &profiles)
{
    const auto drop = [&profiles](std::optional<QString> &profile) {
        if (profile && offeredWritingProfile(*profile, profiles, QString()).isEmpty()) {
            profile.reset();
        }
    };
    for (AppEntry &entry : apps.apps) {
        drop(entry.writingProfile);
    }
    for (AppTypeSettings &type : apps.types) {
        drop(type.writingProfile);
    }
    return apps;
}

AppsSettings SettingsCodecs::apps() const
{
    return withoutDeletedProfiles(AppsSettingsCodec::load(m_settings), writingProfileSettings());
}

void SettingsCodecs::setApps(const AppsSettings &value)
{
    AppsSettingsCodec::store(m_settings, withoutDeletedProfiles(value, writingProfileSettings()));
}

ScreenLearningSettings SettingsCodecs::screenLearning() const
{
    const auto saved = QJsonDocument::fromJson(m_settings.value(SettingsKeys::ScreenLearning, {}).toByteArray()).object();
    ScreenLearningSettings options;
    options.enabled = saved.value(QStringLiteral("enabled")).toBool();
    options.seconds = std::clamp(saved.value(QStringLiteral("seconds")).toInt(options.seconds), 5, 120);
    options.provider = saved.value(QStringLiteral("provider")).toString(options.provider);
    options.model = saved.value(QStringLiteral("model")).toString(options.model);
    options.effort = saved.value(QStringLiteral("effort")).toString(options.effort);
    for (const auto &app : saved.value(QStringLiteral("excludedApps")).toArray()) {
        if (!app.toString().isEmpty()) options.excludedApps.append(app.toString());
    }
    return options;
}

void SettingsCodecs::setScreenLearning(const ScreenLearningSettings &options)
{
    const QJsonObject saved{{QStringLiteral("enabled"), options.enabled},
                            {QStringLiteral("seconds"), options.seconds},
                            {QStringLiteral("provider"), options.provider},
                            {QStringLiteral("model"), options.model},
                            {QStringLiteral("effort"), options.effort},
                            {QStringLiteral("excludedApps"), QJsonArray::fromStringList(options.excludedApps)}};
    m_settings.setValue(SettingsKeys::ScreenLearning, QJsonDocument(saved).toJson(QJsonDocument::Compact));
}

bool SettingsCodecs::correctionLearningEnabled() const
{
    return CorrectionSettingsCodec::learningEnabled(m_settings);
}

HistorySettings SettingsCodecs::historySettings() const
{
    const HistorySettings defaults;
    HistorySettings history;
    history.keeps = historyKeepFromName(m_settings.value(SettingsKeys::HistoryKeeps, QString()).toString()).value_or(defaults.keeps);
    history.textDays = qMax(0, m_settings.value(SettingsKeys::HistoryTextDays, defaults.textDays).toInt());
    history.audioDays = qMax(-1, m_settings.value(SettingsKeys::HistoryAudioDays, defaults.audioDays).toInt());
    return history;
}

void SettingsCodecs::setHistorySettings(const HistorySettings &history)
{
    m_settings.setValue(SettingsKeys::HistoryKeeps, historyKeepName(history.keeps));
    m_settings.setValue(SettingsKeys::HistoryTextDays, history.textDays);
    m_settings.setValue(SettingsKeys::HistoryAudioDays, history.audioDays);
}

static std::optional<ServiceChoice> meetingChoice(const QSettings &settings, const QString &key)
{
    const QJsonObject saved = QJsonDocument::fromJson(settings.value(key, QByteArray()).toByteArray()).object();
    const QString service = saved.value(QStringLiteral("service")).toString();
    return isChainProviderId(ProviderRole::Speech, service)
        ? std::optional(ServiceChoice{service, saved.value(QStringLiteral("model")).toString()})
        : std::nullopt;
}

static void setMeetingChoice(QSettings &settings, const QString &key, const std::optional<ServiceChoice> &choice)
{
    if (!choice) {
        settings.remove(key);
        return;
    }
    settings.setValue(key, QJsonDocument(QJsonObject{{QStringLiteral("service"), choice->service},
                                                     {QStringLiteral("model"), choice->model}})
                               .toJson(QJsonDocument::Compact));
}

RecordingSettings SettingsCodecs::recordingSettings() const
{
    const RecordingSettings defaults;
    RecordingSettings recording;
    recording.systemAudio = m_settings.value(SettingsKeys::RecordingSources, QStringLiteral("both")).toString() != QStringLiteral("mic");
    recording.first = meetingChoice(m_settings, SettingsKeys::RecordingFirst);
    recording.second = meetingChoice(m_settings, SettingsKeys::RecordingSecond);
    recording.firstRunsOn = jobRunsOn(m_settings, SettingsKeys::RecordingFirstRunsOn);
    recording.secondRunsOn = jobRunsOn(m_settings, SettingsKeys::RecordingSecondRunsOn);
    recording.speakersRunsOn = jobRunsOn(m_settings, SettingsKeys::RecordingSpeakersRunsOn);
    recording.secondPass = m_settings.value(SettingsKeys::RecordingSecondPass, defaults.secondPass).toBool();
    recording.writingProfile = m_settings.value(SettingsKeys::RecordingWritingProfile, QString()).toString();
    recording.cleanUp = m_settings.value(SettingsKeys::RecordingCleanUp, defaults.cleanUp).toBool();
    recording.folder = m_settings.value(SettingsKeys::RecordingFolder, QString()).toString();
    recording.format = m_settings.value(SettingsKeys::RecordingFormat, QString()).toString() == QStringLiteral("txt")
        ? RecordingFormat::PlainText
        : RecordingFormat::Markdown;
    recording.keepAudio = m_settings.value(SettingsKeys::RecordingKeepAudio, defaults.keepAudio).toBool();
    recording.autoStopMinutes = qMax(0, m_settings.value(SettingsKeys::RecordingAutoStopMinutes, defaults.autoStopMinutes).toInt());
    recording.showPill = m_settings.value(SettingsKeys::RecordingShowPill, defaults.showPill).toBool();
    recording.rememberVoices = m_settings.value(SettingsKeys::RecordingRememberVoices, defaults.rememberVoices).toBool();
    recording.detectCalls = m_settings.value(SettingsKeys::RecordingDetectCalls, defaults.detectCalls).toBool();
    const QJsonObject choices =
        QJsonDocument::fromJson(m_settings.value(SettingsKeys::RecordingCallApps, QByteArray()).toByteArray()).object();
    for (auto it = choices.begin(); it != choices.end(); ++it) {
        if (const std::optional<CallAppChoice> choice = callAppChoiceFromName(it.value().toString())) {
            recording.callApps.insert(it.key(), *choice);
        }
    }
    recording.callEnd = callEndChoiceFromName(m_settings.value(SettingsKeys::RecordingCallEnd, QString()).toString());
    return recording;
}

void SettingsCodecs::setRecordingSettings(const RecordingSettings &recording)
{
    m_settings.setValue(SettingsKeys::RecordingSources, recording.systemAudio ? QStringLiteral("both") : QStringLiteral("mic"));
    setMeetingChoice(m_settings, SettingsKeys::RecordingFirst, recording.first);
    setMeetingChoice(m_settings, SettingsKeys::RecordingSecond, recording.second);
    m_settings.setValue(SettingsKeys::RecordingSecondPass, recording.secondPass);
    setJobRunsOn(m_settings, SettingsKeys::RecordingFirstRunsOn, recording.firstRunsOn);
    setJobRunsOn(m_settings, SettingsKeys::RecordingSecondRunsOn, recording.secondRunsOn);
    setJobRunsOn(m_settings, SettingsKeys::RecordingSpeakersRunsOn, recording.speakersRunsOn);
    m_settings.setValue(SettingsKeys::RecordingWritingProfile, recording.writingProfile);
    m_settings.setValue(SettingsKeys::RecordingCleanUp, recording.cleanUp);
    m_settings.setValue(SettingsKeys::RecordingFolder, recording.folder);
    m_settings.setValue(SettingsKeys::RecordingFormat,
                        recording.format == RecordingFormat::PlainText ? QStringLiteral("txt") : QStringLiteral("md"));
    m_settings.setValue(SettingsKeys::RecordingKeepAudio, recording.keepAudio);
    m_settings.setValue(SettingsKeys::RecordingAutoStopMinutes, recording.autoStopMinutes);
    m_settings.setValue(SettingsKeys::RecordingShowPill, recording.showPill);
    m_settings.setValue(SettingsKeys::RecordingRememberVoices, recording.rememberVoices);
    m_settings.setValue(SettingsKeys::RecordingDetectCalls, recording.detectCalls);
    QJsonObject choices;
    for (auto it = recording.callApps.cbegin(); it != recording.callApps.cend(); ++it) {
        choices.insert(it.key(), callAppChoiceName(it.value()));
    }
    m_settings.setValue(SettingsKeys::RecordingCallApps, QJsonDocument(choices).toJson(QJsonDocument::Compact));
    m_settings.setValue(SettingsKeys::RecordingCallEnd, callEndChoiceName(recording.callEnd));
}

static QString offeredChoice(const QString &value, const QStringList &builtIn, const QString &fallback)
{
    const QString id = value.trimmed().toLower();
    return builtIn.contains(id) ? id : fallback;
}

QJsonArray refinementRulesJson(const QList<RefinementRule> &rules)
{
    QJsonArray array;
    for (const RefinementRule &rule : rules) {
        array.append(QJsonObject{{QStringLiteral("id"), rule.id},
                                 {QStringLiteral("name"), rule.name},
                                 {QStringLiteral("instruction"), rule.instruction},
                                 {QStringLiteral("everyProfile"), rule.everyProfile}});
    }
    return array;
}

QJsonObject ruleSwitchesJson(const QMap<QString, bool> &switches)
{
    QJsonObject object;
    for (auto it = switches.cbegin(); it != switches.cend(); ++it) {
        object.insert(it.key(), it.value());
    }
    return object;
}

static QList<RefinementRule> refinementRulesFromJson(const QJsonArray &array)
{
    QList<RefinementRule> rules;
    for (const QJsonValue &item : array) {
        const QJsonObject object = item.toObject();
        rules.append({object.value(QStringLiteral("id")).toString(), object.value(QStringLiteral("name")).toString(),
                      object.value(QStringLiteral("instruction")).toString(),
                      object.value(QStringLiteral("everyProfile")).toBool()});
    }
    return rules;
}

// The profiles the user added, which follow the built-ins in stored order.
static QList<WritingProfileSettings> customWritingProfiles(const QList<WritingProfileSettings> &profiles)
{
    QList<WritingProfileSettings> custom;
    for (const WritingProfileSettings &profile : profiles) {
        if (profile.profile.startsWith(kCustomIdPrefix)) {
            custom.append(profile);
        }
    }
    return custom;
}

QList<WritingProfileSettings> SettingsCodecs::writingProfileSettings() const
{
    const QByteArray encoded = m_settings.value(SettingsKeys::WritingProfiles, QByteArray()).toByteArray();
    const QJsonDocument document = QJsonDocument::fromJson(encoded);
    if (!document.isArray()) {
        return defaultWritingProfileSettings();
    }
    const QList<RefinementRule> rules = refinementRules();
    QList<WritingProfileSettings> settings;
    for (const QJsonValue &item : document.array()) {
        const QJsonObject object = item.toObject();
        WritingProfileSettings profile;
        profile.profile = writingProfileFromName(object.value(QStringLiteral("profile")).toString());
        profile.cleanupStrength = offeredChoice(object.value(QStringLiteral("cleanupStrength")).toString(),
                                                kBuiltInCleanupLevels, {});
        profile.tone = offeredChoice(object.value(QStringLiteral("tone")).toString(), kBuiltInTones,
                                     QStringLiteral("none"));
        const QJsonObject switches = object.value(QStringLiteral("rules")).toObject();
        for (auto it = switches.constBegin(); it != switches.constEnd(); ++it) {
            if (ruleExists(it.key(), rules)) {
                profile.rules.insert(it.key(), it.value().toBool());
            }
        }
        profile.name = object.value(QStringLiteral("name")).toString();
        profile.outputLanguage = object.value(QStringLiteral("outputLanguage")).toString();
        profile.speechFirst = readProfileProvider(object, ProviderRole::Speech);
        profile.refinementFirst = readProfileProvider(object, ProviderRole::Refinement);
        settings.append(profile);
    }
    bool hasAiCoding = false;
    for (const WritingProfileSettings &entry : settings) {
        if (entry.profile == WritingProfile::AiCoding) {
            hasAiCoding = true;
            break;
        }
    }
    QList<WritingProfileSettings> complete;
    for (const WritingProfileSettings &fallback : defaultWritingProfileSettings()) {
        WritingProfileSettings resolved = writingProfileSettingsFor(settings, fallback.profile);
        // Settings saved before the AI coding profile existed inherit Work's
        // tuning, since AI coding apps used the Work profile back then.
        if (fallback.profile == WritingProfile::AiCoding && !hasAiCoding) {
            resolved = writingProfileSettingsFor(settings, WritingProfile::Work);
            resolved.profile = WritingProfile::AiCoding;
        }
        complete.append(resolved);
    }
    return complete + customWritingProfiles(settings);
}

void SettingsCodecs::setWritingProfileSettings(const QList<WritingProfileSettings> &value)
{
    const QList<RefinementRule> rules = refinementRules();
    QList<WritingProfileSettings> profiles;
    for (const WritingProfileSettings &fallback : defaultWritingProfileSettings()) {
        profiles.append(writingProfileSettingsFor(value, fallback.profile));
    }
    QJsonArray array;
    for (const WritingProfileSettings &settings : profiles + customWritingProfiles(value)) {
        QMap<QString, bool> switches = settings.rules;
        switches.removeIf([&rules](const auto &entry) { return !ruleExists(entry.key(), rules); });
        QJsonObject object{
            {QStringLiteral("profile"), settings.profile},
            {QStringLiteral("cleanupStrength"),
             offeredChoice(settings.cleanupStrength, kBuiltInCleanupLevels, {})},
            {QStringLiteral("tone"), offeredChoice(settings.tone, kBuiltInTones, QStringLiteral("none"))},
            {QStringLiteral("rules"), ruleSwitchesJson(switches)},
        };
        if (!isBuiltInWritingProfile(settings.profile)) {
            object.insert(QStringLiteral("name"), settings.name);
        }
        if (!settings.outputLanguage.isEmpty()) {
            object.insert(QStringLiteral("outputLanguage"), settings.outputLanguage);
        }
        writeProfileProvider(object, ProviderRole::Speech, settings.speechFirst);
        writeProfileProvider(object, ProviderRole::Refinement, settings.refinementFirst);
        array.append(object);
    }
    m_settings.setValue(SettingsKeys::WritingProfiles,
                        QJsonDocument(array).toJson(QJsonDocument::Compact));
    // A deleted profile leaves the stored terms it limited now, not only
    // when they are next read.
    setVocabularyEntries(vocabularyEntries());
}

QList<RefinementRule> SettingsCodecs::refinementRules() const
{
    return refinementRulesFromJson(
        QJsonDocument::fromJson(m_settings.value(SettingsKeys::RefinementRules, QByteArray()).toByteArray()).array());
}

void SettingsCodecs::setRefinementRules(const QList<RefinementRule> &value)
{
    m_settings.setValue(SettingsKeys::RefinementRules,
                        QJsonDocument(refinementRulesJson(value)).toJson(QJsonDocument::Compact));
}

DeliverySteps SettingsCodecs::deliverySteps() const
{
    const DeliverySteps unset;
    const DeliverySteps steps{
        .insert = m_settings.value(SettingsKeys::InsertThroughAccessibility, unset.insert).toBool(),
        .press = m_settings.value(SettingsKeys::PressPasteKeys, unset.press).toBool(),
        .keep = m_settings.value(SettingsKeys::KeepOnClipboard, unset.keep).toBool(),
    };
    // A file edited by hand to turn every step off still delivers somehow.
    return steps.any() ? steps : DeliverySteps{.insert = false, .press = false, .keep = true};
}

void SettingsCodecs::setDeliverySteps(const DeliverySteps &value)
{
    m_settings.setValue(SettingsKeys::InsertThroughAccessibility, value.insert);
    m_settings.setValue(SettingsKeys::PressPasteKeys, value.press);
    m_settings.setValue(SettingsKeys::KeepOnClipboard, value.keep);
}

void SettingsCodecs::setYdotoolEnabled(bool value)
{
    m_settings.setValue(SettingsKeys::YdotoolEnabled, value);
}

namespace {

QString globalShortcutKey(GlobalShortcutRole role)
{
    switch (role) {
    case GlobalShortcutRole::Cancel:
        return SettingsKeys::CancelShortcut;
    case GlobalShortcutRole::Pause:
        return SettingsKeys::PauseShortcut;
    case GlobalShortcutRole::PasteAgain:
        return SettingsKeys::PasteAgainShortcut;
    case GlobalShortcutRole::Recording:
        return SettingsKeys::RecordingShortcut;
    case GlobalShortcutRole::Dictation:
        break;
    }
    return SettingsKeys::GlobalShortcut;
}

QString portalShortcutClearedKey(GlobalShortcutRole role)
{
    return globalShortcutKey(role) + QStringLiteral("PortalCleared");
}

} // namespace

ShortcutBinding SettingsCodecs::globalShortcut(GlobalShortcutRole role) const
{
    return ShortcutBinding::fromString(m_settings.value(globalShortcutKey(role), QString()).toString());
}

void SettingsCodecs::setGlobalShortcut(GlobalShortcutRole role, const ShortcutBinding &value)
{
    m_settings.setValue(globalShortcutKey(role), value.toString());
}

bool SettingsCodecs::globalShortcutCleared(GlobalShortcutRole role) const
{
    return m_settings.contains(globalShortcutKey(role)) && globalShortcut(role).isEmpty();
}

void SettingsCodecs::forgetGlobalShortcutCombination(GlobalShortcutRole role)
{
    if (!globalShortcut(role).isSingleKey()) {
        m_settings.remove(globalShortcutKey(role));
    }
}

void SettingsCodecs::forgetGlobalShortcutSingleKey(GlobalShortcutRole role)
{
    if (globalShortcut(role).isSingleKey()) {
        m_settings.remove(globalShortcutKey(role));
    }
}

bool SettingsCodecs::portalShortcutCleared(GlobalShortcutRole role) const
{
    return m_settings.value(portalShortcutClearedKey(role), false).toBool();
}

void SettingsCodecs::setPortalShortcutCleared(GlobalShortcutRole role, bool value)
{
    if (value) {
        m_settings.setValue(portalShortcutClearedKey(role), true);
    } else {
        m_settings.remove(portalShortcutClearedKey(role));
    }
}

namespace {

// Stored as the "settings" token earlier releases write, which may sit in a
// list with "listening", so a restart from one of them reopens the window too.
const QString reopenMainWindowToken = QStringLiteral("settings");

} // namespace

bool SettingsCodecs::updatesReopenMainWindow() const
{
    return m_settings.value(SettingsKeys::UpdatesRestoreState, QString()).toString().contains(reopenMainWindowToken);
}

void SettingsCodecs::setUpdatesReopenMainWindow(bool value)
{
    if (value) {
        m_settings.setValue(SettingsKeys::UpdatesRestoreState, reopenMainWindowToken);
        m_settings.setValue(SettingsKeys::UpdatesRestoreStateTime,
                            QDateTime::currentMSecsSinceEpoch());
    } else {
        m_settings.remove(SettingsKeys::UpdatesRestoreState);
        m_settings.remove(SettingsKeys::UpdatesRestoreStateTime);
    }
}

qint64 SettingsCodecs::updatesReopenMainWindowTime() const
{
    return m_settings.value(SettingsKeys::UpdatesRestoreStateTime, 0).toLongLong();
}

qint64 SettingsCodecs::updatesLastCheckTime() const
{
    return m_settings.value(SettingsKeys::UpdatesLastCheckTime, 0).toLongLong();
}

void SettingsCodecs::setUpdatesLastCheckTime(qint64 value)
{
    m_settings.setValue(SettingsKeys::UpdatesLastCheckTime, value);
}

QString SettingsCodecs::updatesDismissedVersion() const
{
    return m_settings.value(SettingsKeys::UpdatesDismissedVersion, QString()).toString();
}

void SettingsCodecs::setUpdatesDismissedVersion(const QString &value)
{
    m_settings.setValue(SettingsKeys::UpdatesDismissedVersion, value);
}

QString SettingsCodecs::updatesLastRunVersion() const
{
    return m_settings.value(SettingsKeys::UpdatesLastRunVersion, QString()).toString();
}

void SettingsCodecs::setUpdatesLastRunVersion(const QString &value)
{
    m_settings.setValue(SettingsKeys::UpdatesLastRunVersion, value);
}

qint64 SettingsCodecs::updatesLastRunBuildNumber() const
{
    return m_settings.value(SettingsKeys::UpdatesLastRunBuildNumber, -1).toLongLong();
}

void SettingsCodecs::setUpdatesLastRunBuildNumber(qint64 value)
{
    m_settings.setValue(SettingsKeys::UpdatesLastRunBuildNumber, value);
}

QString SettingsCodecs::updatesPendingWhatsNewVersion() const
{
    return m_settings.value(SettingsKeys::UpdatesPendingWhatsNewVersion, QString()).toString();
}

void SettingsCodecs::setUpdatesPendingWhatsNewVersion(const QString &value)
{
    m_settings.setValue(SettingsKeys::UpdatesPendingWhatsNewVersion, value);
}

QString SettingsCodecs::cliproxyOauthDir() const
{
    const QString configured = m_settings.value(SettingsKeys::CliproxyOauthDir, QString()).toString().trimmed();
    if (!configured.isEmpty()) {
        return configured;
    }
    // CLI Proxy API's stock auth-dir is ~/.cli-proxy-api; installs may configure
    // another location. Prefer whichever candidate actually holds account files.
    const QStringList candidates{
        QDir::homePath() + QStringLiteral("/.cli-proxy-api"),
        QDir::homePath() + QStringLiteral("/.local/share/cliproxy-api/oauth"),
    };
    for (const QString &candidate : candidates) {
        if (!QDir(candidate).entryList({QStringLiteral("claude-*.json"), QStringLiteral("codex-*.json"),
                                        QStringLiteral("antigravity-*.json")},
                                       QDir::Files).isEmpty()) {
            return candidate;
        }
    }
    for (const QString &candidate : candidates) {
        if (QDir(candidate).exists()) {
            return candidate;
        }
    }
    return candidates.first();
}

QString defaultClaudeCredentialsPath()
{
    QString configDir = qEnvironmentVariable("CLAUDE_CONFIG_DIR");
    if (configDir.isEmpty()) configDir = QDir::homePath() + QStringLiteral("/.claude");
    // As Claude Code spells it, whatever the shell typed.
    configDir = configDir.normalized(QString::NormalizationForm_C);
    return QDir(configDir).filePath(QStringLiteral(".credentials.json"));
}

} // namespace speecher
