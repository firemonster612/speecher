#include "providers/RefinementChain.h"

#include "core/SettingsStore.h"
#include "dictation/TranscriptPipeline.h"
#include "providers/PreparationRunner.h"
#include "providers/ProviderRegistry.h"

#include <utility>

namespace speecher {

RefinementChain::RefinementChain(ProviderRegistry &providers, Refiners refiners, QObject *parent)
    : RefinementChain([&providers, refiners, parent](const QString &id) {
          return refiners == Refiners::Fresh ? providers.createRefinementProvider(id, parent)
                                             : providers.refinementProvider(id);
      }, parent)
{
    m_refiners = refiners;
}

RefinementChain::RefinementChain(Acquire acquire, QObject *parent)
    : QObject(parent)
    , m_acquire(std::move(acquire))
    , m_runner(new PreparationRunner(this))
{
    connect(m_runner, &PreparationRunner::refinerPrepared, this, &RefinementChain::finishPreparation);
    connect(m_runner, &PreparationRunner::secretsResolved, this, &RefinementChain::useResolvedSecrets);
}

void RefinementChain::begin(const QStringList &chain)
{
    cancelPreparation();
    ++m_revision;
    m_pipeline = nullptr;
    m_providerIds = serviceChain(ProviderRole::Refinement, chain);
    m_index = 0;
    if (m_refiners == Refiners::Shared && !m_providerIds.isEmpty()) {
        acquire(currentId());
    }
}

TranscriptRefiner *RefinementChain::refiner() const
{
    return m_refiner;
}

const QStringList &RefinementChain::providerIds() const
{
    return m_providerIds;
}

QString RefinementChain::currentId() const
{
    return m_providerIds.value(m_index);
}

RefinementSettings RefinementChain::currentSettings() const
{
    RefinementSettings refinement = m_refinement;
    refinement.services = refinement.services.withMain(currentId());
    refinement.server.apiKey = m_settings.refinement.server.apiKey;
    return refinement;
}

void RefinementChain::setReachability(Reachability reachability)
{
    m_reachability = reachability;
}

void RefinementChain::prepare(const AppSettings &settings, const RefinementSettings &refinement,
                              const RefinementContext &context)
{
    ++m_walkGeneration;
    m_settings = settings;
    m_refinement = refinement;
    m_context = context;
    walk();
}

void RefinementChain::run(const AppSettings &settings, const TranscriptPipelineResult &pipeline,
                          std::function<quint64()> activeStep)
{
    m_pipeline = &pipeline;
    m_activeStep = std::move(activeStep);
    prepare(settings, pipeline.refinementSettings, pipeline.refinementContext);
}

void RefinementChain::cancelPreparation()
{
    ++m_walkGeneration;
    m_runner->cancel();
}

void RefinementChain::cancel()
{
    cancelPreparation();
    releaseRefiner();
}

void RefinementChain::releaseRefiner()
{
    // Cancelling can emit at once. Queued signals also need the revision.
    ++m_revision;
    if (!m_refiner) {
        return;
    }
    disconnect(m_refiner, nullptr, this, nullptr);
    m_refiner->cancel();
    if (m_refiners == Refiners::Fresh) {
        m_refiner->deleteLater();
        m_refiner = nullptr;
    }
}

bool RefinementChain::acquire(const QString &providerId)
{
    if (m_refiners == Refiners::Fresh) {
        releaseRefiner();
    }
    TranscriptRefiner *refiner = m_acquire(providerId);
    if (!refiner) {
        return false;
    }
    if (m_refiner) {
        disconnect(m_refiner, nullptr, this, nullptr);
    }
    m_refiner = refiner;
    if (!m_pipeline) {
        return true;
    }
    const auto current = [this, revision = ++m_revision] {
        return revision == m_revision && (!m_activeStep || m_activeStep() != 0);
    };
    connect(m_refiner, &TranscriptRefiner::delta, this, [this, current](const QString &text) {
        if (current()) {
            emit delta(text);
        }
    });
    connect(m_refiner, &TranscriptRefiner::completed, this, [this, current](const QString &text) {
        if (current()) {
            emit completed(TranscriptPipeline::restoreRefinedResult(*m_pipeline, text));
        }
    });
    connect(m_refiner, &TranscriptRefiner::failed, this, [this, current](const ProviderFailure &failure) {
        if (current()) {
            attemptFailure(failure, Stage::Connect);
        }
    });
    return true;
}

// Keys and sign-ins load off this thread when the refiner needs them; the rest
// of its preparation runs here. The walk is done once it emits ready() or
// exhausted(), which a session may answer by walking again.
void RefinementChain::walk()
{
    const quint64 generation = m_walkGeneration;
    for (; m_index < m_providerIds.size(); ++m_index) {
        const QString providerId = m_providerIds.at(m_index);
        if (m_reachability == Reachability::Offline && needsInternet(ProviderRole::Refinement, providerId, m_settings)) {
            emit attemptFailed(providerId, Stage::Prepare, noInternetFailure(), true);
            if (generation != m_walkGeneration) {
                return;
            }
            continue;
        }
        if (!acquire(providerId)) {
            emit attemptFailed(providerId, Stage::Prepare,
                               {ProviderFailureKind::Unavailable,
                                QStringLiteral("Unknown refinement provider: %1").arg(providerId)}, true);
            if (generation != m_walkGeneration) {
                return;
            }
            continue;
        }
        if (SettingsStore::hasUnreadProviderSecrets(m_settings, ProviderRole::Refinement, providerId)) {
            // Started first: a handler of preparing() that cancels the walk
            // cancels the job with it.
            m_runner->resolveSecrets(ProviderRole::Refinement, providerId, m_settings);
            emit preparing();
            return;
        }
        if (std::optional<PreparationJob> refresh = m_refiner->createRefreshJob(currentSettings(), m_settings.accounts)) {
            m_runner->prepareRefiner(std::move(*refresh));
            emit preparing();
            return;
        }
        prepareCurrent();
        return;
    }
    emit exhausted();
}

// What is left of the current refiner's preparation once its keys and
// sign-in are in.
void RefinementChain::prepareCurrent()
{
    const quint64 generation = m_walkGeneration;
    const RefinementSettings refinement = currentSettings();
    const auto failure = m_refiner->prepareForContext(m_settings, refinement, m_context);
    if (generation != m_walkGeneration) {
        return;
    }
    if (failure) {
        attemptFailure(*failure);
        return;
    }
    emit ready();
    if (generation != m_walkGeneration || !m_pipeline || (m_activeStep && m_activeStep() == 0)) {
        return;
    }
    m_refiner->refine(m_pipeline->refinementInput, m_pipeline->refinementVocabulary,
                      m_pipeline->refinementContext, refinement, m_settings.accounts);
}

void RefinementChain::attemptFailure(const ProviderFailure &failure, Stage stage)
{
    const quint64 generation = m_walkGeneration;
    // A failed attempt announces its sign-in and clears the preview before
    // switching. Either handler can move the session on.
    const quint64 step = stage == Stage::Connect && m_activeStep ? m_activeStep() : 0;
    const bool canFallback = stage == Stage::Prepare || permitsProviderFallback(failure.kind);
    emit attemptFailed(currentId(), stage, failure, canFallback);
    if (generation != m_walkGeneration || (step && step != m_activeStep())) {
        return;
    }
    if (!canFallback) {
        emit exhausted();
        return;
    }
    ++m_index;
    ++m_walkGeneration;
    walk();
}

void RefinementChain::finishPreparation(const std::optional<ProviderFailure> &failure)
{
    if (failure) {
        attemptFailure(*failure);
        return;
    }
    prepareCurrent();
}

void RefinementChain::useResolvedSecrets(const std::optional<ProviderFailure> &failure, const AppSettings &settings)
{
    if (failure) {
        attemptFailure(*failure);
        return;
    }
    m_settings = settings;
    const quint64 generation = m_walkGeneration;
    emit secretsResolved(m_settings);
    if (generation != m_walkGeneration) {
        return;
    }
    walk();
}

} // namespace speecher
