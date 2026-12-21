#include "dictation/DictationRefinement.h"

#include "core/ProviderChain.h"
#include "dictation/ScreenshotContext.h"
#include "providers/ProviderRegistry.h"
#include "providers/RefinementChain.h"

#include <QDebug>

#include <algorithm>
#include <utility>

namespace speecher {

DictationRefinement::DictationRefinement(ProviderRegistry *providers, QObject *parent)
    : QObject(parent)
    , m_providers(providers)
    , m_chain(new RefinementChain(*providers, RefinementChain::Refiners::Shared, this))
    , m_screenshot(new ScreenshotContext(this))
{
    connect(m_chain, &RefinementChain::preparing, this, &DictationRefinement::preparing);
    connect(m_chain, &RefinementChain::secretsResolved, this, &DictationRefinement::secretsResolved);
    connect(m_chain, &RefinementChain::ready, this, &DictationRefinement::startRefiner);
    connect(m_chain, &RefinementChain::attemptFailed, this, &DictationRefinement::noteFailure);
    connect(m_chain, &RefinementChain::completed, this, &DictationRefinement::complete);
    connect(m_chain, &RefinementChain::exhausted, this, &DictationRefinement::exhaust);
    connect(m_chain, &RefinementChain::delta, this, [this](const QString &text) {
        // Selection edits stream the complete revised document, not the
        // dictated words; previewing it would flash the whole document
        // through the popup a few words at a time.
        if (m_pipeline.editsSelection) {
            return;
        }
        m_stream += text;
        // The stream carries the SPEECHER_BINDING_n placeholders; the preview
        // shows their bound values instead.
        emit preview(BindingProcessor::restorePlaceholdersForPreview(m_stream, m_previewReplacements));
    });
}

DictationRefinement::~DictationRefinement()
{
    m_chain->releaseRefiner();
    m_screenshot->clear();
}

void DictationRefinement::setScreenshotProvider(ScreenshotContextProvider *provider)
{
    m_screenshot->setProvider(provider);
}

void DictationRefinement::setReachability(Reachability reachability)
{
    m_chain->setReachability(reachability);
}

void DictationRefinement::begin()
{
    m_chain->begin({});
    forget();
}

void DictationRefinement::selectProviders(const QStringList &chain)
{
    m_chain->begin(chain);
}

const QStringList &DictationRefinement::providerIds() const
{
    return m_chain->providerIds();
}

TranscriptRefiner *DictationRefinement::refiner() const
{
    return m_chain->refiner();
}

void DictationRefinement::captureScreenshot(const RefinementSettings &settings, const Target &target,
                                            std::optional<SpeechCleanup> &cleanup)
{
    // Once, for whichever refiner in the chain reads it.
    const QStringList &refiners = m_chain->providerIds();
    const bool chainReadsScreenshots = std::any_of(refiners.cbegin(), refiners.cend(), [this](const QString &id) {
        return m_providers->refinementProviderReadsScreenshots(id);
    });
    if (!settings.includeScreenshotContext || settings.style == QStringLiteral("none") || !m_screenshot->available()
        || !chainReadsScreenshots || target.secure || target.hasSelection()) {
        return;
    }
    const auto addScreenshot = m_screenshot->capture();
    if (cleanup) {
        cleanup->addScreenshotContext = addScreenshot;
    }
}

void DictationRefinement::run(const QString &rawTranscript, const QString &heardLanguage, const DictationPlan &plan,
                              const Target &target, bool cleanedUp, std::function<quint64()> activeStep)
{
    m_pipeline = TranscriptPipeline::prepare(rawTranscript, plan, target, heardLanguage, cleanedUp);
    m_rawLength = rawTranscript.size();
    m_activeStep = std::move(activeStep);
    const bool disabled = serviceChain(plan.settings.refinement).isEmpty()
        || m_pipeline.refinementSettings.style == QStringLiteral("none");
    const bool bindingsOnly = !m_pipeline.editsSelection && m_pipeline.bindingResult.canSkipRefinement;
    if (disabled || cleanedUp || bindingsOnly) {
        // A prestarted refiner never receives a prompt on these paths.
        m_chain->releaseRefiner();
        if (m_pipeline.editsSelection) {
            emit editFailed(QStringLiteral("Selection editing requires refinement to be enabled"));
            return;
        }
        // Apply local replacements even when speech already cleaned up the text.
        emit passedThrough(QString(m_pipeline.deliveryFallback), false);
        return;
    }
    m_chain->run(plan.settings, m_pipeline, m_activeStep);
}

QString DictationRefinement::spokenText() const
{
    return m_pipeline.deliveryFallback;
}

void DictationRefinement::startRefiner()
{
    const QString providerId = m_chain->currentId();
    emit starting(providerId);
    // A handler may have stopped or cancelled the session, and with it
    // dropped the settings the refiner runs with.
    if (m_activeStep() == 0) {
        return;
    }
    m_stream.clear();
    m_previewReplacements = BindingProcessor::replacementsByPlaceholder(m_pipeline.bindingResult.placeholders);
    TranscriptPipeline::includeScreenshotContext(m_pipeline,
                                                 m_providers->refinementProviderReadsScreenshots(providerId),
                                                 m_screenshot->data(),
                                                 m_screenshot->mediaType());
    qInfo() << "refinement started provider=" << providerId
            << "rawLength=" << m_rawLength
            << "placeholderLength=" << m_pipeline.refinementInput.size()
            << "selectionEdit=" << m_pipeline.editsSelection
            << "selectedLength=" << m_pipeline.refinementContext.target.selectedText.size()
            << "writingProfile=" << m_pipeline.refinementContext.writingProfile
            << "screenshotIncluded=" << m_pipeline.refinementContext.hasScreenshot()
            << "bindingCount=" << m_pipeline.bindingResult.placeholders.size()
            << "noBindCount=" << m_pipeline.noBindPhrases.size()
            << "vocabularyCount=" << m_pipeline.refinementVocabulary.size();
    emit ran(providerId);
}

void DictationRefinement::noteFailure(const QString &providerId, ProviderAttemptIssue::Stage stage,
                                      const ProviderFailure &failure, bool canFallback)
{
    qWarning().noquote() << "refinement failed message=" + failure.message;
    m_lastFailure = failure.message;
    if (!canFallback) {
        return;
    }
    emit providerFailed(providerId, stage, failure);
    m_chain->releaseRefiner();
    m_stream.clear();
    emit preview({});
}

void DictationRefinement::complete(const std::optional<QString> &text)
{
    if (text) {
        emit refined(*text);
    } else if (m_pipeline.editsSelection) {
        emit editFailed(QStringLiteral("The refinement model returned an unusable selection edit"));
    } else {
        // An unusable answer is not a missing service: no other refiner,
        // and the outcome is the plain receipt, as it always was.
        qWarning() << "refinement result could not be restored, delivering fallback";
        emit passedThrough(QString(m_pipeline.deliveryFallback), false);
    }
}

// No refiner gave a result: a selection edit fails with the last reason, a
// dictation is pasted as spoken.
void DictationRefinement::exhaust()
{
    if (m_pipeline.editsSelection) {
        emit editFailed(m_lastFailure);
    } else {
        emit passedThrough(QString(m_pipeline.deliveryFallback), true);
    }
}

void DictationRefinement::cancel()
{
    m_chain->cancel();
}

void DictationRefinement::releaseRefiner()
{
    m_chain->releaseRefiner();
}

void DictationRefinement::forget()
{
    m_screenshot->clear();
    m_pipeline = {};
}

} // namespace speecher
