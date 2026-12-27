#include "app/ProviderSetup.h"

#include "core/LocalModelCatalog.h"
#include "core/ProviderTable.h"

#include "providers/AnthropicTranscriptRefiner.h"
#include "providers/AstraPlanTranscriber.h"
#include "providers/ClaudeSpeechTranscriber.h"
#include "providers/CodexSpeechTranscriber.h"
#ifdef SPEECHER_E2E_HOOKS
#include "providers/E2EProviders.h"
#endif
#include "providers/CloudSpeechRequest.h"
#include "providers/EndpointSpeechTranscriber.h"
#include "providers/GeminiProvider.h"
#include "providers/EndpointTranscriptRefiner.h"
#include "providers/LocalRunner.h"
#ifdef SPEECHER_WITH_LOCAL_SPEECH
#include "providers/LocalModelStore.h"
#include "providers/LocalSpeakerTracker.h"
#include "providers/LocalSpeechTranscriber.h"
#include "providers/LocalSpeechWorker.h"
#include "providers/VoicePrinter.h"
#include "recording/VoiceCheckedTracker.h"
#endif
#include "providers/OpenAiTranscriptRefiner.h"
#include "providers/ProviderRegistry.h"
#ifdef SPEECHER_WITH_QUICK_CLEANUP
#include "providers/LocalModelStore.h"
#include "providers/LocalVoicePrinter.h"
#include "providers/QuickCleanupEngine.h"
#endif

namespace speecher {

void registerProviders(ProviderRegistry &registry, SecretStore *secrets, [[maybe_unused]] const LocalModelStore *localModels)
{
#ifdef SPEECHER_E2E_HOOKS
    // E2E-build-only hook: deterministic stub providers for the headless
    // dictation-panel flow runs. Never compiled into distributed builds.
    if (qEnvironmentVariableIntValue("SPEECHER_E2E_STUB") == 1) {
        // The stubs have no rating; the setup-flow E2E asserts the real
        // providers' bars beside them.
        registry.registerSpeechProvider({QStringLiteral("e2e-stub"), QStringLiteral("E2E stub")},
                                        createE2ESpeechTranscriber);
        registry.registerRefinementProvider({QStringLiteral("e2e-stub"), QStringLiteral("E2E stub"), true},
                                            createE2ETranscriptRefiner);
    }
#endif
    registry.registerSpeechProvider(
        {providerKey(ProviderId::Gemini), QStringLiteral("Gemini")},
        [](QObject *parent) { return new GeminiSpeechTranscriber(parent); });
    registry.registerRefinementProvider(
        {providerKey(ProviderId::Gemini), QStringLiteral("Gemini"), true},
        [](QObject *parent) { return new GeminiTranscriptRefiner(parent); });
    registry.registerSpeechProvider(
        {providerKey(ProviderId::Claude), QStringLiteral("Claude")},
        [](QObject *parent) {
            return new ClaudeSpeechTranscriber(parent);
        });
    registry.registerSpeechProvider(
        {providerKey(ProviderId::Codex), QStringLiteral("GPT Live Transcribe")},
        [](QObject *parent) {
            return new CodexSpeechTranscriber(parent);
        });
    registry.registerSpeechProvider(
        {providerKey(ProviderId::AstraPlan), QStringLiteral("ChatGPT")},
        [](QObject *parent) { return new AstraPlanTranscriber(parent); });
#ifdef SPEECHER_WITH_LOCAL_SPEECH
    // Dictation's transcriber, every recording's and the speaker tracker share
    // one worker, and with it the loaded models.
    const auto worker = std::make_shared<LocalSpeechWorker>();
    registry.registerSpeechProvider(
        {providerKey(ProviderId::Local), QStringLiteral("This computer")},
        [localModels, worker](QObject *parent) {
            return new LocalSpeechTranscriber(*localModels, worker, parent);
        });
    registry.registerSpeakerTracker([&registry, localModels, worker](const LocalRunsOn &runsOn, SpeakerTracker::Mode mode,
                                                                      QObject *parent) -> SpeakerTracker * {
        if (!localModels || !localModels->isDownloaded(diarizationModel())) {
            return nullptr;
        }
        // An NPU, where there is one, before the graphics card, which a video
        // call and the screen want at the same time.
        const LocalRunsOn where = runsOn == LocalRunsOn{} ? LocalRunsOn{QStringLiteral("npu")} : runsOn;
        auto *tracker = new LocalSpeakerTracker(worker, localModels->modelPath(diarizationModel()), where, mode, parent);
        if (VoicePrinter *printer = registry.createVoicePrinter(parent)) {
            return new VoiceCheckedTracker(tracker, LocalSpeakerTracker::kLabels, printer, parent);
        }
        return tracker;
    });
#endif
    registry.registerRefinementProvider(
        {providerKey(ProviderId::OpenAi), QStringLiteral("ChatGPT"), true},
        [secrets](QObject *parent) { return new OpenAiTranscriptRefiner(secrets, parent); });
    registry.registerRefinementProvider(
        {providerKey(ProviderId::Anthropic), QStringLiteral("Claude"), true},
        [](QObject *parent) { return new AnthropicTranscriptRefiner(parent); });
    registry.registerSpeechProvider(
        {providerKey(ProviderId::Endpoint), QStringLiteral("Your server")},
        [](QObject *parent) { return new EndpointSpeechTranscriber(parent); });
    for (const CloudSpeechService &service : cloudSpeechServices()) {
        registry.registerSpeechProvider({service.id, service.label}, [&service](QObject *parent) {
            return new CloudSpeechTranscriber(service, parent);
        });
    }
    const ProviderDescriptor endpointRefiner{providerKey(ProviderId::Endpoint), QStringLiteral("Your server")};
    registry.registerRefinementProvider(endpointRefiner, [label = endpointRefiner.label](QObject *parent) {
        return new EndpointTranscriptRefiner(label, parent);
    });
#ifdef SPEECHER_WITH_QUICK_CLEANUP
    registry.registerRefinementProvider(
        {providerKey(ProviderId::QuickCleanup), QStringLiteral("Quick cleanup")},
        [directory = localModels ? quickCleanupModelDirectory(localModels->directory()) : QString(),
         worker = std::shared_ptr<QuickCleanupEngine>()](QObject *parent) mutable {
            if (!worker) {
                worker = std::make_shared<QuickCleanupEngine>(directory);
            }
            return new QuickCleanupRefiner(worker, parent);
        });
    registry.registerVoicePrinter([localModels, shared = std::weak_ptr<LocalVoicePrinter::Model>()](
                                      QObject *parent) mutable -> VoicePrinter * {
        if (!localModels || !localModels->isDownloaded(voiceModel())) {
            return nullptr;
        }
        auto model = shared.lock();
        if (!model) {
            shared = model = LocalVoicePrinter::openModel(localModels->modelPath(voiceModel()));
        }
        return new LocalVoicePrinter(std::move(model), parent);
    });
#endif
    const ProviderDescriptor localRunner{providerKey(ProviderId::Local), QStringLiteral("This computer")};
    registry.registerRefinementProvider(localRunner, [label = localRunner.label](QObject *parent) {
        return new LocalRunnerRefiner(label, parent);
    });
}

} // namespace speecher
