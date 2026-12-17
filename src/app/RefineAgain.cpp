#include "app/RefineAgain.h"

#include "core/ProviderChain.h"
#include "core/SettingsStore.h"
#include "dictation/DictationPlan.h"
#include "providers/ProviderRegistry.h"
#include "providers/RefinementChain.h"

namespace speecher {

RefineAgain::RefineAgain(SettingsStore &settings, ProviderRegistry &providers, QObject *parent)
    : QObject(parent)
    , m_settings(settings)
    , m_providers(providers)
    , m_chain(new RefinementChain(providers, RefinementChain::Refiners::Fresh, this))
{
    connect(m_chain, &RefinementChain::attemptFailed, this,
            [this](const QString &, ProviderAttemptIssue::Stage, const ProviderFailure &failure) {
                m_lastFailure = failure.message;
            });
    connect(m_chain, &RefinementChain::completed, this, [this](const std::optional<QString> &text) {
        const QString result = text.value_or(m_pipeline.deliveryFallback);
        m_chain->releaseRefiner();
        emit refined(m_entryId, result);
    });
    connect(m_chain, &RefinementChain::exhausted, this, [this] {
        m_chain->releaseRefiner();
        emit failed(m_entryId, m_lastFailure);
    });
}

void RefineAgain::refine(qint64 entryId, const QString &raw, const QString &writingProfile)
{
    m_chain->cancel();
    m_entryId = entryId;
    m_lastFailure.clear();
    RunOverrides run;
    run.writingProfile = writingProfile;
    const AppSettings saved = m_settings.dictationSnapshot();
    DictationPlan plan = planDictation(saved, Target{}, run, m_providers.offersSpeech());
    // Asked for, it refines with Clean up my words off too, with what a
    // dictation would refine with if it were on.
    if (!plan.settings.refinement.enabled && !plan.settings.refinement.services.main().isEmpty()) {
        run.refinement = ServiceChoice{plan.settings.refinement.services.main(), {}};
        plan = planDictation(saved, Target{}, run, m_providers.offersSpeech());
    }
    m_pipeline = TranscriptPipeline::prepare(raw, plan, Target{}, plan.settings.speech.language);
    const QStringList chain = serviceChain(plan.settings.refinement);
    if (chain.isEmpty()) {
        emit failed(entryId, QStringLiteral("No refinement service is set up. Add one on Models."));
        return;
    }
    if (m_pipeline.refinementSettings.style == QStringLiteral("none")) {
        emit failed(entryId, QStringLiteral("This profile's cleanup is None, so there's nothing to refine."));
        return;
    }
    if (m_pipeline.bindingResult.canSkipRefinement) {
        emit refined(entryId, m_pipeline.deliveryFallback);
        return;
    }
    m_chain->begin(chain);
    m_chain->run(plan.settings, m_pipeline);
}

} // namespace speecher
