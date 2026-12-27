// The field table: every AppSettings field once, with how a snapshot reads it
// from the settings file and how a saved draft writes it back. It drives
// SettingsCodecs::snapshot and writeSnapshot, and tells SettingsStore::edit
// which fields it can't store.
#include "core/settings/SettingsCodecs.h"

#include "core/EndpointUrl.h"
#include "core/ProviderChain.h"
#include "core/VocabularyScope.h"
#include "core/settings/CorrectionSettingsCodec.h"
#include "core/settings/ServiceOrderSettingsCodec.h"
#include "core/settings/SettingsKeys.h"

#include <QDebug>

#include <algorithm>
#include <functional>
#include <type_traits>

namespace speecher {

struct SettingsCodecs::Field {
    // Its path in AppSettings, for the message when an edit changes a field
    // that isn't stored.
    const char *name;
    // Fills the field of a snapshot from the file. Empty for the test hook,
    // which a snapshot leaves at its default.
    std::function<void(const SettingsCodecs &, AppSettings &)> read;
    // Saves the field of a draft. Empty for a field Speecher never stores.
    std::function<void(SettingsCodecs &, const AppSettings &)> write;
    std::function<bool(const AppSettings &, const AppSettings &)> same;
};

namespace {

// Reaches a field of AppSettings, or of one of its groups, in a draft or a
// snapshot alike.
template<typename T>
auto member(T AppSettings::*field)
{
    return [field](auto &settings) -> auto & { return settings.*field; };
}

template<typename Group, typename T>
auto member(Group AppSettings::*group, T Group::*field)
{
    return [group, field](auto &settings) -> auto & { return settings.*group.*field; };
}

// get is a codec getter, or a function of the codecs and the fields read
// before this one.
template<typename Member, typename Get>
std::function<void(const SettingsCodecs &, AppSettings &)> reader(Member member, Get get)
{
    return [member, get](const SettingsCodecs &codecs, AppSettings &settings) {
        if constexpr (std::is_invocable_v<Get, const SettingsCodecs &, const AppSettings &>) {
            member(settings) = get(codecs, settings);
        } else {
            member(settings) = std::invoke(get, codecs);
        }
    };
}

template<typename Member>
std::function<bool(const AppSettings &, const AppSettings &)> sameValue(Member member)
{
    return [member](const AppSettings &a, const AppSettings &b) { return member(a) == member(b); };
}

} // namespace

// In the order the setters need: custom
// tones and levels before the profiles that fall back from a deleted one,
// and the profiles before the apps and terms that name them.
// SettingsStore keeps the keyring keys and unreadSecretKeys itself.
const std::vector<SettingsCodecs::Field> &SettingsCodecs::fields()
{
    using C = SettingsCodecs;
    using A = AppSettings;
    const auto stored = [](const char *name, auto member, auto get, auto set) {
        return Field{name, reader(member, get),
                     [member, set](C &codecs, const A &draft) { std::invoke(set, codecs, member(draft)); },
                     sameValue(member)};
    };
    // Read into a snapshot but never saved from one: derived from other
    // fields, detected, a default only the file can change, or written by
    // the code that owns it.
    const auto readOnly = [](const char *name, auto member, auto get) {
        return Field{name, reader(member, get), {}, sameValue(member)};
    };
    // Neither read nor saved: tests set it on their own copy.
    const auto testHook = [](const char *name, auto member) { return Field{name, {}, {}, sameValue(member)}; };

    // A field kept under one key: decode makes it of what the file holds
    // there, or of fallback, and encode makes what to save of it.
    const auto load = [](const QString &key, const QVariant &fallback, auto decode) {
        return [key, fallback, decode](const C &codecs) {
            return std::invoke(decode, codecs.m_settings.value(key, fallback));
        };
    };
    const auto save = [](const QString &key, auto encode) {
        return [key, encode](C &codecs, const auto &value) {
            codecs.m_settings.setValue(key, std::invoke(encode, value));
        };
    };
    const auto unchanged = [](const auto &value) { return value; };
    const auto trimmed = [](const QString &value) { return value.trimmed(); };
    const auto boolField = [=](const char *name, auto member, const QString &key, bool fallback) {
        return stored(name, member, load(key, fallback, &QVariant::toBool), save(key, unchanged));
    };
    // normalize applies on the way in and out alike.
    const auto stringField = [=](const char *name, auto member, const QString &key, const QString &fallback,
                                 auto normalize) {
        return stored(name, member,
                      load(key, fallback, [normalize](const QVariant &value) { return normalize(value.toString()); }),
                      save(key, normalize));
    };
    const auto intField = [=](const char *name, auto member, const QString &key, int fallback, int min, int max) {
        const auto clamped = [min, max](int value) { return std::clamp(value, min, max); };
        return stored(name, member,
                      load(key, fallback, [clamped](const QVariant &value) { return clamped(value.toInt()); }),
                      save(key, clamped));
    };
    // Saved as its name.
    const auto enumField = [=](const char *name, auto member, const QString &key, const QString &fallback, auto fromName,
                               auto toName) {
        return stored(name, member,
                      load(key, fallback, [fromName](const QVariant &value) { return fromName(value.toString()); }),
                      save(key, toName));
    };
    // Kept by a codec of its own, which reads and writes the file itself.
    const auto codecField = [=](const char *name, auto member, auto read, auto write) {
        return stored(name, member, [read](const C &codecs) { return read(codecs.m_settings); },
                      [write](C &codecs, const auto &value) { write(codecs.m_settings, value); });
    };

    static const std::vector<Field> table{
        boolField("setupCompleted", member(&A::setupCompleted), SettingsKeys::SetupCompleted, false),
        stored("launchAtLogin", member(&A::launchAtLogin), &C::launchAtLogin,
               save(SettingsKeys::LaunchAtLogin, unchanged)),
        stringField("ui.theme", member(&A::ui, &UiSettings::theme), SettingsKeys::UiTheme, QStringLiteral("system"),
                    [](const QString &theme) {
                        return theme == QStringLiteral("light") || theme == QStringLiteral("dark")
                            ? theme
                            : QStringLiteral("system");
                    }),
        // Any id: the UI owns its schemes, and one that is gone reads as its own.
        stored("ui.colorScheme", member(&A::ui, &UiSettings::colorScheme),
               load(SettingsKeys::UiColorScheme, QStringLiteral("steno"),
                    [](const QVariant &value) {
                        const QString scheme = value.toString();
                        return scheme.isEmpty() ? QStringLiteral("steno") : scheme;
                    }),
               save(SettingsKeys::UiColorScheme, trimmed)),
        boolField("ui.translucency", member(&A::ui, &UiSettings::translucency), SettingsKeys::UiTranslucency, true),
        stringField("ui.windowLayout", member(&A::ui, &UiSettings::windowLayout), SettingsKeys::UiWindowLayout,
                    QString(), [](const QString &layout) {
                        return layout == QStringLiteral("split") ? QStringLiteral("split") : QStringLiteral("framed");
                    }),
        boolField("ui.roundedCorners", member(&A::ui, &UiSettings::roundedCorners), SettingsKeys::UiRoundedCorners,
                  true),
        stored("ui.popupStyle", member(&A::ui, &UiSettings::popupStyle),
               [](const C &codecs) {
                   const bool bars = codecs.m_settings.value(SettingsKeys::UiBoringMode, false).toBool();
                   const QString style =
                       codecs.m_settings
                           .value(SettingsKeys::UiPopupStyle, bars ? QStringLiteral("bars") : QStringLiteral("ridges"))
                           .toString();
                   return std::ranges::find(popupStyles, style) != popupStyles.end() ? style : QStringLiteral("ridges");
               },
               save(SettingsKeys::UiPopupStyle, unchanged)),
        boolField("ui.pauseMediaDuringTranscription", member(&A::ui, &UiSettings::pauseMediaDuringTranscription),
                  SettingsKeys::UiPauseMedia, true),
        boolField("ui.muffleAudioDuringTranscription", member(&A::ui, &UiSettings::muffleAudioDuringTranscription),
                  SettingsKeys::UiMuffleAudio, false),
        boolField("ui.soundsEnabled", member(&A::ui, &UiSettings::soundsEnabled), SettingsKeys::UiSoundsEnabled,
                  false),
        boolField("ui.transcriptionPreviewEnabled", member(&A::ui, &UiSettings::transcriptionPreviewEnabled),
                  SettingsKeys::UiTranscriptionPreviewEnabled, true),
        boolField("ui.refinementPreviewEnabled", member(&A::ui, &UiSettings::refinementPreviewEnabled),
                  SettingsKeys::UiRefinementPreviewEnabled, true),
        boolField("ui.statusPillEnabled", member(&A::ui, &UiSettings::statusPillEnabled),
                  SettingsKeys::UiStatusPillEnabled, true),
        boolField("ui.selectionEditReviewEnabled", member(&A::ui, &UiSettings::selectionEditReviewEnabled),
                  SettingsKeys::UiSelectionEditReviewEnabled, true),
        intField("ui.previewWords", member(&A::ui, &UiSettings::previewWords), SettingsKeys::UiPreviewWords, 7, 1, 40),

        codecField("speech.services", member(&A::speech, &SpeechSettings::services), &ServiceOrderSettingsCodec::speech,
                   &ServiceOrderSettingsCodec::storeSpeech),
        boolField("speech.codexFinalRetranscribe", member(&A::speech, &SpeechSettings::codexFinalRetranscribe),
                  SettingsKeys::CodexFinalRetranscribe, true),
        stringField("speech.language", member(&A::speech, &SpeechSettings::language), SettingsKeys::SpokenLanguage,
                    QStringLiteral("en"), unchanged),
        stored("speech.local", member(&A::speech, &SpeechSettings::local), &C::localSpeechSettings,
               &C::setLocalSpeechSettings),
        stored("speech.server", member(&A::speech, &SpeechSettings::server), &C::speechServer, &C::setSpeechServer),
        stored("speech.cloudAddresses", member(&A::speech, &SpeechSettings::cloudAddresses), &C::cloudSpeechAddresses,
               &C::setCloudSpeechAddresses),
        readOnly("speech.claudeEndpointBase", member(&A::speech, &SpeechSettings::claudeEndpointBase),
                 load(SettingsKeys::ClaudeEndpointBase, QStringLiteral("https://claude.ai"), &QVariant::toString)),
        readOnly("speech.claudeVoicePath", member(&A::speech, &SpeechSettings::claudeVoicePath),
                 load(SettingsKeys::ClaudeVoicePath, QStringLiteral("/api/ws/speech_to_text/voice_stream"),
                      &QVariant::toString)),
        stored("audio", member(&A::audio), &C::audioCaptureSettings, &C::setAudioCaptureSettings),

        boolField("refinement.enabled", member(&A::refinement, &RefinementSettings::enabled),
                  SettingsKeys::RefinementEnabled, true),
        codecField("refinement.services", member(&A::refinement, &RefinementSettings::services),
                   &ServiceOrderSettingsCodec::refinement, &ServiceOrderSettingsCodec::storeRefinement),
        // Before the profiles, which drop their switches for a rule gone.
        stored("refinement.rules", member(&A::refinement, &RefinementSettings::rules), &C::refinementRules,
               &C::setRefinementRules),
        stored("refinement.cleanupLevel", member(&A::refinement, &RefinementSettings::cleanupLevel),
               load(SettingsKeys::RefinementCleanupLevel, kDefaultCleanupLevel,
                    [](const QVariant &value) {
                        const QString level = value.toString();
                        return isDefaultCleanupLevel(level) ? level : kDefaultCleanupLevel;
                    }),
               save(SettingsKeys::RefinementCleanupLevel, unchanged)),
        stored("refinement.writingProfiles", member(&A::refinement, &RefinementSettings::writingProfiles),
               &C::writingProfileSettings, &C::setWritingProfileSettings),
        stored("apps", member(&A::apps), &C::apps, &C::setApps),
        boolField("refinement.useTargetContext", member(&A::refinement, &RefinementSettings::useTargetContext),
                  SettingsKeys::UseTargetContext, true),
        boolField("refinement.includeScreenshotContext",
                  member(&A::refinement, &RefinementSettings::includeScreenshotContext),
                  SettingsKeys::IncludeScreenshotContext, false),
        boolField("refinement.customSystemPromptEnabled",
                  member(&A::refinement, &RefinementSettings::customSystemPromptEnabled),
                  SettingsKeys::CustomSystemPromptEnabled, false),
        stringField("refinement.customSystemPrompt", member(&A::refinement, &RefinementSettings::customSystemPrompt),
                    SettingsKeys::CustomSystemPrompt, QString(), unchanged),
        // The cleanup level saved before Writing Profiles, which nothing
        // writes now. Each run resolves its own.
        readOnly("refinement.style", member(&A::refinement, &RefinementSettings::style),
                 load(SettingsKeys::RefinementStyle, QStringLiteral("balanced"), [](const QVariant &value) {
                     const QString style = value.toString();
                     return style == QStringLiteral("strong_polish") || style == QStringLiteral("balanced")
                             || style == QStringLiteral("light_cleanup")
                         ? style
                         : QStringLiteral("balanced");
                 })),
        // Tests point their own copy at a server of their own.
        testHook("refinement.anthropicEndpointBase", member(&A::refinement, &RefinementSettings::anthropicEndpointBase)),

        enumField("accounts.openAiAuthMode", member(&A::accounts, &AccountSettings::openAiAuthMode),
                  SettingsKeys::OpenAiAuthMode, QString(),
                  [](const QString &name) {
                      const auto mode = openAiAuthModeFromName(name);
                      return mode == OpenAiAuthMode::CodexOauth ? OpenAiAuthMode::ChatGpt : mode;
                  },
                  &openAiAuthModeName),
        enumField("accounts.chatGptSignIn", member(&A::accounts, &AccountSettings::chatGptSignIn),
                  SettingsKeys::ChatGptSignIn, QString(), &chatGptSignInFromName, &chatGptSignInName),
        stringField("accounts.openAiCliproxyAccount", member(&A::accounts, &AccountSettings::openAiCliproxyAccount),
                    SettingsKeys::OpenAiCliproxyAccount, QString(), trimmed),
        enumField("accounts.geminiAuthMode", member(&A::accounts, &AccountSettings::geminiAuthMode),
                  SettingsKeys::GeminiAuthMode, QString(), &geminiAuthModeFromName, &geminiAuthModeName),
        enumField("accounts.anthropicAuthMode", member(&A::accounts, &AccountSettings::anthropicAuthMode),
                  SettingsKeys::AnthropicAuthMode, QString(), &anthropicAuthModeFromName, &anthropicAuthModeName),
        stringField("accounts.anthropicCliproxyAccount",
                    member(&A::accounts, &AccountSettings::anthropicCliproxyAccount),
                    SettingsKeys::AnthropicCliproxyAccount, QString(), trimmed),
        stringField("accounts.cliproxyOauthDirConfigured",
                    member(&A::accounts, &AccountSettings::cliproxyOauthDirConfigured), SettingsKeys::CliproxyOauthDir,
                    QString(), trimmed),
        readOnly("accounts.cliproxyOauthDir", member(&A::accounts, &AccountSettings::cliproxyOauthDir),
                 &C::cliproxyOauthDir),
        // Read each time: CLAUDE_CONFIG_DIR moves the default.
        readOnly("accounts.claudeCredentialsPath", member(&A::accounts, &AccountSettings::claudeCredentialsPath),
                 [](const C &codecs) {
                     return codecs.m_settings.value(SettingsKeys::ClaudeCredentialsPath, defaultClaudeCredentialsPath())
                         .toString();
                 }),
        stringField("accounts.cliproxyBaseUrl", member(&A::accounts, &AccountSettings::cliproxyBaseUrl),
                    SettingsKeys::CliproxyBaseUrl, QString(), &endpointServerBase),
        stored("refinement.server", member(&A::refinement, &RefinementSettings::server), &C::refinementServer,
               &C::setRefinementServer),
        stored("refinement.localRunner", member(&A::refinement, &RefinementSettings::localRunner),
               &C::localRunnerSettings, &C::setLocalRunnerSettings),

        stored("output.steps", member(&A::output, &OutputSettings::steps), &C::deliverySteps, &C::setDeliverySteps),
        enumField("output.format", member(&A::output, &OutputSettings::format), SettingsKeys::OutputFormat,
                  QStringLiteral("plain"),
                  [](const QString &name) { return outputFormatFromString(name).value_or(OutputFormat::PlainText); },
                  &outputFormatName),
        intField("output.completionStatusDurationMs", member(&A::output, &OutputSettings::completionStatusDurationMs),
                 SettingsKeys::CompletionStatusDurationMs, 500, 0, 5000),
        // VirtualKeyboardSetup sets it once ydotool is set up.
        readOnly("output.ydotoolEnabled", member(&A::output, &OutputSettings::ydotoolEnabled),
                 load(SettingsKeys::YdotoolEnabled, false, &QVariant::toBool)),
        enumField("shortcutActivationMode", member(&A::shortcutActivationMode), SettingsKeys::ShortcutActivationMode,
                  QStringLiteral("hybrid"), &shortcutActivationModeFromName, &shortcutActivationModeName),

        enumField("updates.channel", member(&A::updates, &UpdateSettings::channel), SettingsKeys::UpdatesChannel,
                  QStringLiteral("stable"), &updateChannelFromName, &updateChannelName),
        boolField("updates.autoCheck", member(&A::updates, &UpdateSettings::autoCheck), SettingsKeys::UpdatesAutoCheck,
                  true),
        boolField("updates.autoInstall", member(&A::updates, &UpdateSettings::autoInstall),
                  SettingsKeys::UpdatesAutoInstall, false),
        // Bounded only when read: a hand-edited zero or negative interval
        // would make the check timer spin.
        stored("updates.checkIntervalMinutes", member(&A::updates, &UpdateSettings::checkIntervalMinutes),
               load(SettingsKeys::UpdatesCheckIntervalMinutes, 30,
                    [](const QVariant &value) {
                        return qBound(UpdateSettings::minimumCheckIntervalMinutes, value.toInt(),
                                      UpdateSettings::maximumCheckIntervalMinutes);
                    }),
               save(SettingsKeys::UpdatesCheckIntervalMinutes, unchanged)),
        stringField("updates.checkIntervalUnit", member(&A::updates, &UpdateSettings::checkIntervalUnit),
                    SettingsKeys::UpdatesCheckIntervalUnit, QString(), unchanged),

        stored("vocabulary", member(&A::vocabulary), &C::vocabularyEntries, &C::setVocabularyEntries),
        // A dictation narrows this to its Writing Profile once it knows the target.
        readOnly("speech.vocabulary", member(&A::speech, &SpeechSettings::vocabulary),
                 [](const C &, const A &settings) {
                     return speechVocabulary(settings.vocabulary, VocabularyScope{});
                 }),
        stored("screenLearning", member(&A::screenLearning), &C::screenLearning, &C::setScreenLearning),
        codecField("correctionLearningEnabled", member(&A::correctionLearningEnabled),
                   &CorrectionSettingsCodec::learningEnabled, &CorrectionSettingsCodec::storeLearningEnabled),
        stored("history", member(&A::history), &C::historySettings, &C::setHistorySettings),
        stored("recording", member(&A::recording), &C::recordingSettings, &C::setRecordingSettings),
    };
    return table;
}

AppSettings SettingsCodecs::snapshot() const
{
    AppSettings settings;
    for (const Field &field : fields()) {
        if (field.read) {
            field.read(*this, settings);
        }
    }
    return settings;
}

void SettingsCodecs::writeSnapshot(const AppSettings &draft)
{
    for (const Field &field : fields()) {
        if (field.write) {
            field.write(*this, draft);
        }
    }
}

QString SettingsCodecs::changedUnstoredField(const AppSettings &before, const AppSettings &after)
{
    for (const Field &field : fields()) {
        if (!field.write && !field.same(before, after)) {
            return QString::fromLatin1(field.name);
        }
    }
    return {};
}

} // namespace speecher
