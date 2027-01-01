package app.speecher.android.settings

import app.speecher.android.history.HistoryKeep
import app.speecher.android.history.HistorySettings
import app.speecher.android.provider.CleanupProvider
import app.speecher.android.provider.OpenAiSpeed
import app.speecher.android.provider.Provider
import app.speecher.android.provider.RefinementChoice
import app.speecher.android.provider.SpeechProvider
import app.speecher.android.provider.cleanup
import app.speecher.android.provider.cloudSpeechByLabel
import app.speecher.android.provider.defaultProvider
import app.speecher.android.provider.defaultRefinement
import app.speecher.android.provider.providerOrder
import app.speecher.android.provider.speech
import app.speecher.android.update.IntervalUnit
import app.speecher.android.update.UpdateChannel
import app.speecher.protocol.CleanupStrength
import app.speecher.protocol.CloudSpeechChoice
import app.speecher.protocol.CloudSpeechService
import app.speecher.protocol.ENGLISH_LANGUAGE
import app.speecher.protocol.LearnedCorrection
import app.speecher.protocol.RecognitionRule
import app.speecher.protocol.RefinementRule
import app.speecher.protocol.Replacement
import app.speecher.protocol.SpeechEndpoint
import app.speecher.protocol.VocabularyWord
import app.speecher.protocol.WritingProfile
import app.speecher.protocol.WritingProfileSettings
import app.speecher.protocol.cleanupLevel
import app.speecher.protocol.cloudAddressProblem
import app.speecher.protocol.defaultCleanupLevels
import app.speecher.protocol.isBuiltInRule
import app.speecher.protocol.withoutBuiltInRules

enum class InsertAction {
    Insert,
    InsertRefined,
}

/**
 * Which Insert buttons the panel offers beside Cancel, left to right; the last is the filled one.
 */
enum class ButtonLayout(val actions: List<InsertAction>) {
    /** A prominent Insert refined with a smaller Insert. */
    RefinedPrimary(listOf(InsertAction.Insert, InsertAction.InsertRefined)),
    InsertOnly(listOf(InsertAction.Insert)),
    RefinedOnly(listOf(InsertAction.InsertRefined)),
}

/** How much of the screen the dictation panel covers. */
enum class PanelSize {
    Full,
    Compact,
    /** A thin bar: recording dot, waveform, the newest words and the primary Insert. */
    Minimized,
}

/** Everything the user can change in Settings. */
data class SpeecherSettings(
    val transcriptionProvider: SpeechProvider = providerOrder.first().speech,
    val refinementEnabled: Boolean = true,
    val refinementProvider: CleanupProvider = providerOrder.first().cleanup,
    /**
     * Whether both Insert buttons re-transcribe ChatGPT dictation with GPT Transcribe first. On by
     * default, as on the desktop: it is more accurate, though slower and an extra request.
     */
    val transcribePassEnabled: Boolean = true,
    /**
     * The server [SpeechProvider.Endpoint] sends recordings to. Its key is kept encrypted apart.
     */
    val speechEndpoint: SpeechEndpoint = SpeechEndpoint(),
    /**
     * The address and model chosen for each cloud speech service, by its id; read one with
     * [cloudSpeech]. Their keys are kept encrypted apart.
     */
    val cloudSpeechChoices: Map<String, CloudSpeechChoice> = emptyMap(),
    /**
     * The language code the speech service listens for, or
     * [app.speecher.protocol.AUTOMATIC_LANGUAGE] to have it detect the language.
     */
    val spokenLanguage: String = ENGLISH_LANGUAGE,
    val chatGptRefinement: RefinementChoice = Provider.ChatGpt.defaultRefinement,
    val claudeRefinement: RefinementChoice = Provider.Claude.defaultRefinement,
    val geminiRefinement: RefinementChoice = Provider.Gemini.defaultRefinement,
    /**
     * Ask each provider for its faster, slightly costlier tier: ChatGPT by default, Claude only
     * when chosen, as on the desktop.
     */
    val chatGptSpeed: OpenAiSpeed = OpenAiSpeed.Fast,
    val claudeFastMode: Boolean = false,
    val vocabulary: List<VocabularyWord> = emptyList(),
    /** Spoken phrases and the exact text, or Snippet, each inserts; only rules that can apply. */
    val replacements: List<Replacement> = emptyList(),
    /** Place the chip on the keyboard's mic key; off uses the custom position below. */
    val chipDockOnMic: Boolean = true,
    /** The custom chip position, as a pixel offset from the keyboard's bottom-right corner. */
    val chipOffsetX: Int? = null,
    val chipOffsetY: Int? = null,
    /** Keep the display awake while a dictation is running. */
    val keepScreenOn: Boolean = true,
    /** Ask other apps to pause their media while the microphone is on, as on the desktop. */
    val pauseMedia: Boolean = true,
    /** Vibrate when dictation starts and stops, where the desktop plays sounds; off by default. */
    val vibrationEnabled: Boolean = false,
    /** Show the words in the panel as they are heard. */
    val transcriptionPreviewEnabled: Boolean = true,
    /** Show the cleaned-up text in the panel as it streams in. */
    val refinementPreviewEnabled: Boolean = true,
    /**
     * Send the field's placeholder and the text around the caret to the refiner. The app's identity
     * and the field's kind go regardless, to pick the writing profile, as on the desktop.
     */
    val useTargetContext: Boolean = true,
    /** With context on, also read the target window's title and visible text at chip tap. */
    val includeScreenText: Boolean = false,
    /** With context on, also send a screenshot taken at chip tap, for vision models. */
    val includeScreenshot: Boolean = false,
    /** The profile used when the target app does not imply one. */
    val defaultWritingProfile: WritingProfile = WritingProfile.Other,
    /**
     * The default level, one of [defaultCleanupLevels], which a profile follows unless it sets its
     * own. Change it with [withCleanupLevel].
     */
    val cleanupLevel: CleanupStrength = CleanupStrength.Balanced,
    /** The built-in profiles, then the custom ones in the order they were added. */
    val writingProfiles: Map<WritingProfile, WritingProfileSettings> =
        WritingProfile.entries.associateWith { WritingProfileSettings() },
    /** The user's application rules, checked before the built-in ones. */
    val appRules: List<RecognitionRule> = emptyList(),
    /** Replaces the built-in dictation rules while on; empty stands for the built-in prompt. */
    val customSystemPromptEnabled: Boolean = false,
    val customSystemPrompt: String = "",
    /** The user's own refinement rules, in the order the prompt lists them. */
    val refinementRules: List<RefinementRule> = emptyList(),
    val buttonLayout: ButtonLayout = ButtonLayout.RefinedPrimary,
    /** The size the panel opens at. */
    val panelSize: PanelSize = PanelSize.Full,
    /** Whether the app checks for updates by itself while it is open. */
    val autoCheckUpdates: Boolean = true,
    val updateChannel: UpdateChannel = UpdateChannel.Stable,
    /** How often the app checks for an update while it is open. */
    val updateCheckMinutes: Int = IntervalUnit.Days.minutes,
    /** The unit a custom interval was entered in, or null for one of the presets. */
    val updateCheckUnit: IntervalUnit? = null,
    /**
     * What Speecher Keeps of each dictation, and for how long. Keeping less from now on does not
     * delete what is kept.
     */
    val history: HistorySettings = HistorySettings(),
    /**
     * Watch the field after an insertion for the person's edit, and learn repeated corrections. On
     * by default, as on the desktop.
     */
    val correctionLearningEnabled: Boolean = true,
    /**
     * The replacements an earlier release learned, newest first; an edit now teaches a word in
     * [vocabulary] instead. They apply whether or not learning is on. [SettingsStore.save] leaves
     * them as stored, as the service may have counted an edit since; edit them with
     * [SettingsStore.editCorrections].
     */
    val learnedCorrections: List<LearnedCorrection> = emptyList(),
) {
    /**
     * Whether dictation transcribes with a server of the person's own or a cloud service that is
     * set up, given the services with a saved key as [keyed]. Neither needs an account.
     */
    fun transcribesWithoutAccount(keyed: Set<CloudSpeechService>): Boolean =
        when (val provider = transcriptionProvider) {
            SpeechProvider.ChatGpt,
            SpeechProvider.ChatGptAstra,
            SpeechProvider.Claude,
            SpeechProvider.Gemini -> false
            SpeechProvider.Endpoint -> speechEndpoint.server.isNotEmpty()
            is SpeechProvider.Cloud -> cloudSpeechReady(provider.service, keyed)
        }

    /** Whether [service] has what a dictation needs, given the services with a saved key. */
    fun cloudSpeechReady(service: CloudSpeechService, keyed: Set<CloudSpeechService>): Boolean =
        service in keyed && cloudAddressProblem(service, cloudSpeech(service)) == null

    fun cloudSpeech(service: CloudSpeechService): CloudSpeechChoice =
        cloudSpeechChoices[service.id] ?: CloudSpeechChoice()

    fun withCloudSpeech(service: CloudSpeechService, choice: CloudSpeechChoice): SpeecherSettings =
        copy(cloudSpeechChoices = cloudSpeechChoices + (service.id to choice))

    /**
     * Without what was chosen for [service]. Dictation that used it uses an account in [signedIn],
     * or with none, what else is set up, given the services with a saved key as [keyed].
     */
    fun withoutCloudSpeech(
        service: CloudSpeechService,
        signedIn: Set<Provider>,
        keyed: Set<CloudSpeechService>,
    ): SpeecherSettings {
        val kept = copy(cloudSpeechChoices = cloudSpeechChoices - service.id)
        if (transcriptionProvider != SpeechProvider.Cloud(service)) return kept
        val account = kept.copy(transcriptionProvider = defaultProvider(signedIn).speech)
        if (signedIn.isNotEmpty()) return account
        val others =
            (cloudSpeechByLabel - service).map(SpeechProvider::Cloud) + SpeechProvider.Endpoint
        return others
            .map { kept.copy(transcriptionProvider = it) }
            .firstOrNull { it.transcribesWithoutAccount(keyed) } ?: account
    }

    /** Whether Insights counts new dictations. */
    val insightsEnabled: Boolean
        get() = history.keeps != HistoryKeep.Nothing

    /**
     * The layout the panel shows. With refinement off there is nothing to refine, so only Insert.
     */
    val shownButtonLayout: ButtonLayout
        get() = if (refinementEnabled) buttonLayout else ButtonLayout.InsertOnly

    fun refinement(provider: Provider): RefinementChoice =
        when (provider) {
            Provider.ChatGpt -> chatGptRefinement
            Provider.Claude -> claudeRefinement
            Provider.Gemini -> geminiRefinement
        }

    fun withRefinement(provider: Provider, choice: RefinementChoice): SpeecherSettings =
        when (provider) {
            Provider.ChatGpt -> copy(chatGptRefinement = choice)
            Provider.Claude -> copy(claudeRefinement = choice)
            Provider.Gemini -> copy(geminiRefinement = choice)
        }

    fun fastMode(provider: Provider): Boolean =
        when (provider) {
            Provider.ChatGpt -> chatGptSpeed != OpenAiSpeed.Standard
            Provider.Claude -> claudeFastMode
            Provider.Gemini -> false
        }

    /** Whether [SettingsStore.undoLastCorrection] has anything to remove. */
    val canUndoCorrection: Boolean
        get() = learnedCorrections.isNotEmpty() || vocabulary.any { it.isLearned }

    /** The level [profile] cleans up at: its own, or the default it follows. */
    fun cleanupLevel(profile: WritingProfile): CleanupStrength =
        writingProfiles.getValue(profile).cleanupLevel(cleanupLevel)

    /**
     * With [level], one of [defaultCleanupLevels], as the default. Each profile that follows it
     * loses its switches for built-in rules, so they start as the new level starts them. The
     * desktop's followDefaultCleanupLevel.
     */
    fun withCleanupLevel(level: CleanupStrength): SpeecherSettings {
        require(level in defaultCleanupLevels) { "$level can't be the default" }
        if (level == cleanupLevel) return this
        return copy(
            cleanupLevel = level,
            writingProfiles =
                writingProfiles.mapValues { (_, profile) ->
                    if (profile.cleanupStrength == null) profile.withoutBuiltInRules() else profile
                },
        )
    }

    /**
     * With [level] as [profile]'s own, or null to follow the default. The profile loses its
     * switches for built-in rules when the level it cleans up at changes.
     */
    fun withProfileCleanupLevel(
        profile: WritingProfile,
        level: CleanupStrength?,
    ): SpeecherSettings {
        val changed = writingProfiles.getValue(profile).copy(cleanupStrength = level)
        return copy(
            writingProfiles =
                writingProfiles +
                    (profile to
                        if (changed.cleanupLevel(cleanupLevel) == cleanupLevel(profile)) changed
                        else changed.withoutBuiltInRules()),
        )
    }

    /**
     * With these refinement rules in place of the old ones. Each profile loses its switch for a
     * rule that is gone, as on the desktop.
     */
    fun withRefinementRules(rules: List<RefinementRule> = refinementRules): SpeecherSettings {
        val kept = rules.map { it.id }.toSet()
        return copy(
            refinementRules = rules,
            writingProfiles =
                writingProfiles.mapValues { (_, profile) ->
                    profile.copy(
                        rules = profile.rules.filterKeys { isBuiltInRule(it) || it in kept },
                    )
                },
        )
    }

    /**
     * With these profiles in place of the old ones. A rule that pointed at a deleted profile loses
     * it, and is dropped when it sets no app type either; a fallback that named one becomes Other,
     * as on the desktop. A word limited to a deleted profile loses it, so a word left with none
     * applies to every profile.
     */
    fun withWritingProfiles(
        profiles: Map<WritingProfile, WritingProfileSettings> = writingProfiles,
    ): SpeecherSettings =
        copy(
            writingProfiles = profiles,
            appRules =
                appRules
                    .map { if (it.profile in profiles) it else it.copy(profile = null) }
                    .filter { it.category != null || it.profile != null },
            defaultWritingProfile =
                defaultWritingProfile.takeIf { it in profiles } ?: WritingProfile.Other,
            vocabulary = vocabulary.map { it.copy(profiles = it.profiles intersect profiles.keys) },
        )
}

/**
 * What deleting [profile] changes, for the person deleting it to read first: how many rules lose
 * it, and whether the fallback becomes Other. Empty when nothing points at it. The desktop's
 * writingProfileDeletionNotice.
 */
fun SpeecherSettings.profileDeletionNotice(profile: WritingProfile): String {
    val rules = appRules.count { it.profile == profile }
    return listOfNotNull(
            when (rules) {
                0 -> null
                1 -> "1 application rule uses this profile and will lose it."
                else -> "$rules application rules use this profile and will lose it."
            },
            "The fallback profile will become Other.".takeIf { defaultWritingProfile == profile },
        )
        .joinToString(" ")
}
