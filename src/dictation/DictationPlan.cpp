#include "dictation/DictationPlan.h"

#include "core/LocalModelCatalog.h"
#include "core/ProviderChain.h"
#include "core/ProviderTable.h"
#include "core/RefinementRules.h"
#include "core/VocabularyScope.h"
#include "core/settings/SpokenLanguages.h"

namespace speecher {

namespace {

const QString kRun = QStringLiteral("run");
const QString kDefault = QStringLiteral("default");

// Where a value resolveApp settled came from, as a plan's source.
QString appSource(AppLayer layer, const AppResolution &app)
{
    switch (layer) {
    case AppLayer::App:
        return app.appId;
    case AppLayer::BuiltIn:
        return QStringLiteral("builtin");
    case AppLayer::Terminal:
        return QStringLiteral("type:") + appCategoryName(AppCategory::Terminal);
    case AppLayer::Type:
        return QStringLiteral("type:") + app.type;
    case AppLayer::Fallback:
        return kDefault;
    }
    return kDefault;
}

// The order with first's service leading it, running first's choice over
// the order's own entry for that service, and the order's services after it.
// Nullopt for a choice that names no service of the role.
std::optional<ServiceOrder> ledBy(ProviderRole role, const ServiceOrder &services,
                                  const std::optional<ServiceChoice> &first)
{
    if (!first || !isChainProviderId(role, first->service)) {
        return std::nullopt;
    }
    ServiceOrder led = services;
    led.order = serviceChain(role, services.order);
    led = led.withMain(first->service);
    led.choice(first->service) = mergedServiceChoice(services.choice(first->service), *first);
    return led;
}

// The order a run walks once it names run's service: led by it, over the
// order its wider layer gave when that leads with the same service, so the
// profile's model stays, and over the page's order otherwise.
ServiceOrder runLed(const ServiceOrder &wider, const ServiceOrder &page, const ServiceChoice &run)
{
    ServiceOrder led = (wider.main() == run.service ? wider : page).withMain(run.service);
    led.choice(run.service) = mergedServiceChoice(led.choice(run.service), run);
    return led;
}

} // namespace

DictationPlan planDictation(const AppSettings &saved,
                            const Target &target,
                            const RunOverrides &run,
                            const OffersSpeech &offersSpeech)
{
    DictationPlan plan;
    plan.settings = saved;
    AppSettings &settings = plan.settings;
    QHash<QString, QString> &sources = plan.sources;
    plan.app = resolveApp(target, saved.apps);

    // The Writing Profile, then what the run changes of it.
    const QString profileId = run.writingProfile.value_or(plan.app.writingProfile);
    sources.insert(QStringLiteral("writingProfile"),
                   run.writingProfile ? kRun : appSource(plan.app.writingProfileFrom, plan.app));
    plan.profile = writingProfileSettingsFor(saved.refinement.writingProfiles, profileId);
    plan.profile.profile = profileId;
    const QString fromProfile = QStringLiteral("profile:") + profileId;
    QString cleanupFrom = plan.profile.cleanupStrength.isEmpty() ? kDefault : fromProfile;
    if (run.cleanupLevel) {
        plan.profile.cleanupStrength = *run.cleanupLevel;
        cleanupFrom = kRun;
        resetBuiltInRules(plan.profile);
    } else {
        plan.profile.cleanupStrength = cleanupLevelOf(plan.profile, saved.refinement.cleanupLevel);
    }
    if (run.tone) {
        plan.profile.tone = *run.tone;
    }
    sources.insert(QStringLiteral("cleanup"), cleanupFrom);
    sources.insert(QStringLiteral("tone"), run.tone ? kRun : fromProfile);
    sources.insert(QStringLiteral("outputLanguage"), fromProfile);
    sources.insert(QStringLiteral("rules"), fromProfile);

    sources.insert(QStringLiteral("pasting"), appSource(plan.app.stepsFrom, plan.app));
    sources.insert(QStringLiteral("pasteKeys"), appSource(plan.app.keysFrom, plan.app));
    if (run.outputFormat) {
        settings.output.format = *run.outputFormat;
    }
    sources.insert(QStringLiteral("outputFormat"), run.outputFormat ? kRun : kDefault);

    if (run.spokenLanguage) {
        settings.speech.language = *run.spokenLanguage;
    }
    sources.insert(QStringLiteral("spokenLanguage"), run.spokenLanguage ? kRun : kDefault);

    // Speech: the profile's first service, where this build has it and it
    // listens for the run's language, then the run's.
    const SpeechSettings speechPage = settings.speech;
    QString speechFrom = kDefault;
    if (const std::optional<ServiceOrder> led =
            ledBy(ProviderRole::Speech, speechPage.services, plan.profile.speechFirst)) {
        SpeechSettings profiled = speechPage;
        profiled.services = *led;
        if (listensForSpokenLanguage(profiled) && (!offersSpeech || offersSpeech(led->main()))) {
            settings.speech = profiled;
            speechFrom = fromProfile;
        }
    }
    if (run.speech) {
        settings.speech.services = runLed(settings.speech.services, speechPage.services, *run.speech);
        speechFrom = kRun;
    }
    if (run.silent) {
        plan.silent = true;
        // Nothing else reads lips, so nothing stands in for it.
        const QString local = providerKey(ProviderId::Local);
        settings.speech.services.order = {local};
        settings.speech.services.choice(local).model = lipReadingModel().id;
        settings.speech.language = QStringLiteral("en");
        speechFrom = kRun;
        sources.insert(QStringLiteral("spokenLanguage"), kRun);
    }
    sources.insert(QStringLiteral("speech"), speechFrom);

    // Refinement: the profile's first service, then the run's, which refines
    // whatever Clean up my words says, or not at all.
    RefinementSettings &refinement = settings.refinement;
    const ServiceOrder refinementPage = refinement.services;
    QString refinementFrom = kDefault;
    if (const std::optional<ServiceOrder> led =
            ledBy(ProviderRole::Refinement, refinementPage, plan.profile.refinementFirst)) {
        refinement.services = *led;
        // With Clean up my words off the page's switch decides: nothing runs.
        refinementFrom = refinement.enabled ? fromProfile : kDefault;
    }
    if (run.refinement) {
        refinement.enabled = run.refinement->service != kNoRefinementProvider;
        if (refinement.enabled) {
            refinement.services = runLed(refinement.services, refinementPage, *run.refinement);
        }
        refinementFrom = kRun;
    }
    sources.insert(QStringLiteral("refinement"), refinementFrom);
    refinement.style = refinedCleanupLevel(plan.profile.cleanupStrength, plan.profile.outputLanguage);

    // The vocabulary: the saved list unless the run leaves it out, and the
    // run's own terms ahead of it.
    if (!run.applyVocabulary) {
        settings.vocabulary.clear();
    }
    plan.addedVocabulary = run.addedVocabulary;
    settings.speech.vocabulary = speechVocabulary(settings.vocabulary, {profileId, target, settings.apps},
                                                  run.addedVocabulary);
    sources.insert(QStringLiteral("vocabulary"),
                   !run.applyVocabulary || !run.addedVocabulary.isEmpty() ? kRun : kDefault);
    return plan;
}

DictationPlan planFollowUp(DictationPlan edit, const AppSettings &saved, const Target &target, const RunOverrides &run,
                           const OffersSpeech &offersSpeech)
{
    if (edit.silent != run.silent) {
        edit.silent = run.silent;
        edit.settings.speech = planDictation(saved, target, run, offersSpeech).settings.speech;
        edit.settings.speech.local = dictationsOwn(edit.settings.speech.local);
    }
    return edit;
}

DictationPlan planRefinement(const AppSettings &saved, const QString &writingProfile)
{
    RunOverrides run;
    run.writingProfile = writingProfile;
    DictationPlan plan = planDictation(saved, Target{}, run);
    if (!plan.settings.refinement.enabled && !plan.settings.refinement.services.main().isEmpty()) {
        run.refinement = ServiceChoice{plan.settings.refinement.services.main(), {}};
        plan = planDictation(saved, Target{}, run);
    }
    return plan;
}

QString recordingWritingProfile(const AppSettings &settings)
{
    return offeredWritingProfile(settings.recording.writingProfile, settings.refinement.writingProfiles,
                                 WritingProfile::Meeting);
}

ServiceChoice recordingChoice(const AppSettings &settings)
{
    if (settings.recording.first) {
        return *settings.recording.first;
    }
    return {providerKey(ProviderId::Local), defaultMeetingModel(settings.speech.language)};
}

std::optional<ServiceChoice> secondPassChoice(const AppSettings &settings)
{
    if (!settings.recording.secondPass) {
        return std::nullopt;
    }
    if (settings.recording.second) {
        return settings.recording.second;
    }
    const QString model = defaultSecondPassModel(settings.speech.language);
    return model.isEmpty() ? std::nullopt : std::optional(ServiceChoice{providerKey(ProviderId::Local), model});
}

namespace {

// What a Recording's words are written with by choice alone.
AppSettings recordingPlan(const AppSettings &saved, const QStringList &addedVocabulary, const ServiceChoice &choice,
                          const std::optional<LocalRunsOn> &runsOn)
{
    RunOverrides run;
    run.writingProfile = recordingWritingProfile(saved);
    run.addedVocabulary = addedVocabulary;
    AppSettings settings = planDictation(saved, Target{}, run).settings;
    ServiceOrder services = saved.speech.services;
    services.choice(choice.service) = mergedServiceChoice(services.choice(choice.service), choice);
    services.order = {choice.service};
    settings.speech.services = services;
    settings.recording.speakersRunsOn = saved.recording.speakersRunsOn.value_or(saved.speech.local.runsOn);
    settings.speech.local.runsOn = runsOn.value_or(saved.speech.local.runsOn);
    settings.speech.detectAmongItsOwn = true;
    settings.speech = withEnglishForAutomatic(settings.speech);
    if (!isChainProviderId(ProviderRole::Speech, choice.service)) {
        settings.speech.services.order.clear();
    }
    return settings;
}

} // namespace

AppSettings planSecondPass(const AppSettings &saved, bool onThisComputer)
{
    AppSettings local = saved;
    if (onThisComputer) {
        local.recording.secondPass = true;
        local.recording.second.reset();
    }
    const std::optional<ServiceChoice> choice = secondPassChoice(local);
    return recordingPlan(saved, {}, choice.value_or(ServiceChoice{}), saved.recording.secondRunsOn);
}

AppSettings planRecording(const AppSettings &saved, const QStringList &addedVocabulary,
                          const StreamsFinalText &streamsFinalText)
{
    const ServiceChoice choice = recordingChoice(saved);
    AppSettings settings = recordingPlan(saved, addedVocabulary, choice, saved.recording.firstRunsOn);
    if (settings.speech.services.order.isEmpty()
        || !streamsFinalText(choice.service, chainSpeechSettings(settings.speech, choice.service))) {
        settings.speech.services.order.clear();
    }
    return settings;
}

} // namespace speecher
