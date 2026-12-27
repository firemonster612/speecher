#pragma once

#include "core/DeliverySteps.h"
#include "core/OutputFormat.h"
#include "core/Apps.h"
#include "core/CallApps.h"
#include "core/history/HistoryPolicy.h"
#include "core/ProviderTable.h"
#include "core/ServiceOrder.h"
#include "core/Target.h"

#include <QString>
#include <QStringList>
#include <QList>
#include <QMap>

#include <algorithm>
#include <array>
#include <optional>

namespace speecher {

enum class UpdateChannel {
    Stable,
    Nightly,
};

inline QString updateChannelName(UpdateChannel channel)
{
    return channel == UpdateChannel::Nightly ? QStringLiteral("nightly")
                                             : QStringLiteral("stable");
}

inline UpdateChannel updateChannelFromName(const QString &name)
{
    return name == QStringLiteral("nightly") ? UpdateChannel::Nightly
                                             : UpdateChannel::Stable;
}

// How the Global Shortcut drives a Dictation Session.
enum class ShortcutActivationMode {
    PushToTalk,
    Toggle,
    Hybrid,
};

inline QString shortcutActivationModeName(ShortcutActivationMode mode)
{
    switch (mode) {
    case ShortcutActivationMode::PushToTalk:
        return QStringLiteral("push_to_talk");
    case ShortcutActivationMode::Toggle:
        return QStringLiteral("toggle");
    case ShortcutActivationMode::Hybrid:
        break;
    }
    return QStringLiteral("hybrid");
}

// Anything unrecognised reads as hybrid, which is what the app did before the
// setting existed.
inline ShortcutActivationMode shortcutActivationModeFromName(const QString &name)
{
    if (name == QStringLiteral("push_to_talk")) {
        return ShortcutActivationMode::PushToTalk;
    }
    if (name == QStringLiteral("toggle")) {
        return ShortcutActivationMode::Toggle;
    }
    return ShortcutActivationMode::Hybrid;
}

// Auto keeps Speecher's ChatGPT plan once used. Before then it looks for
// OPENAI_API_KEY, then the saved key.
// CodexOauth is the legacy dictation login, never used for text refinement.
enum class OpenAiAuthMode {
    Auto,
    ChatGpt,
    CodexOauth,
    CodexApiKey,
    Env,
    Settings,
    Cliproxy,
};

inline QString openAiAuthModeName(OpenAiAuthMode mode)
{
    switch (mode) {
    case OpenAiAuthMode::ChatGpt:
        return QStringLiteral("chatgpt");
    case OpenAiAuthMode::CodexOauth:
        return QStringLiteral("codex_oauth");
    case OpenAiAuthMode::CodexApiKey:
        return QStringLiteral("codex_api_key");
    case OpenAiAuthMode::Env:
        return QStringLiteral("env");
    case OpenAiAuthMode::Settings:
        return QStringLiteral("settings");
    case OpenAiAuthMode::Cliproxy:
        return QStringLiteral("cliproxy");
    case OpenAiAuthMode::Auto:
        break;
    }
    return QStringLiteral("auto");
}

// Anything unrecognised reads as Auto.
inline OpenAiAuthMode openAiAuthModeFromName(const QString &name)
{
    if (name == QStringLiteral("api_key_env")) {
        return OpenAiAuthMode::Env;
    }
    if (name == QStringLiteral("api_key_settings")) {
        return OpenAiAuthMode::Settings;
    }
    for (const OpenAiAuthMode mode : {OpenAiAuthMode::ChatGpt, OpenAiAuthMode::CodexOauth, OpenAiAuthMode::CodexApiKey, OpenAiAuthMode::Env,
                                      OpenAiAuthMode::Settings, OpenAiAuthMode::Cliproxy}) {
        if (name == openAiAuthModeName(mode)) {
            return mode;
        }
    }
    return OpenAiAuthMode::Auto;
}

// The one ChatGPT sign-in every ChatGPT feature uses: Speecher's own browser
// sign-in, the Codex CLI's login, or a CLI Proxy API account file.
enum class ChatGptSignIn {
    Speecher,
    CodexCli,
    Cliproxy,
};

inline QString chatGptSignInName(ChatGptSignIn method)
{
    switch (method) {
    case ChatGptSignIn::CodexCli:
        return QStringLiteral("codex");
    case ChatGptSignIn::Cliproxy:
        return QStringLiteral("cliproxy");
    case ChatGptSignIn::Speecher:
        break;
    }
    return QStringLiteral("speecher");
}

// Anything unrecognised reads as Speecher.
inline ChatGptSignIn chatGptSignInFromName(const QString &name)
{
    for (const ChatGptSignIn method : {ChatGptSignIn::CodexCli, ChatGptSignIn::Cliproxy}) {
        if (name == chatGptSignInName(method)) {
            return method;
        }
    }
    return ChatGptSignIn::Speecher;
}

// Where Anthropic sign-ins come from: Claude Code's credentials, or a CLI
// Proxy API account.
enum class AnthropicAuthMode {
    Oauth,
    Cliproxy,
};

inline QString anthropicAuthModeName(AnthropicAuthMode mode)
{
    return mode == AnthropicAuthMode::Cliproxy ? QStringLiteral("cliproxy")
                                               : QStringLiteral("oauth");
}

// Anything unrecognised reads as Oauth.
inline AnthropicAuthMode anthropicAuthModeFromName(const QString &name)
{
    return name == QStringLiteral("cliproxy") ? AnthropicAuthMode::Cliproxy
                                              : AnthropicAuthMode::Oauth;
}

// One Vocabulary Entry. A spelling (no replacement) is a term Speecher keeps
// spelled its way: the speech service may hear it as a hint, and refinement
// reads it. A replacement is a spoken phrase and the exact text written in
// its place, snippets included. A Learned Correction is a spelling or
// replacement Speecher added from the person's edits. It keeps its evidence
// and has source "learned". Any entry may be limited to some Writing Profiles
// and Apps.
struct VocabularyEntry {
    // A spelling's term, or a replacement's spoken phrase.
    QString term;
    // Where it came from: manual, csv (a terms file), legacy (stored before
    // entries were records), import (a snippets file) or learned.
    QString source = QStringLiteral("manual");
    // First in line for the speech service among key terms. No longer shown
    // or edited; a term starred before keeps its place.
    bool starred = false;
    int frequency = 0;
    qint64 lastUsedMs = 0;
    // What the term means and when it applies, for refinement. Empty for none.
    QString context{};
    // The Writing Profiles it is limited to, by id. Empty for every one.
    QStringList profiles{};
    // A spelling sent to the speech service as a hint. Refinement uses every
    // spelling either way.
    bool keyTerm = true;
    // The text written in place of the phrase. Empty for a spelling.
    QString replacement{};
    // The apps it is limited to: an App's id ("app:…"), or the application id
    // a Learned Correction was learned in. Empty for every app.
    QStringList apps{};
    // Stable across edits, so the list can find an entry whose text changed.
    QString id{};
    // Off, it applies nowhere and stays listed.
    bool enabled = true;
    // What a Learned Correction was learned from: how sure the edit made
    // Speecher, how many edits showed it, and when.
    double confidence = 0.0;
    int evidenceCount = 0;
    qint64 createdAtMs = 0;
    qint64 lastObservedAtMs = 0;

    bool isReplacement() const { return !replacement.isEmpty(); }
    bool isLearned() const { return source == QStringLiteral("learned"); }

    bool operator==(const VocabularyEntry &other) const = default;
};

// The dictation popup's styles: the voice in the capsule as the reflected
// range or as level bars, or an animation of its own over a pill of words.
inline const std::array<QString, 6> popupStyles{
    QStringLiteral("ridges"), QStringLiteral("bars"),    QStringLiteral("cut"),
    QStringLiteral("exposure"), QStringLiteral("hotEcho"), QStringLiteral("trace"),
};

struct UiSettings {
    int previewWords = 7;
    bool transcriptionPreviewEnabled = true;
    bool refinementPreviewEnabled = true;
    // The time and the buttons stay under a popup style's animation.
    bool statusPillEnabled = true;
    // A selection edit waits for Replace before it replaces the selection.
    bool selectionEditReviewEnabled = true;
    QString theme = QStringLiteral("system");
    // The UI's colours: one of its own schemes by id, "system" for the
    // desktop's, or "installed:<id>" for a desktop scheme by its file name.
    QString colorScheme = QStringLiteral("steno");
    // The window's side shows the desktop through a blur, where it can.
    bool translucency = true;
    // "framed": the page on a sheet inset in the window; "split": the page
    // beside the sidebar, edge to edge.
    QString windowLayout = QStringLiteral("framed");
    // The window draws its own corners rounded rather than square.
    bool roundedCorners = true;
    // How the dictation popup looks, one of popupStyles by id.
    QString popupStyle = QStringLiteral("ridges");
    bool pauseMediaDuringTranscription = true;
    // What other apps play goes muffled and quieter while you dictate, as if
    // under water, where the platform can filter it (Linux on PipeWire).
    bool muffleAudioDuringTranscription = false;
    bool soundsEnabled = false;

    bool operator==(const UiSettings &other) const = default;
};

// The backends Runs on can name: "auto", then transcribe.cpp's device kinds,
// each with what a person calls it. LocalSpeechEngine maps them to
// transcribe.cpp's requests in this order.
struct LocalBackend {
    const char *kind;
    const char *name;
};
inline constexpr std::array<LocalBackend, 7> localBackends{{
    {"auto", "Automatic"},
    {"cpu", "CPU"},
    {"metal", "Metal"},
    {"vulkan", "Vulkan"},
    {"cuda", "CUDA"},
    {"rocm", "ROCm"},
    {"npu", "NPU"},
}};

inline QString localBackendName(const QString &kind)
{
    for (const LocalBackend &backend : localBackends) {
        if (kind == QLatin1String(backend.kind)) return QString::fromLatin1(backend.name);
    }
    return kind;
}

// Where Local Models run: the Local models page's Runs on choice.
struct LocalRunsOn {
    // A localBackends kind.
    QString backend = QStringLiteral("auto");
    // A transcribe.cpp device_id (PCI bus id) of that backend, or empty for
    // the backend's own choice. One card can appear under two backends. With
    // "auto", the card decides the backend: a card chosen before Runs on had
    // backends is kept that way.
    QString deviceId{};

    bool operator==(const LocalRunsOn &other) const = default;
};

// "auto", "cpu", "cuda:0000:01:00.0": how Runs on stores a choice.
inline QString localRunsOnId(const LocalRunsOn &runsOn)
{
    return runsOn.deviceId.isEmpty() ? runsOn.backend
                                     : runsOn.backend + QLatin1Char(':') + runsOn.deviceId;
}

// localRunsOnId's reverse.
inline LocalRunsOn localRunsOnFromId(const QString &id)
{
    return {id.section(QLatin1Char(':'), 0, 0), id.section(QLatin1Char(':'), 1)};
}

// A Speed Test result's key: the model, and where it ran.
inline QString localSpeedTestKey(const QString &modelId, const LocalRunsOn &runsOn)
{
    return modelId + QLatin1Char('/') + localRunsOnId(runsOn);
}

// The Local Model is the "local" speech entry's model (ServiceChoice).
struct LocalSpeechSettings {
    LocalRunsOn runsOn;
    // Dictation's own place; unset: runsOn.
    std::optional<LocalRunsOn> dictationRunsOn{};
    // 0 keeps the model loaded until Speecher quits.
    int idleUnloadMinutes = 10;
    // localSpeedTestKey to the Speed Test's measured seconds for the bundled
    // clip, so a result from one Runs on choice never stands for another.
    QMap<QString, double> speedTestSeconds;
    // Whether the "local" entry's model was chosen. False only for an
    // unchosen default, which the hardware's suggestion replaces; legacy
    // saved model ids are choices.
    bool modelChosen = false;

    bool operator==(const LocalSpeechSettings &other) const = default;
};

// idleUnloadMinutes as a timer interval in milliseconds, capped at a day so it
// stays well inside an int.
inline int idleUnloadMs(int minutes)
{
    constexpr int maxMinutes = 24 * 60;
    constexpr int msPerMinute = 60 * 1000;
    return std::clamp(minutes, 0, maxMinutes) * msPerMinute;
}

// The Speed Test's seconds for a model where Runs on places models now, if it
// has run there.
inline std::optional<double> measuredSpeedTestSeconds(const LocalSpeechSettings &local, const QString &modelId)
{
    const auto it = local.speedTestSeconds.constFind(localSpeedTestKey(modelId, local.runsOn));
    return it == local.speedTestSeconds.cend() ? std::nullopt : std::optional<double>(*it);
}

// One of Your servers: a URL the person runs or rents for one job. Speech
// has one, speaking OpenAI's audio transcriptions API; refinement has one,
// speaking OpenAI Chat Completions or Anthropic Messages. Its model is the
// "endpoint" entry's in that job's Service Order.
struct ServerSettings {
    // Speech: the server's origin, without the path. Refinement: the API base
    // the endpoint paths hang off, e.g. http://localhost:11434/v1.
    QString baseUrl;
    // Speech only. whisper.cpp's server answers on /inference.
    QString path = QStringLiteral("/v1/audio/transcriptions");
    // Refinement only: "openai" (Chat Completions) or "anthropic" (Messages).
    QString format = QStringLiteral("openai");
    // Refinement without one sends the CLI Proxy key while on the proxy's
    // server (refinementEndpointKey).
    QString apiKey{};

    bool operator==(const ServerSettings &other) const = default;
};

// The stored Spoken Language that leaves the language to the speech service.
inline constexpr auto kAutomaticSpokenLanguage = "auto";

struct SpeechSettings {
    // The speech services in order, each with its model and, after the
    // first, its own Spoken Language. See ProviderChain.h.
    ServiceOrder services = defaultSpeechServices();
    bool codexFinalRetranscribe = true;
    // The Spoken Language the first service listens for: a language code,
    // or kAutomaticSpokenLanguage.
    QString language = QStringLiteral("en");
    // Automatic also runs a Local Model that detects among only its own
    // languages, as a meeting's plan does. Never saved.
    bool detectAmongItsOwn = false;
    QStringList vocabulary{};
    QString claudeEndpointBase{};
    QString claudeVoicePath{};
    LocalSpeechSettings local{};
    ServerSettings server{};
    // By cloud speech service id (CloudSpeechServices.h): the origin the
    // person set for it, in place of the service's own. Only where set.
    QMap<QString, QString> cloudAddresses{};
    // By cloud speech service id, its key, as the snapshot read the secret
    // that holds them all (SecretStore::Secret::CloudSpeechKeys). Never in
    // the settings file; Accounts saves them.
    QMap<QString, QString> cloudKeys{};

    bool operator==(const SpeechSettings &other) const = default;
};

// The Local Model the "local" speech entry runs, a LocalModelCatalog id.
inline QString localModelId(const SpeechSettings &speech)
{
    return speech.services.choice(providerKey(ProviderId::Local)).model;
}
inline QString &localModelId(SpeechSettings &speech)
{
    return speech.services.choice(providerKey(ProviderId::Local)).model;
}

struct AudioCaptureSettings {
    QString deviceId;
    QString mode = QStringLiteral("on_demand");
    bool vadEnabled = false;
    int preRollMs = 250;
    int postRollMs = 200;
    int readinessTimeoutMs = 900;
    int vadThresholdPercent = 2;

    bool operator==(const AudioCaptureSettings &other) const = default;
};

inline const QString kAstraModel = QStringLiteral("gpt-6.3-astra");

inline bool isAstraModel(const QString &model)
{
    const QString normalized = model.trimmed().toCaseFolded();
    return normalized == kAstraModel || normalized.startsWith(kAstraModel + QLatin1Char('-'));
}

inline bool usesAstraSpeech(const ServiceOrder &speech, const QString &id)
{
    return id == QStringLiteral("chatgpt-astra")
        || (id == QStringLiteral("openai-api") && isAstraModel(speech.choice(id).model));
}

// Ultrafast serves only GPT-6 Astra and GPT-6.1 Sol.
inline bool openAiModelSupportsUltrafast(const QString &model)
{
    const QString normalized = model.trimmed().toCaseFolded();
    return normalized.startsWith(QStringLiteral("gpt-6-astra")) || normalized.startsWith(QStringLiteral("gpt-6.1-sol"));
}

// The OpenAI speed a refinement with this model runs at: Ultrafast asks for
// Fast on a model that has no Ultrafast tier.
inline QString effectiveOpenAiSpeed(const QString &speed, const QString &model)
{
    return speed == QStringLiteral("ultrafast") && !openAiModelSupportsUltrafast(model)
        ? QStringLiteral("fast")
        : speed;
}

// Refinement through a Local Runner on This computer. Its cleanup model is
// the "local" refinement entry's.
struct LocalRunnerSettings {
    // "ollama", "lmstudio" or "llama-server"; empty until configured.
    QString runner;

    // Every runner but llama-server, which answers with whichever model it
    // loaded, needs a model named.
    bool lacksModel(const QString &model) const { return model.isEmpty() && runner != QStringLiteral("llama-server"); }

    bool operator==(const LocalRunnerSettings &other) const = default;
};

// What a person calls a Local Runner stored by id.
inline QString localRunnerName(const QString &runnerId)
{
    if (runnerId == QStringLiteral("lmstudio")) return QStringLiteral("LM Studio");
    if (runnerId == QStringLiteral("llama-server")) return QStringLiteral("llama-server");
    return QStringLiteral("Ollama");
}

struct RefinementSettings {
    // Clean up my words. Off, no service runs, and the order waits for it to
    // come back on.
    bool enabled = true;
    // The refinement services in order, each with its model, effort and speed.
    ServiceOrder services = defaultRefinementServices();
    QString style = QStringLiteral("balanced");
    ServerSettings server;
    LocalRunnerSettings localRunner;
    QString anthropicEndpointBase = QStringLiteral("https://api.anthropic.com/v1");
    QString cleanupLevel = kDefaultCleanupLevel;
    QList<WritingProfileSettings> writingProfiles = defaultWritingProfileSettings();
    bool useTargetContext = true;
    bool includeScreenshotContext = false;
    // Empty stands for the built-in prompt.
    bool customSystemPromptEnabled = false;
    QString customSystemPrompt;
    // The user's own rules, in the order the prompt lists them.
    QList<RefinementRule> rules;

    bool operator==(const RefinementSettings &other) const = default;
};

enum class GeminiAuthMode { Antigravity, Cliproxy, ApiKey };

inline QString geminiAuthModeName(GeminiAuthMode mode)
{
    if (mode == GeminiAuthMode::Cliproxy) return QStringLiteral("cliproxy");
    if (mode == GeminiAuthMode::ApiKey) return QStringLiteral("apiKey");
    return QStringLiteral("antigravity");
}

inline GeminiAuthMode geminiAuthModeFromName(const QString &name)
{
    if (name == QStringLiteral("cliproxy")) return GeminiAuthMode::Cliproxy;
    if (name == QStringLiteral("apiKey")) return GeminiAuthMode::ApiKey;
    return GeminiAuthMode::Antigravity;
}

struct AccountSettings {
    OpenAiAuthMode openAiAuthMode = OpenAiAuthMode::Auto;
    ChatGptSignIn chatGptSignIn = ChatGptSignIn::Speecher;
    AnthropicAuthMode anthropicAuthMode = AnthropicAuthMode::Oauth;
    // The chosen CLI Proxy API Account file of each type, or empty while the
    // directory holds only one.
    QString openAiCliproxyAccount;
    QString anthropicCliproxyAccount;
    // The CLI Proxy API account directory in use, detected when nothing was
    // typed.
    QString cliproxyOauthDir;
    // What the user typed, or empty for automatic detection. Saving
    // cliproxyOauthDir back would pin a detected path forever, so the
    // settings surface edits this one.
    QString cliproxyOauthDirConfigured;
    // The CLI Proxy API server ChatGPT and Claude refinement go through in
    // the cliproxy sign-in. Account files are only used for speech.
    QString cliproxyBaseUrl;
    QString cliproxyApiKey;
    QString claudeCredentialsPath;

    GeminiAuthMode geminiAuthMode = GeminiAuthMode::Antigravity;
    // The Google Gemini cloud key, shared with cleanup. Never persisted here.
    QString geminiApiKey;
    QString geminiBaseUrl;

    bool operator==(const AccountSettings &other) const = default;
};

struct OutputSettings {
    DeliverySteps steps;
    OutputFormat format = OutputFormat::PlainText;
    // The virtual keyboard is set up for Linux's Press step.
    bool ydotoolEnabled = false;
    int completionStatusDurationMs = 500;

    bool operator==(const OutputSettings &other) const = default;
};

struct UpdateSettings {
    static constexpr int minimumCheckIntervalMinutes = 5;
    static constexpr int maximumCheckIntervalMinutes = 30 * 24 * 60;

    UpdateChannel channel = UpdateChannel::Stable;
    bool autoCheck = true;
    bool autoInstall = false;
    int checkIntervalMinutes = 30;
    // The unit a custom interval was given in ("minutes", "hours" or "days"),
    // so 8 hours reads back as 8 hours rather than 480 minutes. Empty while
    // one of the listed frequencies is chosen.
    QString checkIntervalUnit;

    bool operator==(const UpdateSettings &other) const = default;
};

// The file a Recording writes: its lines are the same in both,
// "[00:01:23] me: …"; only the extension differs.
enum class RecordingFormat { Markdown, PlainText };

// How a Recording runs when nothing it is started with says otherwise: the
// Meetings page's settings.
struct RecordingSettings {
    // System audio as "them" beside the microphone, where Speecher captures
    // it; `meetings start --mic-only` wins over it.
    bool systemAudio = true;
    // The speech service and model that write as people talk, and those that go
    // over the whole call once it ends; unset, Local Models picked for the
    // Spoken Language. See recordingChoice() and secondPassChoice().
    std::optional<ServiceChoice> first;
    std::optional<ServiceChoice> second;
    bool secondPass = true;
    // Where each of a meeting's jobs on this computer runs: the words during
    // the call, the pass after it, and telling people apart. Unset: where
    // Local Models run (LocalSpeechSettings::runsOn).
    std::optional<LocalRunsOn> firstRunsOn;
    std::optional<LocalRunsOn> secondRunsOn;
    std::optional<LocalRunsOn> speakersRunsOn;
    // The Writing Profile whose vocabulary a Recording takes, and whose cleanup
    // its transcript gets; empty: Meeting.
    QString writingProfile;
    // Clean up the transcript with the refinement services once the call ends.
    bool cleanUp = false;
    // Where transcripts go; empty: Documents/Speecher (recordingFolder()).
    QString folder;
    RecordingFormat format = RecordingFormat::Markdown;
    // Both sides' audio in one stereo file beside the transcript.
    bool keepAudio = true;
    // Stop once neither side has spoken for this long; 0: never.
    int autoStopMinutes = 30;
    // The popup's recording pill while a recording runs.
    bool showPill = true;
    // Know the people the person named by their voices in later recordings.
    bool rememberVoices = true;
    // Notice when a call app takes the microphone.
    bool detectCalls = true;
    // By callApps() id; an app left out is Ask.
    QMap<QString, CallAppChoice> callApps;
    CallEndChoice callEnd = CallEndChoice::Stop;

    bool operator==(const RecordingSettings &other) const = default;
};

struct ScreenLearningSettings {
    bool enabled = false;
    int seconds = 30;
    QString provider = QStringLiteral("openai");
    QString model = QStringLiteral("gpt-6-luna");
    QString effort = QStringLiteral("none");
    QStringList excludedApps;

    bool operator==(const ScreenLearningSettings &) const = default;
};

// SettingsCodecs::fields() says which of these are stored. SettingsStore::edit
// refuses a change to any other: a snapshot derives or detects those, or
// their owner writes them. What one run chooses for itself travels apart
// (RunOverrides, SpeechAttemptOptions, RefinementContext).
struct AppSettings {
    // Empty secret fields in this draft were unread, not cleared by the user.
    QStringList unreadSecretKeys;
    bool setupCompleted = false;
#if defined(Q_OS_MACOS) || defined(Q_OS_WIN)
    bool launchAtLogin = true;
#else
    bool launchAtLogin = false;
#endif
    UiSettings ui;
    SpeechSettings speech;
    AudioCaptureSettings audio;
    AppsSettings apps;
    RefinementSettings refinement;
    AccountSettings accounts;
    OutputSettings output;
    UpdateSettings updates;
    ShortcutActivationMode shortcutActivationMode = ShortcutActivationMode::Hybrid;
    QList<VocabularyEntry> vocabulary;
    bool correctionLearningEnabled = true;
    ScreenLearningSettings screenLearning;
    HistorySettings history;
    RecordingSettings recording;
};

} // namespace speecher
