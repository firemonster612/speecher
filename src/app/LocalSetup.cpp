#include "app/LocalSetup.h"

#include "app/ProviderAvailability.h"
#include "core/CloudSpeechServices.h"
#include "core/ProviderChain.h"
#include "core/ProviderTable.h"
#include "core/SettingsStore.h"
#include "core/ProviderReadiness.h"
#include "core/QuickCleanupUse.h"
#include "core/settings/SettingsKeys.h"
#include "providers/CloudSpeechRequest.h"
#include "providers/LocalModelStore.h"
#include "providers/ProviderProbe.h"
#include "providers/ProviderRegistry.h"
#ifdef SPEECHER_WITH_QUICK_CLEANUP
#include "providers/QuickCleanupEngine.h"
#endif
#ifdef SPEECHER_WITH_LOCAL_SPEECH
#include "providers/LocalSpeechTranscriber.h"
#endif

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QTimer>

#include <algorithm>

namespace speecher {
namespace {

// What a refinement server's connection check depends on. The model is
// picked from its answer, so choosing one keeps the verdict and the list.
RefinementEndpoint connection(RefinementEndpoint endpoint)
{
    endpoint.model.clear();
    return endpoint;
}

// The speech server dictation may use, anywhere in the order, once it has
// an address to ask.
std::optional<ServerSettings> speechEndpointInUse(const AppSettings &settings)
{
    if (!serviceChain(settings.speech).contains(providerKey(ProviderId::Endpoint))
        || settings.speech.server.baseUrl.isEmpty()) {
        return std::nullopt;
    }
    return settings.speech.server;
}

std::optional<RefinementEndpoint> refinementEndpointInUse(const AppSettings &settings)
{
    const RefinementEndpoint endpoint = resolvedRefinementEndpoint(settings.refinement, settings.accounts);
    if (!serviceChain(settings.refinement).contains(providerKey(ProviderId::Endpoint)) || endpoint.apiBase.isEmpty()) {
        return std::nullopt;
    }
    return connection(endpoint);
}

// The cleanup model the "local" refinement entry names.
QString &runnerModel(AppSettings &settings)
{
    return settings.refinement.services.choice(providerKey(ProviderId::Local)).model;
}

constexpr int kEndpointCheckDelayMs = 800;

} // namespace

RunnerChoice resolveRunnerChoice(const RunnerSelection &saved,
                                const QList<DetectedRunner> &runners,
                                const std::optional<CleanupModel> &suggestion)
{
    RunnerChoice choice{saved, {}, false};
    const auto found = std::find_if(runners.cbegin(), runners.cend(), [&saved](const auto &runner) {
        return runner.id == saved.runner;
    });
    if (found != runners.cend()) choice.available = *found;
    else if (saved.runner.isEmpty() && saved.model.isEmpty() && !runners.isEmpty()) {
        choice.available = runners.first();
        choice.selection.runner = choice.available->id;
        const auto &models = choice.available->models;
        const auto preferred = std::find_if(models.cbegin(), models.cend(), [&suggestion](const auto &model) {
            return suggestion && model.startsWith(suggestion->ollamaTag);
        });
        if (!models.isEmpty()) choice.selection.model = preferred == models.cend() ? models.first() : *preferred;
    }
    if (choice.available && choice.available->id == QStringLiteral("ollama") && suggestion) {
        const auto &models = choice.available->models;
        choice.offerPull = !models.contains(suggestion->ollamaTag)
            && !models.contains(suggestion->ollamaTag + QStringLiteral(":latest"));
    }
    choice.showSuggestion = choice.available && choice.available->id == QStringLiteral("ollama")
        && (!suggestion || choice.offerPull);
    return choice;
}

HardwareProfile runsOnProfile(const HardwareSummary &hardware, const LocalRunsOn &runsOn)
{
    HardwareProfile profile = hardware.profile;
    const bool anyBackend = runsOn.backend == QStringLiteral("auto");
    if (anyBackend && runsOn.deviceId.isEmpty()) {
        return profile;
    }
    const auto card = std::find_if(hardware.gpus.cbegin(), hardware.gpus.cend(),
                                   [&](const LocalSpeechEngine::Device &gpu) {
                                       return gpu.id == runsOn.deviceId && (anyBackend || gpu.kind == runsOn.backend);
                                   });
    if (runsOn.backend == QStringLiteral("cpu") || card == hardware.gpus.cend()) {
        profile.accelerator = HardwareProfile::Accelerator::Cpu;
        profile.gpuMemoryBytes = 0;
        return profile;
    }
    // Apple Silicon's GPU shares system RAM, so its budget is already right.
    if (profile.accelerator == HardwareProfile::Accelerator::AppleSilicon) {
        return profile;
    }
    // An NPU works in system RAM too.
    if (card->type != LocalSpeechEngine::Device::Type::Gpu) {
        profile.accelerator = HardwareProfile::Accelerator::IntegratedGpu;
        profile.gpuMemoryBytes = 0;
    } else {
        profile.accelerator = HardwareProfile::Accelerator::DedicatedGpu;
        profile.gpuMemoryBytes = card->memoryTotalBytes;
    }
    return profile;
}

QList<LocalRunPlace> localRunPlaces(const QList<LocalGpu> &gpus, const AppSettings &settings)
{
    const QString cpu = QStringLiteral("cpu");
    QList<LocalRunPlace> places{{{cpu}, localBackendName(cpu)}};
    for (const LocalGpu &gpu : gpus) {
        places.append({{gpu.backend, gpu.deviceId},
                       gpu.backend == QStringLiteral("npu")
                           ? gpu.description
                           : QStringLiteral("%1 (%2)").arg(gpu.description, localBackendName(gpu.backend))});
    }
    for (const auto &chosen : {settings.speech.local.dictationRunsOn, settings.recording.firstRunsOn, settings.recording.secondRunsOn,
                               settings.recording.speakersRunsOn}) {
        if (chosen && std::ranges::find(places, *chosen, &LocalRunPlace::runsOn) == places.cend()) {
            places.append({*chosen, localBackendName(chosen->backend), false});
        }
    }
    return places;
}

QList<LocalAccelerationChoice> localAccelerationChoices(const QList<LocalGpu> &gpus, const LocalRunsOn &chosen)
{
    QList<LocalAccelerationChoice> choices;
    for (const LocalBackend &backend : localBackends) {
        const QString kind = QString::fromLatin1(backend.kind);
        const bool gpuBackend = kind != QStringLiteral("auto") && kind != QStringLiteral("cpu");
        const bool present =
            std::any_of(gpus.cbegin(), gpus.cend(), [&kind](const LocalGpu &gpu) { return gpu.backend == kind; });
        if (!gpuBackend || present) {
            choices.append({kind});
        }
    }
    if (std::none_of(choices.cbegin(), choices.cend(),
                     [&chosen](const LocalAccelerationChoice &choice) { return choice.backend == chosen.backend; })) {
        choices.append({chosen.backend, false});
    }
    return choices;
}

QList<LocalGpu> localGraphicsCardChoices(const QList<LocalGpu> &gpus, const LocalRunsOn &chosen)
{
    if (chosen.backend == QStringLiteral("cpu")) {
        return {};
    }
    // Automatic names no card of its own, except one saved before
    // acceleration could be chosen: then the card decides the backend.
    const bool automatic = chosen.backend == QStringLiteral("auto");
    if (automatic && chosen.deviceId.isEmpty()) {
        return {};
    }
    QList<LocalGpu> cards;
    const auto listed = [&cards](const QString &deviceId) {
        return std::any_of(cards.cbegin(), cards.cend(), [&deviceId](const LocalGpu &card) {
            return card.deviceId == deviceId;
        });
    };
    for (const LocalGpu &gpu : gpus) {
        const bool matches = automatic ? gpu.deviceId == chosen.deviceId : gpu.backend == chosen.backend;
        if (matches && !listed(gpu.deviceId)) {
            cards.append(gpu);
        }
    }
    if (!chosen.deviceId.isEmpty() && !listed(chosen.deviceId)) {
        cards.append({chosen.backend, chosen.deviceId, QString()});
    }
    return cards;
}

LocalRunsOn localRunsOnFor(const QList<LocalGpu> &gpus, const QString &backend)
{
    LocalRunsOn runsOn{backend, QString()};
    const QList<LocalGpu> cards = localGraphicsCardChoices(gpus, runsOn);
    runsOn.deviceId = cards.isEmpty() ? QString() : cards.first().deviceId;
    return runsOn;
}

LocalSetup::LocalSetup(SettingsStore &settings,
                       ProviderRegistry &providers,
                       LocalModelStore &models,
                       QObject *parent)
    : QObject(parent)
    , m_settings(settings)
    , m_providers(providers)
    , m_models(models)
{
    connect(&m_models, &LocalModelStore::downloadProgress, this,
            [this](const QString &modelId, qint64 received, qint64 total) {
                m_progress.insert(modelId, {received, total});
            });
    connect(&m_models, &LocalModelStore::downloadFinished, this, [this](const QString &modelId) {
        m_progress.remove(modelId);
        setDownloadPending(modelId, false);
        emit changed();
        // Only a speech model has a speed to test.
        if (findLocalModel(modelId)) {
            runSpeedTest(modelId);
        }
    });
    connect(&m_models, &LocalModelStore::downloadFailed, this,
            [this](const QString &modelId, const QString &message) {
                m_progress.remove(modelId);
                m_downloadErrors.insert(modelId, message);
                setDownloadPending(modelId, false);
                emit changed();
            });
    connect(&m_ollamaPull, &OllamaPull::progress, this,
            [this](qint64 completed, qint64 total, const QString &) {
                m_pull.completedBytes = completed;
                m_pull.totalBytes = total;
                emit pullProgress(completed, total);
            });
    connect(&m_ollamaPull, &OllamaPull::finished, this, [this] {
        m_pull.running = false;
        // The look for runners starts first, so no one reads the pull as
        // over while the runners still list Ollama's models from before it.
        detectRunners();
        m_settings.edit([this](AppSettings &settings) {
            settings.refinement.localRunner.runner = QStringLiteral("ollama");
            runnerModel(settings) = ollamaListedName(m_pull.tag);
            return true;
        });
    });
    connect(&m_ollamaPull, &OllamaPull::failed, this, [this](const QString &message) {
        m_pull.running = false;
        m_pull.error = message;
        emit changed();
    });
#ifdef SPEECHER_WITH_LOCAL_SPEECH
    if (auto *local = qobject_cast<LocalSpeechTranscriber *>(
            m_providers.speechProvider(providerKey(ProviderId::Local)))) {
        connect(local, &LocalSpeechTranscriber::speedTestFinished, this,
                [this](const QString &modelId, double seconds, const QString &error) {
                    m_speedTestModel.clear();
                    if (!m_speedTestQueue.isEmpty()) {
                        QTimer::singleShot(0, this, [this, next = m_speedTestQueue.takeFirst()] {
                            runSpeedTest(next);
                        });
                    }
                    if (error.isEmpty()) {
                        m_speedTestErrors.remove(modelId);
                        m_settings.edit([&](AppSettings &settings) {
                            settings.speech.local.speedTestSeconds.insert(
                                localSpeedTestKey(modelId, m_speedTestRunsOn), seconds);
                            return true;
                        });
                    } else {
                        m_speedTestErrors.insert(modelId, error);
                    }
                    emit changed();
                });
        connect(local, &LocalSpeechTranscriber::runsOnChanged, this, [this](const QString &description) {
            m_modelRunsOn = description;
            emit changed();
        });
    }
#endif
    // An endpoint someone is filling in is checked once they pause, without
    // pressing Test connection; one request per pause, not per keystroke.
    for (QTimer *delay : {&m_speechCheckDelay, &m_refinementCheckDelay}) {
        delay->setSingleShot(true);
        delay->setInterval(kEndpointCheckDelayMs);
    }
    connect(&m_speechCheckDelay, &QTimer::timeout, this,
            [this] { checkSpeechEndpoint(m_settings.dictationSnapshot().speech.server); });
    connect(&m_refinementCheckDelay, &QTimer::timeout, this, [this] {
        const AppSettings settings = m_settings.dictationSnapshot();
        checkRefinementEndpoint(resolvedRefinementEndpoint(settings.refinement, settings.accounts));
    });
    connect(&m_settings, &SettingsStore::snapshotApplied, this, [this](const AppSettings &previous) {
        const AppSettings current = m_settings.dictationSnapshot();
        // A new Runs on choice changes what fits and which speeds were
        // measured. The loaded model still runs on the old choice until the
        // next load says where the new one put it.
        if (current.speech.local.runsOn != previous.speech.local.runsOn) {
            m_modelRunsOn.clear();
            emit changed();
        }
        const auto reschedule = [](QTimer &delay, const auto &now, const auto &before) {
            if (now == before) return;
            if (now) delay.start();
            else delay.stop();
        };
        reschedule(m_speechCheckDelay, speechEndpointInUse(current), speechEndpointInUse(previous));
        reschedule(m_refinementCheckDelay, refinementEndpointInUse(current), refinementEndpointInUse(previous));
#ifdef SPEECHER_WITH_QUICK_CLEANUP
        if (usesQuickCleanup(current.refinement)
            && (current.refinement.enabled != previous.refinement.enabled
                || current.refinement.services.order != previous.refinement.services.order
                || quickCleanupProfiles(current.refinement) != quickCleanupProfiles(previous.refinement))) {
            downloadQuickCleanup();
        }
#endif
    });
    QTimer::singleShot(0, this, [this] {
        const auto pending = m_settings.raw().value(SettingsKeys::LocalPendingDownloads).toStringList();
        for (const auto &id : pending) {
            const auto *model = findDownload(id);
            if (model && !m_models.isDownloaded(*model, runsOn())) download(*model);
            else setDownloadPending(id, false);
        }
#ifdef SPEECHER_WITH_QUICK_CLEANUP
        if (usesQuickCleanup(m_settings.dictationSnapshot().refinement)) {
            downloadQuickCleanup();
        }
#endif
    });
}

LocalRunsOn LocalSetup::runsOn() const
{
    const AppSettings settings = m_settings.dictationSnapshot();
    const LocalRunsOn npu{QStringLiteral("npu")};
    const std::optional<LocalRunsOn> jobs[]{settings.speech.local.dictationRunsOn, settings.recording.firstRunsOn,
                                            settings.recording.secondRunsOn};
    return std::ranges::find(jobs, std::optional(npu)) == std::end(jobs) ? settings.speech.local.runsOn : npu;
}

LocalModelStore &LocalSetup::models() const
{
    return m_models;
}

void LocalSetup::probeHardware()
{
    if (m_hardwareKnown || m_hardwareProbing) {
        return;
    }
    m_hardwareProbing = true;
#ifdef SPEECHER_WITH_LOCAL_SPEECH
    runProviderProbe<HardwareSummary>(&m_providers, this, [] { return speecher::probeHardware(); },
                                      [this](const HardwareSummary &summary) {
                                          m_hardware = summary;
                                          m_hardwareProbing = false;
                                          m_hardwareKnown = true;
                                          initializeSpeechModel();
                                          emit changed();
                                      });
#else
    // Without the speech engine there is nothing to ask; the hardware stays
    // unknown rather than read as zero memory.
    m_hardwareProbing = false;
#endif
}

bool LocalSetup::hardwareKnown() const
{
    return m_hardwareKnown;
}

const HardwareSummary &LocalSetup::hardware() const
{
    return m_hardware;
}

const LocalModel &LocalSetup::suggestedModel(const AppSettings &settings) const
{
    return suggestedLocalModel(m_hardware.profile, settings.speech.language);
}

std::optional<ModelFit> LocalSetup::fit(const LocalModel &model, const LocalSpeechSettings &local) const
{
    if (!m_hardwareKnown) {
        return std::nullopt;
    }
    return modelFit(model, runsOnProfile(m_hardware, local.runsOn));
}

void LocalSetup::setDownloadPending(const QString &id, bool pending)
{
    auto ids = m_settings.raw().value(SettingsKeys::LocalPendingDownloads).toStringList();
    ids.removeAll(id);
    if (pending) ids.append(id);
    m_settings.raw().setValue(SettingsKeys::LocalPendingDownloads, ids);
    m_settings.raw().sync();
}

void LocalSetup::download(const LocalModel &model)
{
    if (m_models.isDownloaded(model, runsOn()) || m_models.isDownloading(model.id)) return;
    setDownloadPending(model.id, true);
    const LocalModel version = m_models.versionFor(model, runsOn());
    trackDownloadStart(version);
    m_models.download(version);
    emit changed();
}

void LocalSetup::trackDownloadStart(const LocalModel &model)
{
    m_downloadErrors.remove(model.id);
    m_progress.insert(model.id, {0, model.sizeBytes});
}

#ifdef SPEECHER_WITH_QUICK_CLEANUP
void LocalSetup::downloadQuickCleanup()
{
    if (qEnvironmentVariableIsSet("SPEECHER_TEST_NO_QUICK_CLEANUP_DOWNLOAD")) {
        return;
    }
    const LocalModel &model = quickCleanupModel();
    const QString folder = quickCleanupModelDirectory(m_models.directory());
    if (quickCleanupInstalled(folder) || m_models.isDownloading(model.id)) {
        return;
    }
    trackDownloadStart(model);
    m_models.download(model, [folder](const QString &archive) {
        return installQuickCleanup(archive, folder);
    });
    emit changed();
}

bool LocalSetup::removeQuickCleanup()
{
    if (quickCleanupDeleteBlock(m_settings.dictationSnapshot().refinement) != QuickCleanupDeleteBlock::None) {
        return false;
    }
    const LocalModel &model = quickCleanupModel();
    setDownloadPending(model.id, false);
    const bool removedArchive = m_models.remove(model);
    const QString folder = quickCleanupModelDirectory(m_models.directory());
    const QFileInfo entry(folder);
    const bool removedFolder = entry.isSymLink() || entry.isFile()
        ? QFile::remove(folder)
        : !entry.exists() || QDir(folder).removeRecursively();
    m_progress.remove(model.id);
    emit changed();
    return removedArchive && removedFolder;
}
#endif

QString LocalSetup::downloadError(const QString &modelId) const
{
    return m_downloadErrors.value(modelId);
}

void LocalSetup::cancelDownload(const QString &modelId)
{
    setDownloadPending(modelId, false);
    m_models.cancel(modelId);
    m_progress.remove(modelId);
    emit changed();
}

bool LocalSetup::removeModel(const LocalModel &model)
{
    setDownloadPending(model.id, false);
    const bool removed = m_models.remove(model);
    m_progress.remove(model.id);
    m_speedTestQueue.removeAll(model.id);
    // A model whose file could not be deleted is still there to dictate
    // with, so it keeps its speed results and stays chosen.
    if (m_models.isDownloaded(model, runsOn())) {
        emit changed();
        return false;
    }
    m_settings.edit([this, &model](AppSettings &settings) {
        LocalSpeechSettings &local = settings.speech.local;
        local.speedTestSeconds.removeIf([&model](const auto &result) {
            return result.key().startsWith(model.id + QLatin1Char('/'));
        });
        // Dictation moves to another downloaded model rather than a missing
        // file. With none left it stays, and dictating says to download one.
        if (localModelId(settings.speech) == model.id) {
            for (const LocalModel &other : localModelCatalog()) {
                if (m_models.isDownloaded(other, runsOn())) {
                    localModelId(settings.speech) = other.id;
                    break;
                }
            }
        }
        return true;
    });
    emit changed();
    return removed;
}

std::optional<std::pair<qint64, qint64>> LocalSetup::downloadProgress(const QString &modelId) const
{
    if (!m_models.isDownloading(modelId)) {
        return std::nullopt;
    }
    return m_progress.value(modelId);
}

void LocalSetup::runSpeedTest([[maybe_unused]] const QString &modelId)
{
#ifdef SPEECHER_WITH_LOCAL_SPEECH
    auto *local = qobject_cast<LocalSpeechTranscriber *>(m_providers.speechProvider(providerKey(ProviderId::Local)));
    if (!local || m_speedTestModel == modelId || m_speedTestQueue.contains(modelId)) {
        return;
    }
    // One test at a time, on the engine dictation uses; the rest wait their
    // turn. Every path of LocalSpeechTranscriber::runSpeedTest answers with
    // speedTestFinished, which starts the next.
    if (!m_speedTestModel.isEmpty()) {
        m_speedTestQueue.append(modelId);
        return;
    }
    m_speedTestModel = modelId;
    m_speedTestRunsOn = m_settings.dictationSnapshot().speech.local.runsOn;
    m_speedTestErrors.remove(modelId);
    emit changed();
    local->runSpeedTest(modelId, m_speedTestRunsOn);
#endif
}

bool LocalSetup::speedTestRunning(const QString &modelId) const
{
    return m_speedTestModel == modelId || m_speedTestQueue.contains(modelId);
}

const LocalModel &LocalSetup::speechModelChoice(const AppSettings &settings) const
{
    const auto *model = findLocalModel(localModelId(settings.speech));
    return settings.speech.local.modelChosen && model ? *model : suggestedModel(settings);
}

void LocalSetup::initializeSpeechModel()
{
    const AppSettings settings = m_settings.dictationSnapshot();
    if (!m_hardwareKnown || settings.speech.local.modelChosen) return;
    // The general settings setter treats a changed model as a user choice.
    // A hardware default must remain replaceable until the person chooses.
    const QString suggested = suggestedModel(settings).id;
    m_settings.edit([&suggested](AppSettings &draft) {
        localModelId(draft.speech) = suggested;
        return true;
    });
    m_settings.raw().setValue(SettingsKeys::LocalModelChosen, false);
}

RunnerChoice LocalSetup::runnerChoice(const AppSettings &settings) const
{
    return resolveRunnerChoice({settings.refinement.localRunner.runner,
                                settings.refinement.services.choice(providerKey(ProviderId::Local)).model},
                               m_runners, suggestedCleanupModel());
}

void LocalSetup::initializeRunner()
{
    const AppSettings settings = m_settings.dictationSnapshot();
    const auto choice = runnerChoice(settings);
    if (!settings.refinement.localRunner.runner.isEmpty()
        || !settings.refinement.services.choice(providerKey(ProviderId::Local)).model.isEmpty() || !choice.available) {
        return;
    }
    m_settings.edit([&choice](AppSettings &settings) {
        settings.refinement.localRunner.runner = choice.selection.runner;
        runnerModel(settings) = choice.selection.model;
        return true;
    });
}

LocalSetup::ModelState LocalSetup::modelState(const LocalModel &model, std::optional<SpeechSettings> draft) const
{
    const SpeechSettings speech = draft ? *draft : m_settings.dictationSnapshot().speech;
    ModelState state;
    state.inUse = !m_models.isDownloading(model.id) && m_models.isDownloaded(model, runsOn())
        && parseProviderId(speech.services.main()) == ProviderId::Local && localModelId(speech) == model.id;
    state.problem = m_downloadErrors.value(model.id, m_speedTestErrors.value(model.id));
    return state;
}

void LocalSetup::detectRunners()
{
    if (m_detectingRunners) {
        return;
    }
    m_detectingRunners = true;
    emit changed();
    runProviderProbe<QList<DetectedRunner>>(&m_providers, this, [] { return detectLocalRunners(); },
                                            [this](const QList<DetectedRunner> &runners) {
                                                m_runners = runners;
                                                m_detectingRunners = false;
                                                m_runnersChecked = true;
                                                initializeRunner();
                                                emit changed();
                                            });
}

bool LocalSetup::detectingRunners() const
{
    return m_detectingRunners;
}

QList<DetectedRunner> LocalSetup::runners() const
{
    return m_runners;
}

std::optional<CleanupModel> LocalSetup::suggestedCleanupModel() const
{
    return speecher::suggestedCleanupModel(cleanupHardwareFor(m_hardware.profile));
}

void LocalSetup::pullCleanupModel(const QString &ollamaTag)
{
    m_pull = {ollamaTag, 0, 0, true, {}};
    m_ollamaPull.start(ollamaTag);
    emit changed();
}

void LocalSetup::cancelPull()
{
    if (!m_pull.running) {
        return;
    }
    // The pull's reply goes quietly, so nothing else reports the end.
    m_ollamaPull.cancel();
    m_pull.running = false;
    emit changed();
}

LocalSetup::Pull LocalSetup::pull() const
{
    return m_pull;
}

void LocalSetup::checkSpeechEndpoint(const ServerSettings &endpoint)
{
    m_speechCheckDelay.stop();
    const auto generation = ++m_speechEndpoint.generation;
    m_checkedSpeech = endpoint;
    m_speechEndpoint.result = {};
    m_speechEndpoint.checking = true;
    emit changed();
    runProviderProbe<EndpointCheck>(&m_providers, this,
                                    [endpoint] { return speecher::checkSpeechEndpoint(endpoint); },
                                    [this, generation](const EndpointCheck &check) {
                                        if (generation != m_speechEndpoint.generation) return;
                                        m_speechEndpoint.checking = false;
                                        m_speechEndpoint.result = check;
                                        // Only for the server that is saved, not one still being typed.
                                        const SpeechSettings saved = m_settings.dictationSnapshot().speech;
                                        const QString endpoint = providerKey(ProviderId::Endpoint);
                                        if (saved.services.choice(endpoint).model.isEmpty() && !check.models.isEmpty()
                                            && saved.server == m_checkedSpeech) {
                                            m_settings.edit([&check, &endpoint](AppSettings &settings) {
                                                settings.speech.services.choice(endpoint).model = check.models.first();
                                                return true;
                                            });
                                        }
                                        emit changed();
                                    });
}

void LocalSetup::checkRefinementEndpoint(const RefinementEndpoint &endpoint)
{
    m_refinementCheckDelay.stop();
    const auto generation = ++m_refinementEndpoint.generation;
    m_checkedRefinement = connection(endpoint);
    m_refinementEndpoint.result = {};
    m_refinementEndpoint.checking = true;
    emit changed();
    runProviderProbe<EndpointCheck>(&m_providers, this,
                                    [endpoint] { return speecher::checkRefinementEndpoint(endpoint); },
                                    [this, generation](const EndpointCheck &check) {
                                        if (generation != m_refinementEndpoint.generation) return;
                                        m_refinementEndpoint.checking = false;
                                        m_refinementEndpoint.result = check;
                                        const AppSettings saved = m_settings.dictationSnapshot();
                                        const RefinementEndpoint endpoint =
                                            resolvedRefinementEndpoint(saved.refinement, saved.accounts);
                                        if (endpoint.model.isEmpty() && !check.models.isEmpty()
                                            && connection(endpoint) == m_checkedRefinement) {
                                            m_settings.edit([&check](AppSettings &settings) {
                                                editRefinementEndpoint(settings, {.model = check.models.first()});
                                                return true;
                                            });
                                        }
                                        emit changed();
                                    });
}

void LocalSetup::checkCloudService(const QString &id, const SpeechSettings &speech)
{
    const CloudSpeechService *service = findCloudSpeechService(id);
    if (!service) {
        return;
    }
    CloudCheckState &check = m_cloudChecks[id];
    const auto generation = ++check.state.generation;
    check.address = cloudServiceAddress(*service, speech);
    check.key = cloudServiceKey(speech, id);
    check.state.result = {};
    check.state.checking = true;
    emit changed();
    runProviderProbe<EndpointCheck>(
        &m_providers, this,
        [service, address = check.address, key = check.key] {
            return speecher::checkCloudSpeechService(*service, address, key);
        },
        [this, id, generation](const EndpointCheck &result) {
            CloudCheckState &check = m_cloudChecks[id];
            if (generation != check.state.generation) return;
            check.state.checking = false;
            check.state.result = result;
            emit changed();
        });
}

QString LocalSetup::endpointStatus(const EndpointState &state)
{
    return state.checking ? QStringLiteral("Checking…") : state.result.message;
}

void LocalSetup::setProviderAvailability(const ProviderAvailability &availability)
{
    m_availability = &availability;
    connect(&availability, &ProviderAvailability::changed, this, &LocalSetup::changed);
}

LiveFacts LocalSetup::liveFacts() const
{
    return liveFacts(m_settings.dictationSnapshot());
}

LiveFacts LocalSetup::liveFacts(const AppSettings &draft) const
{
    LiveFacts facts;
    if (m_checkedSpeech == draft.speech.server) {
        facts.speechEndpointStatus = endpointStatus(m_speechEndpoint);
        facts.speechEndpointModels = m_speechEndpoint.result.models;
        facts.speechEndpointChecking = m_speechEndpoint.checking;
        facts.speechEndpointOk = m_speechEndpoint.result.ok;
    }
    if (m_checkedRefinement == connection(resolvedRefinementEndpoint(draft.refinement, draft.accounts))) {
        facts.refinementEndpointStatus = endpointStatus(m_refinementEndpoint);
        facts.refinementEndpointModels = m_refinementEndpoint.result.models;
        facts.refinementEndpointChecking = m_refinementEndpoint.checking;
        facts.refinementEndpointOk = m_refinementEndpoint.result.ok;
    }
    for (auto it = m_cloudChecks.cbegin(); it != m_cloudChecks.cend(); ++it) {
        const CloudSpeechService *service = findCloudSpeechService(it.key());
        if (it->address == cloudServiceAddress(*service, draft.speech)
            && it->key == cloudServiceKey(draft.speech, it.key())) {
            facts.cloudChecks.insert(it.key(), {it->state.checking ? QString() : it->state.result.message,
                                                it->state.checking, it->state.result.ok,
                                                it->state.result.failure, it->state.result.httpStatus,
                                                it->state.result.models});
        }
    }
    for (const DetectedRunner &runner : m_runners) {
        facts.runners.append({runner.id,
                              runner.version.isEmpty()
                                  ? runner.name
                                  : QStringLiteral("%1 %2").arg(runner.name, runner.version)});
        facts.runnerModels.insert(runner.id, runner.models);
    }
    facts.detectingRunners = m_detectingRunners;
    facts.runnersChecked = m_runnersChecked;
    if (m_availability) {
        m_availability->addTo(facts);
    }
    qint64 used = 0;
    const auto addDownloaded = [&](const LocalModel &model) {
        if (m_models.isDownloaded(model, runsOn())) {
            used += m_models.downloadedBytes(model);
            facts.downloadedModels.append(model.id);
        }
    };
    for (const LocalModel *model : speakerModels()) {
        addDownloaded(*model);
    }
    std::ranges::for_each(localModelCatalog(), addDownloaded);
#ifdef SPEECHER_WITH_QUICK_CLEANUP
    facts.quickCleanupInstalled = quickCleanupInstalled(quickCleanupModelDirectory(m_models.directory()));
    facts.quickCleanupDownloadError = downloadError(quickCleanupModel().id);
#endif
    facts.modelFolder = QStringLiteral("%1 · %2 used")
                            .arg(QDir::toNativeSeparators(m_models.directory()), downloadSizeText(used));
    for (const LocalSpeechEngine::Device &gpu : m_hardware.gpus) {
        facts.localGpus.append({gpu.kind, gpu.id, gpu.description});
    }
    facts.localModelRunsOn = m_modelRunsOn;
    return facts;
}

} // namespace speecher
