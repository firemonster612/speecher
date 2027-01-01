#include "frontend/quick/host/QuickModels.h"

#include "app/Accounts.h"
#include "app/ApplicationController.h"
#include "app/LocalSetup.h"
#include "app/ProviderAvailability.h"
#include "core/CloudSpeechServices.h"
#include "core/EndpointSettings.h"
#include "core/ProviderRatings.h"
#include "core/ProviderTable.h"
#include "core/QuickCleanupUse.h"
#include "core/SettingsStore.h"
#include "core/settings/SpokenLanguages.h"
#include "frontend/quick/host/QmlValues.h"
#include "frontend/quick/host/QuickSettings.h"
#include "providers/AntigravityApi.h"
#include "providers/LocalModelStore.h"
#include "providers/ProviderRegistry.h"
#include "providers/TranscriptRefinementPrompt.h"
#ifdef SPEECHER_WITH_QUICK_CLEANUP
#include "providers/QuickCleanupEngine.h"
#endif

#include <QDebug>
#include <QDesktopServices>
#include <QDir>
#include <QHash>
#include <QUrl>

#include <algorithm>

namespace speecher {

namespace {

// The runners LocalSetup looks for, in the order it looks.
const QStringList kRunnerIds{QStringLiteral("ollama"), QStringLiteral("lmstudio"), QStringLiteral("llama-server")};

constexpr IdPair<FallbackProblem> problemIds[]{
    {FallbackProblem::Offline, "offline"},
    {FallbackProblem::SignedOut, "signedOut"},
    {FallbackProblem::NoModel, "noModel"},
    {FallbackProblem::NotDownloaded, "notDownloaded"},
    {FallbackProblem::NoRunner, "noRunner"},
    {FallbackProblem::NoServer, "noServer"},
    {FallbackProblem::NoKey, "noKey"},
    {FallbackProblem::CheckFailed, "checkFailed"},
    {FallbackProblem::SpokenLanguage, "language"},
};

// A provider as the choice lists show it, judged as `speecher providers`
// judges it: unknown while what decides it, such as a sign-in, is unseen.
QVariantMap providerEntry(const ProviderReport &report)
{
    const QString problem = idOf(problemIds, report.problemKind);
    return {
        {QStringLiteral("id"), report.id},
        {QStringLiteral("label"), report.label},
        {QStringLiteral("signsIn"), report.signsIn},
        {QStringLiteral("state"), !problem.isEmpty() ? problem
                                  : report.usable.value_or(false) ? QStringLiteral("ready")
                                                                  : QStringLiteral("unknown")},
        {QStringLiteral("problem"), problem.isEmpty() ? QString() : report.problem},
    };
}

QString measureName(RatingMeasure measure)
{
    switch (measure) {
    case RatingMeasure::Accuracy:
        return QStringLiteral("accuracy");
    case RatingMeasure::Quality:
        return QStringLiteral("quality");
    case RatingMeasure::Speed:
        break;
    }
    return QStringLiteral("speed");
}

QVariantList barList(const QList<Rating> &bars)
{
    QVariantList list;
    for (const Rating &bar : bars) {
        list.append(QVariantMap{{QStringLiteral("measure"), measureName(bar.measure)},
                                {QStringLiteral("value"), optionalNumber(bar.value)}});
    }
    return list;
}

QVariantMap ratings(ProviderRole role, const QStringList &ids, const HardwareProfile &hardware,
                    const AppSettings &settings)
{
    QVariantMap byId;
    for (const QString &id : ids) {
        if (const std::optional<ProviderRating> rating = providerRating(role, id, hardware, settings)) {
            byId.insert(id, QVariantMap{{QStringLiteral("bars"), barList(rating->bars)},
                                        {QStringLiteral("ratedModel"), rating->ratedModel}});
        }
    }
    return byId;
}

constexpr IdPair<ModelRating> ratingIds[]{
    {ModelRating::Recommended, "recommended"},
    {ModelRating::Good, "good"},
    {ModelRating::Situational, "situational"},
    {ModelRating::NotRecommended, "notRecommended"},
};

QString fitName(std::optional<ModelFit> fit)
{
    if (!fit) {
        return {};
    }
    switch (*fit) {
    case ModelFit::Fits:
        return QStringLiteral("fits");
    case ModelFit::Tight:
        return QStringLiteral("tight");
    case ModelFit::TooLarge:
        break;
    }
    return QStringLiteral("tooLarge");
}

QVariantMap catalogEntry(const LocalModel &model, const LocalSetup &local, const AppSettings &settings)
{
    const HardwareProfile &hardware = local.hardware().profile;
    const std::optional<SpeedEstimate> estimate =
        local.hardwareKnown() ? estimatedSpeed(model, hardware) : std::nullopt;
    return {
        {QStringLiteral("id"), model.id},
        {QStringLiteral("name"), model.name},
        {QStringLiteral("rating"), idOf(ratingIds, model.rating)},
        {QStringLiteral("bestFor"), model.bestFor},
        {QStringLiteral("sizeBytes"), double(model.sizeBytes)},
        {QStringLiteral("fit"), fitName(local.fit(model, settings.speech.local))},
        {QStringLiteral("werClear"), model.librispeechCleanWer},
        {QStringLiteral("werEveryday"), model.fleursEnglishWer},
        {QStringLiteral("streams"), model.streams},
        {QStringLiteral("languages"), model.languages},
        {QStringLiteral("detectsLanguage"), model.detectsLanguage},
        {QStringLiteral("licence"), model.licence},
        {QStringLiteral("fileName"), model.fileName},
        {QStringLiteral("estimatedSeconds"),
         optionalNumber(estimate ? std::optional(estimate->secondsFor10sSpeech) : std::nullopt)},
        {QStringLiteral("measuredSeconds"), optionalNumber(measuredSpeedTestSeconds(settings.speech.local, model.id))},
        {QStringLiteral("bars"), barList(localModelRating(model, hardware, settings.speech.local))},
        {QStringLiteral("pros"), model.pros},
        {QStringLiteral("cons"), model.cons},
        {QStringLiteral("problem"), local.modelState(model, settings.speech).problem},
    };
}

QVariantMap endpointEntry(const QString &status, bool checking, bool ok, const QStringList &models)
{
    return {
        {QStringLiteral("checked"), !status.isEmpty()},
        {QStringLiteral("checking"), checking},
        {QStringLiteral("ok"), ok && !checking},
        {QStringLiteral("noModelList"), ok && !checking && models.isEmpty()},
        {QStringLiteral("status"), checking ? QString() : status},
        {QStringLiteral("models"), models},
    };
}

constexpr IdPair<CloudCheckFailure> cloudCheckFailureIds[]{
    {CloudCheckFailure::Unreachable, "unreachable"},
    {CloudCheckFailure::KeyRefused, "keyRefused"},
    {CloudCheckFailure::ServiceError, "serviceError"},
};

// A cloud speech service as Models.cloudServices lists it; report is its
// readiness, rating its bars, if any.
QVariantMap cloudServiceEntry(const CloudSpeechService &service, const AppSettings &settings, const LiveFacts &facts,
                              const ProviderReport &report, const QVariant &bars)
{
    const CloudCheckFacts check = facts.cloudChecks.value(service.id);
    // The models its check listed, by id, else the row's.
    QList<CloudModel> offered;
    for (const QString &id : check.models) {
        offered.append({id, id});
    }
    if (offered.isEmpty()) {
        offered = service.models;
    }
    QVariantList models;
    for (const CloudModel &model : offered) {
        models.append(QVariantMap{{QStringLiteral("id"), model.id},
                                  {QStringLiteral("label"), model.label},
                                  {QStringLiteral("default"), model.id == service.defaultModel()}});
    }
    const QVariantMap entry = providerEntry(report);
    return {
        {QStringLiteral("id"), service.id},
        {QStringLiteral("label"), service.label},
        {QStringLiteral("mark"), service.markName()},
        {QStringLiteral("searchWords"), service.searchWords},
        {QStringLiteral("added"), cloudServiceAdded(settings.speech, service.id)},
        {QStringLiteral("keySaved"), !cloudServiceKey(settings.speech, service.id).isEmpty()},
        {QStringLiteral("state"), entry.value(QStringLiteral("state"))},
        {QStringLiteral("problem"), entry.value(QStringLiteral("problem"))},
        {QStringLiteral("models"), models},
        {QStringLiteral("model"), cloudServiceModel(service, settings.speech)},
        {QStringLiteral("languages"), service.languages},
        {QStringLiteral("detects"), service.detectsLanguage},
        {QStringLiteral("bars"), bars},
        {QStringLiteral("keyUrl"), service.keyUrl},
        {QStringLiteral("needsAddress"), service.needsAddress()},
        {QStringLiteral("addressExample"), service.addressExample},
        {QStringLiteral("address"), settings.speech.cloudAddresses.value(service.id)},
        {QStringLiteral("takesVocabulary"), service.vocabulary != CloudVocabulary::None},
        {QStringLiteral("checkSendsAudio"), service.checkPath.isEmpty()},
        {QStringLiteral("check"), QVariantMap{
             {QStringLiteral("checked"), check.checking || !check.status.isEmpty()},
             {QStringLiteral("checking"), check.checking},
             {QStringLiteral("ok"), check.ok && !check.checking},
             {QStringLiteral("status"), check.status},
             {QStringLiteral("failure"), idOf(cloudCheckFailureIds, check.failure)},
             {QStringLiteral("httpStatus"), check.httpStatus},
         }},
    };
}

QVariantMap computerEntry(const LocalSetup &local)
{
    if (!local.hardwareKnown()) {
        return {};
    }
    const HardwareSummary &hardware = local.hardware();
    const auto gpu = hardware.gpus.isEmpty() ? std::optional<LocalSpeechEngine::Device>()
                                             : std::optional(hardware.gpus.first());
    return {
        {QStringLiteral("chip"), hardware.profile.chipName},
        {QStringLiteral("threads"), hardware.cpuThreads},
        {QStringLiteral("memoryBytes"), double(hardware.profile.systemRamBytes)},
        // Only a dedicated card has memory of its own.
        {QStringLiteral("gpuMemoryBytes"),
         hardware.profile.accelerator == HardwareProfile::Accelerator::DedicatedGpu
             ? double(hardware.profile.gpuMemoryBytes) : 0.0},
        {QStringLiteral("gpu"), gpu ? gpu->description : QString()},
        {QStringLiteral("gpuBackend"), gpu ? localBackendName(gpu->kind) : QString()},
    };
}

QVariantMap quickCleanupEntry([[maybe_unused]] const LocalSetup &local, [[maybe_unused]] const LiveFacts &facts,
                               [[maybe_unused]] const RefinementSettings &refinement)
{
#ifdef SPEECHER_WITH_QUICK_CLEANUP
    const LocalModel &model = quickCleanupModel();
    QString deleteBlock;
    switch (quickCleanupDeleteBlock(refinement)) {
    case QuickCleanupDeleteBlock::None: break;
    case QuickCleanupDeleteBlock::FirstInOrder: deleteBlock = QStringLiteral("firstInOrder"); break;
    case QuickCleanupDeleteBlock::FirstInProfile: deleteBlock = QStringLiteral("firstInProfile"); break;
    }
    return {
        {QStringLiteral("id"), model.id},
        {QStringLiteral("sizeBytes"), double(model.sizeBytes)},
        {QStringLiteral("downloaded"), facts.quickCleanupInstalled},
        {QStringLiteral("problem"), local.downloadError(quickCleanupModel().id)},
        {QStringLiteral("deleteBlock"), deleteBlock},
    };
#else
    return {};
#endif
}

// The Local Models' downloads, the speaker model's and Quick cleanup's, each a
// model to fetch.
QList<const LocalModel *> downloadableModels()
{
    QList<const LocalModel *> models;
    for (const LocalModel &model : localModelCatalog()) {
        models.append(&model);
    }
    models += speakerModels();
#ifdef SPEECHER_WITH_QUICK_CLEANUP
    models.append(&quickCleanupModel());
#endif
    return models;
}

QVariantList namedModels(const QList<RefinementModel> &named)
{
    QVariantList models;
    for (const RefinementModel &model : named) {
        models.append(QVariantMap{{QStringLiteral("id"), model.id}, {QStringLiteral("label"), model.name}});
    }
    return models;
}

QVariantList namedModels(const QString &providerId)
{
    return namedModels(refinementServiceModels(providerId));
}

QList<RefinementModel> recordingModels(const Accounts &accounts)
{
    QList<RefinementModel> models = accounts.geminiModels();
    models.removeIf([](const RefinementModel &model) { return !model.audio; });
    return models;
}

} // namespace

QuickModels::QuickModels(ApplicationController *controller, QuickSettings *settings, QObject *parent)
    : QObject(parent)
    , m_controller(controller)
    , m_settings(settings)
{
    LocalSetup *local = controller->localSetup();
    connect(local, &LocalSetup::changed, this, &QuickModels::refresh);
    connect(local, &LocalSetup::changed, this, &QuickModels::refreshDownloads);
    connect(local, &LocalSetup::changed, this, &QuickModels::pullChanged);
    connect(local, &LocalSetup::pullProgress, this, &QuickModels::pullChanged);
    connect(controller->settings(), &SettingsStore::snapshotApplied, this, &QuickModels::refresh);
    // A cloud key saved or cleared changes which services are added.
    connect(controller->accounts(), &Accounts::secretsChanged, this, &QuickModels::refresh);
    connect(controller->accounts(), &Accounts::signInsChanged, this, &QuickModels::refresh);
    connect(controller->accounts(), &Accounts::geminiModelsChanged, this, &QuickModels::refresh);
    connect(controller->accounts(), &Accounts::geminiModelsChanged, this, &QuickModels::geminiModelsChanged);
    // A draft edit changes the shown settings without a save.
    connect(settings, &QuickSettings::valuesChanged, this, &QuickModels::refresh);
    // LocalSetup records the bytes from this signal, so it reads them after.
    connect(controller->localModelStore(), &LocalModelStore::downloadProgress, this, &QuickModels::refreshDownloads,
            Qt::QueuedConnection);
    refresh();
    refreshDownloads();
}

void QuickModels::refresh()
{
    const LocalSetup &local = *m_controller->localSetup();
    const ProviderRegistry &registry = *m_controller->providerRegistry();
    const ProviderAvailability &availability = *m_controller->providerAvailability();
    const AppSettings settings = m_settings->shown();
    const LiveFacts facts = local.liveFacts(settings);
    const HardwareProfile &hardware = local.hardware().profile;
    const QStringList speechIds = registry.offeredSpeechProviders(settings.speech);
    const QStringList refinementIds = providerIds(registry.refinementProviders());

    QHash<QString, bool> readsScreenshots;
    for (const ProviderDescriptor &provider : registry.refinementProviders()) {
        readsScreenshots.insert(provider.id, provider.supportsScreenshotContext);
    }
    QVariantList speechServices;
    QVariantList refinementProviders;
    for (const ProviderReport &report :
         providerReports(settings, facts, speechIds, refinementIds, registry.labels())) {
        QVariantMap entry = providerEntry(report);
        if (report.id == providerKey(ProviderId::Gemini)) {
            // A profile can inherit the last model even outside the order.
            const Accounts &accounts = *m_controller->accounts();
            const bool speech = report.role == ProviderRole::Speech;
            const QString saved = speech ? settings.speech.services.choice(report.id).model
                                         : geminiModel(settings.refinement.services);
            entry.insert(QStringLiteral("model"), saved);
            entry.insert(QStringLiteral("runs"), accounts.geminiRunsOnlyListed()
                             ? AntigravityApi::offeredModel(saved, speech ? recordingModels(accounts) : accounts.geminiModels())
                             : saved);
            entry.insert(QStringLiteral("signInChecking"), accounts.checking(SignInService::Gemini));
        } else if (report.role == ProviderRole::Speech) {
            entry.insert(QStringLiteral("signInChecking"), availability.checkingSignIn(report.id));
            entry.insert(QStringLiteral("signInCheckFailure"), availability.signInCheckFailure(report.id));
        }
        if (report.role == ProviderRole::Speech) {
            const SpeechSettings speech = chainSpeechSettings(settings.speech, report.id);
            QStringList languages = spokenLanguages(speech);
            const bool detects = languages.removeAll(QLatin1String(kAutomaticSpokenLanguage)) > 0
                || report.id == providerKey(ProviderId::Gemini);
            entry.insert(QStringLiteral("languages"), languages);
            entry.insert(QStringLiteral("detects"), detects);
            entry.insert(QStringLiteral("spokenLanguage"), speech.language);
            speechServices.append(entry);
            continue;
        }
        entry.insert(QStringLiteral("readsScreenshots"), readsScreenshots.value(report.id));
        refinementProviders.append(entry);
    }

    QStringList cloudIds;
    for (const CloudSpeechService &service : cloudSpeechServices()) {
        cloudIds.append(service.id);
    }
    const QList<ProviderReport> cloudReports =
        providerReports(settings, facts, cloudIds, {}, registry.labels());
    // The catalog rates each service by its default model; another model
    // chosen for it, such as Astra, has its own row.
    AppSettings defaultModels = settings;
    for (const QString &id : cloudIds) {
        defaultModels.speech.services.choice(id).model.clear();
    }
    const QVariantMap cloudRatings = ratings(ProviderRole::Speech, cloudIds, hardware, defaultModels);
    QVariantList cloudServices;
    for (const ProviderReport &report : cloudReports) {
        cloudServices.append(cloudServiceEntry(*findCloudSpeechService(report.id), settings, facts, report,
                                               cloudRatings.value(report.id).toMap().value(QStringLiteral("bars"),
                                                                                         QVariantList())));
    }

    QVariantList runPlaces;
    for (const LocalRunPlace &place : localRunPlaces(facts.localGpus, settings)) {
        runPlaces.append(QVariantMap{{QStringLiteral("id"), localRunsOnId(place.runsOn)},
                                     {QStringLiteral("label"), place.label},
                                     {QStringLiteral("available"), place.available}});
    }
    QVariantList accelerationOptions;
    for (const LocalAccelerationChoice &choice : localAccelerationChoices(facts.localGpus, settings.speech.local.runsOn)) {
        accelerationOptions.append(QVariantMap{{QStringLiteral("id"), choice.backend},
                                               {QStringLiteral("label"), localBackendName(choice.backend)},
                                               {QStringLiteral("available"), choice.available}});
    }
    QVariantList graphicsCards;
    for (const LocalGpu &card : localGraphicsCardChoices(facts.localGpus, settings.speech.local.runsOn)) {
        graphicsCards.append(
            QVariantMap{{QStringLiteral("id"), card.deviceId}, {QStringLiteral("label"), card.description}});
    }

    QVariantList catalog;
    QString inUse;
    QStringList speedTests;
    double folderBytes = 0;
    for (const LocalModel *model : speecher::speakerModels()) {
        folderBytes += double(local.models().downloadedBytes(*model));
    }
    for (const LocalModel &model : localModelCatalog()) {
        catalog.append(catalogEntry(model, local, settings));
        if (local.modelState(model, settings.speech).inUse) {
            inUse = model.id;
        }
        if (local.speedTestRunning(model.id)) {
            speedTests.append(model.id);
        }
        folderBytes += double(local.models().downloadedBytes(model));
    }

    QVariantList runners;
    for (const QString &id : kRunnerIds) {
        const auto found = std::find_if(facts.runners.cbegin(), facts.runners.cend(),
                                        [&id](const FoundRunner &runner) { return runner.id == id; });
        const bool running = found != facts.runners.cend();
        runners.append(QVariantMap{{QStringLiteral("id"), id},
                                   {QStringLiteral("label"), running ? found->label : localRunnerName(id)},
                                   {QStringLiteral("running"), running},
                                   {QStringLiteral("models"), facts.runnerModels.value(id)}});
    }
    const std::optional<CleanupModel> cleanup = local.hardwareKnown() ? local.suggestedCleanupModel() : std::nullopt;
    const QVariantMap cleanupSuggestion =
        cleanup ? QVariantMap{{QStringLiteral("tag"), cleanup->ollamaTag},
                              {QStringLiteral("name"), cleanup->name},
                              {QStringLiteral("sizeBytes"), double(cleanup->sizeBytes)}}
                : QVariantMap();

    bool dirty = false;
    const auto assign = [&dirty](auto &member, const auto &value) { dirty |= assignIfChanged(member, value); };
    assign(m_speechServices, speechServices);
    assign(m_refinementProviders, refinementProviders);
    assign(m_cloudServices, cloudServices);
    assign(m_speechRatings, ratings(ProviderRole::Speech, speechIds, hardware, settings));
    assign(m_refinementRatings, ratings(ProviderRole::Refinement, refinementIds, hardware, settings));
    assign(m_spokenLanguageProblem,
           speecher::spokenLanguageProblem(settings.speech, registry.speechProviderLabel(settings.speech.services.main())));
    assign(m_hardwareKnown, local.hardwareKnown());
    assign(m_computer, computerEntry(local));
    assign(m_runPlaces, runPlaces);
    assign(m_accelerationOptions, accelerationOptions);
    assign(m_graphicsCards, graphicsCards);
    assign(m_runningOn, facts.localModelRunsOn);
    assign(m_modelFolder, QDir::toNativeSeparators(m_controller->localModelStore()->directory()));
    assign(m_modelFolderBytes, folderBytes);
    assign(m_catalog, catalog);
    assign(m_downloaded, facts.downloadedModels);
    assign(m_quickCleanup, quickCleanupEntry(local, facts, settings.refinement));
    assign(m_speedTests, speedTests);
    assign(m_localModelChoice, local.speechModelChoice(settings).id);
    assign(m_suggestedModel, local.hardwareKnown() ? local.suggestedModel(settings).id : QString());
    assign(m_inUse, inUse);
    assign(m_speechEndpoint, endpointEntry(facts.speechEndpointStatus, facts.speechEndpointChecking,
                                           facts.speechEndpointOk, facts.speechEndpointModels));
    assign(m_refinementEndpoint, endpointEntry(facts.refinementEndpointStatus, facts.refinementEndpointChecking,
                                               facts.refinementEndpointOk, facts.refinementEndpointModels));
    assign(m_runners, runners);
    assign(m_detectingRunners, facts.detectingRunners);
    assign(m_runnersChecked, facts.runnersChecked);
    assign(m_cleanupSuggestion, cleanupSuggestion);
    assign(m_offerPull, local.runnerChoice(settings).offerPull);
    if (dirty) {
        emit changed();
    }
}

void QuickModels::refreshDownloads()
{
    const LocalSetup &local = *m_controller->localSetup();
    QVariantMap downloads;
    for (const LocalModel *model : downloadableModels()) {
        if (const auto progress = local.downloadProgress(model->id)) {
            const auto [received, total] = *progress;
            downloads.insert(model->id, total > 0 ? double(received) / double(total) : 0.0);
        }
    }
    if (downloads != m_downloads) {
        m_downloads = downloads;
        emit downloadsChanged();
    }
}

QVariantList QuickModels::speakerModels() const
{
    QVariantList models;
#ifdef SPEECHER_WITH_LOCAL_SPEECH
    for (const LocalModel *model : speecher::speakerModels()) {
        models.append(QVariantMap{{QStringLiteral("id"), model->id},
                                  {QStringLiteral("name"), model->name},
                                  {QStringLiteral("sizeBytes"), double(model->sizeBytes)},
                                  {QStringLiteral("problem"), m_controller->localSetup()->downloadError(model->id)}});
    }
#endif
    return models;
}

QVariantList QuickModels::geminiModels() const
{
    const QList<RefinementModel> &listed = m_controller->accounts()->geminiModels();
    if (m_controller->accounts()->geminiRunsOnlyListed()) return namedModels(listed);
    const QVariantList suggested = namedModels(providerKey(ProviderId::Gemini));
    if (listed.isEmpty()) return suggested;
    // The default runs the account's own version of it.
    return QVariantList{suggested.first()} + namedModels(listed);
}

// Those that take a recording, the default among them.
QVariantList QuickModels::geminiSpeechModels() const
{
    const QVariantList listed = namedModels(recordingModels(*m_controller->accounts()));
    if (m_controller->accounts()->geminiRunsOnlyListed()) return listed;
    return QVariantList{namedModels(providerKey(ProviderId::Gemini)).first()} + listed;
}

bool QuickModels::geminiTranscribes() const
{
    return !m_controller->accounts()->geminiRunsOnlyListed();
}

QVariantList QuickModels::openAiModels() const
{
    return namedModels(providerKey(ProviderId::OpenAi));
}

QVariantList QuickModels::anthropicModels() const
{
    return namedModels(providerKey(ProviderId::Anthropic));
}

QVariantMap QuickModels::pull() const
{
    const LocalSetup::Pull pull = m_controller->localSetup()->pull();
    return {
        {QStringLiteral("tag"), pull.tag},
        {QStringLiteral("completedBytes"), double(pull.completedBytes)},
        {QStringLiteral("totalBytes"), double(pull.totalBytes)},
        {QStringLiteral("running"), pull.running},
        {QStringLiteral("error"), pull.error},
    };
}

QString QuickModels::builtInSystemPrompt() const
{
    return builtInDictationSystemPrompt();
}

void QuickModels::checkComputer()
{
    m_controller->localSetup()->probeHardware();
}

void QuickModels::checkSignIns()
{
    m_controller->providerAvailability()->checkSpeechSignIns(*m_controller->providerRegistry(),
                                                             m_settings->shown());
}

QVariantMap QuickModels::service(const QString &id) const
{
    return {{QStringLiteral("id"), id},
            {QStringLiteral("label"), m_controller->providerRegistry()->speechProviderLabel(id)}};
}

bool QuickModels::supportsUltrafast(const QString &model) const
{
    return openAiModelSupportsUltrafast(model);
}

bool QuickModels::isAstraModel(const QString &model) const
{
    return speecher::isAstraModel(model);
}

void QuickModels::download(const QString &id)
{
#ifdef SPEECHER_WITH_QUICK_CLEANUP
    if (id == quickCleanupModel().id) {
        m_controller->localSetup()->downloadQuickCleanup();
        return;
    }
#endif
    if (const LocalModel *model = findDownload(id)) {
        m_controller->localSetup()->download(*model);
    }
}

void QuickModels::cancel(const QString &id)
{
    m_controller->localSetup()->cancelDownload(id);
}

bool QuickModels::remove(const QString &id)
{
    LocalSetup &local = *m_controller->localSetup();
#ifdef SPEECHER_WITH_QUICK_CLEANUP
    if (id == quickCleanupModel().id) {
        const bool removed = local.removeQuickCleanup();
        if (!removed) {
            qWarning().noquote() << "Models.remove: a file of Quick cleanup stayed in" << m_modelFolder;
        }
        return removed;
    }
#endif
    const LocalModel *model = findDownload(id);
    if (!model) {
        return false;
    }
    const bool removed = local.removeModel(*model);
    if (!removed) {
        qWarning().noquote() << "Models.remove: a file of" << id << "stayed in" << m_modelFolder;
    }
    return removed;
}

void QuickModels::testSpeed(const QString &id)
{
    m_controller->localSetup()->runSpeedTest(id);
}

void QuickModels::openModelFolder()
{
    const QString folder = m_controller->localModelStore()->directory();
    QDir().mkpath(folder);
    QDesktopServices::openUrl(QUrl::fromLocalFile(folder));
}

void QuickModels::testSpeechEndpoint()
{
    m_controller->localSetup()->checkSpeechEndpoint(m_settings->shown().speech.server);
}

void QuickModels::testCloudService(const QString &id)
{
    if (!findCloudSpeechService(id)) {
        qWarning().noquote() << "Models.testCloudService:" << id << "is not a cloud speech service";
        return;
    }
    m_controller->localSetup()->checkCloudService(id, m_settings->shown().speech);
}

bool QuickModels::removeCloudService(const QString &id)
{
    if (!findCloudSpeechService(id)) {
        qWarning().noquote() << "Models.removeCloudService:" << id << "is not a cloud speech service";
        return false;
    }
    if (!m_controller->accounts()->clearCloudKey(id)) {
        return false;
    }
    m_settings->setCloudAddress(id, {});
    QVariantList order;
    for (const QString &service : m_settings->shown().speech.services.order) {
        if (service != id) {
            order.append(QVariantMap{{QStringLiteral("service"), service}});
        }
    }
    m_settings->set(QStringLiteral("speechServices"), order);
    return true;
}

void QuickModels::testRefinementEndpoint()
{
    const AppSettings settings = m_settings->shown();
    m_controller->localSetup()->checkRefinementEndpoint(resolvedRefinementEndpoint(settings.refinement));
}

void QuickModels::detectRunners()
{
    m_controller->localSetup()->detectRunners();
}

void QuickModels::pullCleanupModel()
{
    LocalSetup *local = m_controller->localSetup();
    if (const std::optional<CleanupModel> model = local->suggestedCleanupModel()) {
        local->pullCleanupModel(model->ollamaTag);
    }
}

void QuickModels::cancelPull()
{
    m_controller->localSetup()->cancelPull();
}

} // namespace speecher
