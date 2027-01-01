package app.speecher.android.settings

import android.content.Context
import android.content.SharedPreferences
import android.content.SharedPreferences.OnSharedPreferenceChangeListener
import android.os.Handler
import android.os.Looper
import androidx.core.content.edit
import androidx.lifecycle.DefaultLifecycleObserver
import androidx.lifecycle.Lifecycle
import androidx.lifecycle.LifecycleOwner
import app.speecher.android.auth.TokenStore
import app.speecher.android.history.HistoryKeep
import app.speecher.android.history.HistorySettings
import app.speecher.android.provider.OpenAiSpeed
import app.speecher.android.provider.Provider
import app.speecher.android.provider.RefinementChoice
import app.speecher.android.provider.SpeechProvider
import app.speecher.android.provider.cleanup
import app.speecher.android.provider.defaultProvider
import app.speecher.android.provider.defaultRefinement
import app.speecher.android.provider.speech
import app.speecher.android.update.IntervalUnit
import app.speecher.android.update.UpdateChannel
import app.speecher.android.update.checkIntervalMinutes
import app.speecher.protocol.AppCategory
import app.speecher.protocol.CleanupStrength
import app.speecher.protocol.CorrectionEvidence
import app.speecher.protocol.Corrections
import app.speecher.protocol.DEFAULT_SPEECH_ENDPOINT_PATH
import app.speecher.protocol.ENGLISH_LANGUAGE
import app.speecher.protocol.LearnedCorrection
import app.speecher.protocol.PendingCorrection
import app.speecher.protocol.RecognitionRule
import app.speecher.protocol.RefinementRule
import app.speecher.protocol.SpeechEndpoint
import app.speecher.protocol.VocabularyWord
import app.speecher.protocol.WritingProfile
import app.speecher.protocol.WritingProfileSettings
import app.speecher.protocol.builtInProfileLabels
import app.speecher.protocol.defaultCleanupLevels
import app.speecher.protocol.newRuleId
import app.speecher.protocol.normalizedVocabulary
import app.speecher.protocol.withEvidence
import app.speecher.protocol.withUsage
import kotlin.enums.enumEntries
import kotlin.math.roundToInt
import kotlinx.serialization.Serializable
import kotlinx.serialization.json.Json
import kotlinx.serialization.json.JsonPrimitive
import kotlinx.serialization.json.decodeFromJsonElement
import kotlinx.serialization.json.jsonArray

class SettingsStore(private val context: Context) {
    private val preferences =
        context.getSharedPreferences("speecher-settings", Context.MODE_PRIVATE)

    fun load(): SpeecherSettings {
        upgrade()
        // With nothing stored yet, fall back to the account the user is signed into rather than a
        // fixed provider, so no provider is favoured on a fresh install.
        val default = defaultProvider(TokenStore(context).signedIn())
        // A hand-edited zero would check without pause, and a negative crash the wait.
        val updateCheckMinutes =
            preferences
                .getInt("updateCheckMinutes", IntervalUnit.Days.minutes)
                .coerceIn(checkIntervalMinutes)
        return SpeecherSettings(
                transcriptionProvider =
                    preferences.getString("transcription", null).let { name ->
                        SpeechProvider.entries.firstOrNull { it.name == name }
                    } ?: default.speech,
                refinementEnabled = preferences.getBoolean("refinement", true),
                refinementProvider =
                    enumOf(preferences.getString("refinementProvider", null), default.cleanup),
                transcribePassEnabled = preferences.getBoolean("transcribePass", true),
                speechEndpoint =
                    SpeechEndpoint(
                        preferences.getString("speechEndpointUrl", "")!!,
                        preferences.getString("speechEndpointPath", DEFAULT_SPEECH_ENDPOINT_PATH)!!,
                        preferences.getString("speechEndpointModel", "")!!,
                    ),
                cloudSpeechChoices =
                    json.decodeFromString(preferences.getString("cloudSpeech", "{}")!!),
                spokenLanguage = preferences.getString("spokenLanguage", ENGLISH_LANGUAGE)!!,
                chatGptRefinement = loadRefinement(Provider.ChatGpt),
                claudeRefinement = loadRefinement(Provider.Claude),
                geminiRefinement = loadRefinement(Provider.Gemini),
                // Before Speed there was only the fast-mode switch.
                chatGptSpeed =
                    enumOf(
                        preferences.getString("openAiSpeed", null),
                        if (preferences.getBoolean("openAiFastMode", true)) OpenAiSpeed.Fast
                        else OpenAiSpeed.Standard,
                    ),
                claudeFastMode = preferences.getBoolean("anthropicFastMode", false),
                vocabulary = loadVocabulary(),
                replacements = list("replacements"),
                chipDockOnMic = preferences.getBoolean("chipDockOnMic", true),
                chipOffsetX =
                    preferences.getInt("chipOffsetX", NO_OFFSET).takeIf { it != NO_OFFSET },
                chipOffsetY =
                    preferences.getInt("chipOffsetY", NO_OFFSET).takeIf { it != NO_OFFSET },
                keepScreenOn = preferences.getBoolean("keepScreenOn", true),
                pauseMedia = preferences.getBoolean("pauseMedia", true),
                vibrationEnabled = preferences.getBoolean("vibrationEnabled", false),
                transcriptionPreviewEnabled =
                    preferences.getBoolean("transcriptionPreviewEnabled", true),
                refinementPreviewEnabled = preferences.getBoolean("refinementPreviewEnabled", true),
                useTargetContext = preferences.getBoolean("useTargetContext", true),
                includeScreenText = preferences.getBoolean("includeScreenText", false),
                includeScreenshot = preferences.getBoolean("includeScreenshot", false),
                defaultWritingProfile =
                    profileOf(preferences.getString("defaultWritingProfile", null)),
                cleanupLevel =
                    enumOf(preferences.getString("cleanupLevel", null), CleanupStrength.Balanced),
                writingProfiles =
                    (WritingProfile.entries + customProfileIds()).associateWith { profile ->
                        val key = profile.key
                        val default = WritingProfileSettings()
                        WritingProfileSettings(
                            CleanupStrength.entries.firstOrNull {
                                it.name == preferences.getString("${key}Cleanup", null)
                            },
                            enumOf(preferences.getString("${key}Tone", null), default.tone),
                            json.decodeFromString(preferences.getString("${key}Rules", "{}")!!),
                            preferences.getString("${key}Name", "")!!,
                            preferences.getString("${key}OutputLanguage", "")!!,
                        )
                    },
                appRules = list<StoredRule>("appRules").map { it.rule },
                customSystemPromptEnabled =
                    preferences.getBoolean("customSystemPromptEnabled", false),
                customSystemPrompt = preferences.getString("customSystemPrompt", "")!!,
                refinementRules = list("refinementRules"),
                buttonLayout =
                    enumOf(
                        preferences.getString("buttonLayout", null),
                        ButtonLayout.RefinedPrimary,
                    ),
                panelSize = enumOf(preferences.getString("panelSize", null), PanelSize.Full),
                autoCheckUpdates = preferences.getBoolean("autoCheckUpdates", true),
                updateChannel =
                    enumOf(preferences.getString("updateChannel", null), UpdateChannel.Stable),
                updateCheckMinutes = updateCheckMinutes,
                // Only a unit the interval is a whole number of, or 5 minutes would read "0 days".
                updateCheckUnit =
                    preferences
                        .getString("updateCheckUnit", null)
                        ?.let { name -> IntervalUnit.entries.firstOrNull { it.name == name } }
                        ?.takeIf { updateCheckMinutes % it.minutes == 0 },
                history = history(),
                correctionLearningEnabled = correctionLearningEnabled(),
                learnedCorrections = loadCorrections().learned,
            )
            // So no profile switches a rule that is gone, and no app rule names a profile that is.
            .withRefinementRules()
            .withWritingProfiles()
    }

    /** Just [SpeecherSettings.history], read without loading the rest. */
    fun history(): HistorySettings {
        upgrade()
        val default = HistorySettings()
        return HistorySettings(
            enumOf(preferences.getString("historyKeeps", null), default.keeps),
            preferences.getInt("historyTextDays", default.textDays).coerceAtLeast(0),
            preferences.getInt("historyAudioDays", default.audioDays).coerceAtLeast(-1),
        )
    }

    fun save(settings: SpeecherSettings) {
        val deletedProfiles = customProfileIds() - settings.writingProfiles.keys
        // In memory at once and on disk soon after, as this runs on the main thread per keystroke.
        preferences.edit {
            deletedProfiles.forEach { profile ->
                profileFields.keys.forEach { field -> remove("${profile.key}$field") }
            }
            putString("transcription", settings.transcriptionProvider.name)
            putBoolean("refinement", settings.refinementEnabled)
            putString("refinementProvider", settings.refinementProvider.name)
            putBoolean("transcribePass", settings.transcribePassEnabled)
            putString("speechEndpointUrl", settings.speechEndpoint.baseUrl)
            putString("speechEndpointPath", settings.speechEndpoint.path)
            putString("speechEndpointModel", settings.speechEndpoint.model)
            putString("cloudSpeech", json.encodeToString(settings.cloudSpeechChoices))
            putString("spokenLanguage", settings.spokenLanguage)
            Provider.entries.forEach { provider ->
                val choice = settings.refinement(provider)
                putString("${provider.name}RefinementModel", choice.model)
                putString("${provider.name}RefinementEffort", choice.effort)
            }
            putString("openAiSpeed", settings.chatGptSpeed.name)
            putBoolean("anthropicFastMode", settings.claudeFastMode)
            putList("vocabulary", settings.vocabulary)
            putList("replacements", settings.replacements)
            putBoolean("chipDockOnMic", settings.chipDockOnMic)
            settings.chipOffsetX?.let { putInt("chipOffsetX", it) } ?: remove("chipOffsetX")
            settings.chipOffsetY?.let { putInt("chipOffsetY", it) } ?: remove("chipOffsetY")
            putBoolean("keepScreenOn", settings.keepScreenOn)
            putBoolean("pauseMedia", settings.pauseMedia)
            putBoolean("vibrationEnabled", settings.vibrationEnabled)
            putBoolean("transcriptionPreviewEnabled", settings.transcriptionPreviewEnabled)
            putBoolean("refinementPreviewEnabled", settings.refinementPreviewEnabled)
            putBoolean("useTargetContext", settings.useTargetContext)
            putBoolean("includeScreenText", settings.includeScreenText)
            putBoolean("includeScreenshot", settings.includeScreenshot)
            putString("defaultWritingProfile", settings.defaultWritingProfile.key)
            putString("cleanupLevel", settings.cleanupLevel.name)
            settings.writingProfiles.forEach { (profile, choice) ->
                profileFields.forEach { (field, value) ->
                    // A built-in profile's name is the app's, never stored.
                    if (field != NAME_FIELD || !profile.isBuiltIn)
                        putString("${profile.key}$field", value(choice))
                }
            }
            putList("customProfiles", settings.writingProfiles.keys.filterNot { it.isBuiltIn })
            putList("appRules", settings.appRules.map(::StoredRule))
            putBoolean("customSystemPromptEnabled", settings.customSystemPromptEnabled)
            putString("customSystemPrompt", settings.customSystemPrompt)
            putList("refinementRules", settings.refinementRules)
            putString("buttonLayout", settings.buttonLayout.name)
            putString("panelSize", settings.panelSize.name)
            putBoolean("autoCheckUpdates", settings.autoCheckUpdates)
            putString("updateChannel", settings.updateChannel.name)
            putInt("updateCheckMinutes", settings.updateCheckMinutes)
            settings.updateCheckUnit?.let { putString("updateCheckUnit", it.name) }
                ?: remove("updateCheckUnit")
            putString("historyKeeps", settings.history.keeps.name)
            putInt("historyTextDays", settings.history.textDays)
            putInt("historyAudioDays", settings.history.audioDays)
            putBoolean("correctionLearning", settings.correctionLearningEnabled)
            putInt("version", VERSION)
        }
    }

    /**
     * Calls [onChange] on the main thread whenever a setting is stored, by this store or another,
     * until [lifecycle] is destroyed. The dictation engine stores use counts while a screen of the
     * app may be open beside the target, and that screen saving the copy it loaded earlier would
     * wipe them.
     */
    fun observe(lifecycle: Lifecycle, onChange: () -> Unit) {
        // Preferences report each key a save changed; one call covers them all, before the next
        // frame is drawn.
        val main = Handler(Looper.getMainLooper())
        var waiting = false
        val listener = OnSharedPreferenceChangeListener { _, _ ->
            if (!waiting) {
                waiting = true
                main.postAtFrontOfQueue {
                    waiting = false
                    onChange()
                }
            }
        }
        // Preferences hold a listener weakly; the lifecycle observer keeps this one.
        preferences.registerOnSharedPreferenceChangeListener(listener)
        lifecycle.addObserver(
            object : DefaultLifecycleObserver {
                override fun onDestroy(owner: LifecycleOwner) =
                    preferences.unregisterOnSharedPreferenceChangeListener(listener)
            },
        )
    }

    /**
     * Counts a use of each word [text] contains, as the desktop does for every dictation it
     * delivers. Writes only the vocabulary, leaving every other setting as stored.
     */
    fun recordVocabularyUsage(text: String, nowMs: Long = System.currentTimeMillis()) {
        val words = loadVocabulary()
        val used = withUsage(words, text, nowMs)
        if (used != words) preferences.edit { putList("vocabulary", normalizedVocabulary(used)) }
    }

    /**
     * Learns from [evidence] of an edit in the app [applicationId], unless learning is off. Writes
     * only the vocabulary, the corrections and the edits waiting to be seen again, leaving every
     * other setting as stored.
     */
    fun recordCorrection(
        evidence: CorrectionEvidence,
        applicationId: String,
        nowMs: Long = System.currentTimeMillis(),
    ) {
        if (!correctionLearningEnabled()) return
        val corrections = loadCorrections()
        val next = withEvidence(corrections, evidence, applicationId, nowMs)
        if (next != corrections)
            preferences.edit {
                putList("vocabulary", next.vocabulary)
                putList("learnedCorrections", next.learned)
                putList("correctionEvidence", next.pending)
            }
    }

    /**
     * Applies [edit] to the stored learned corrections, newest first, rather than to a copy a
     * screen loaded earlier, which may lack an edit counted since.
     */
    fun editCorrections(edit: (List<LearnedCorrection>) -> List<LearnedCorrection>) {
        val learned = loadCorrections().learned
        preferences.edit { putList("learnedCorrections", edit(learned)) }
    }

    /**
     * Removes the newest thing learned: a vocabulary word, or a replacement an earlier release
     * learned. The desktop's undoLastCorrection.
     */
    fun undoLastCorrection() {
        val (vocabulary, learned) = loadCorrections()
        val word = vocabulary.filter { it.isLearned }.maxByOrNull { it.createdAtMs }
        // Newest first: its time is when the edit was first seen, not when it was learned.
        val replacement = learned.firstOrNull()
        preferences.edit {
            if (replacement != null && (word == null || replacement.createdAtMs > word.createdAtMs))
                putList("learnedCorrections", learned - replacement)
            else if (word != null) putList("vocabulary", vocabulary - word)
        }
    }

    /** Just [SpeecherSettings.correctionLearningEnabled], read without loading the rest. */
    fun correctionLearningEnabled(): Boolean = preferences.getBoolean("correctionLearning", true)

    /**
     * Keeps what settings from an earlier release meant, once. Before version 2 the chip was placed
     * by the corner of a 52 x 36 dp window, now 56 x 48 dp with the same pill centred, so a saved
     * offset moves up and left by half the difference to keep the pill put. Before version 3
     * refinement took prose rather than rules; see [migrateRules]. Before version 4 every profile
     * had its own cleanup level, and a rule that set only an app type left the profile to the
     * built-in rules; see [migrateCleanupLevel] and [RecognitionRule.catalogPicksProfile]. Before
     * version 5 there was only Keep insights, which promised never text or audio, so an install
     * that has any settings keeps stats, or nothing where insights were off, until the person
     * chooses more. History's thread and the screens' both come here first.
     */
    private fun upgrade() {
        synchronized(UPGRADE) { upgradeOnce() }
    }

    private fun upgradeOnce() {
        val version = preferences.getInt("version", 1)
        if (version >= VERSION) return
        val density = context.resources.displayMetrics.density
        preferences.edit(commit = true) {
            if (
                version < 2 &&
                    preferences.contains("chipOffsetX") &&
                    preferences.contains("chipOffsetY")
            ) {
                putInt(
                    "chipOffsetX",
                    preferences.getInt("chipOffsetX", 0) - (2 * density).roundToInt(),
                )
                putInt(
                    "chipOffsetY",
                    preferences.getInt("chipOffsetY", 0) - (6 * density).roundToInt(),
                )
            }
            if (version < 3) migrateRules()
            // With the first thing written, which is what makes an install look old.
            if (!preferences.contains("historyKeeps")) {
                val keeps =
                    when {
                        preferences.all.isEmpty() -> HistorySettings().keeps
                        preferences.getBoolean("insightsEnabled", true) -> HistoryKeep.Stats
                        else -> HistoryKeep.Nothing
                    }
                putString("historyKeeps", keeps.name)
            }
            putInt("version", maxOf(version, 3))
        }
        // Apart, to read the levels migrateRules stored.
        preferences.edit(commit = true) {
            if (version < 4) {
                migrateCleanupLevel()
                putList(
                    "appRules",
                    list<StoredRule>("appRules").map {
                        it.copy(
                            catalogPicksProfile = it.category.isNotEmpty() && it.profile.isEmpty(),
                        )
                    },
                )
            }
            putInt("version", VERSION)
        }
    }

    /**
     * Makes the Other profile's level the default, or Medium for None, and has each profile at that
     * level follow it, so no profile's level changes. The desktop's migrateCleanupLevel.
     */
    private fun SharedPreferences.Editor.migrateCleanupLevel() {
        // A default already stored, by a later release before a downgrade, is the person's own.
        if (preferences.contains("cleanupLevel")) return
        // Until now a missing or unknown level read as Medium.
        fun stored(profile: WritingProfile) =
            enumOf(
                preferences.getString("${profile.key}Cleanup", null),
                CleanupStrength.Balanced,
            )
        val level =
            stored(WritingProfile.Other).takeIf { it in defaultCleanupLevels }
                ?: CleanupStrength.Balanced
        (WritingProfile.entries + customProfileIds()).forEach { profile ->
            val own = stored(profile).takeIf { it != level }
            putString("${profile.key}Cleanup", own?.name.orEmpty())
        }
        putString("cleanupLevel", level.name)
    }

    /**
     * Turns the refinement prose an earlier release kept into rules, as the desktop's migrateRules
     * does, in this order:
     * 1. the global instructions, when not blank: "Instructions for every profile", on in every
     *    profile;
     * 2. each Writing Profile's instructions that are not blank, in stored order: "<profile>
     *    instructions", on in that profile;
     * 3. each custom tone: "<name> tone", telling refinement to write in it, on in each profile
     *    that chose it, which already has no tone;
     * 4. each custom cleanup level: its name and instructions, on in each profile that chose it,
     *    which then has the level's base, or Light for one based on Custom only.
     *
     * A name already taken gets " 2", " 3" and so on. The retired keys stay, unwritten, so an
     * earlier release still reads them.
     */
    private fun SharedPreferences.Editor.migrateRules() {
        // Rules already saved, by a later release before a downgrade, are the person's own.
        if (preferences.contains("refinementRules")) return
        val rules = mutableListOf<RefinementRule>()
        val switches = mutableMapOf<WritingProfile, Map<String, Boolean>>()
        // The id names what the rule came from, as the desktop's does, so an import of the
        // computer's migrated rules replaces these instead of adding copies.
        fun addRule(
            source: String,
            name: String,
            instruction: String,
            everyProfile: Boolean = false,
        ): String {
            val taken = rules.map { it.id }
            val id = "custom_rule_$source".takeIf { it !in taken } ?: newRuleId(taken)
            val free =
                (sequenceOf(name.trim()) +
                        generateSequence(2) { it + 1 }.map { "${name.trim()} $it" })
                    .first { candidate ->
                        rules.none { it.name.equals(candidate, ignoreCase = true) }
                    }
            rules += RefinementRule(id, free, instruction.trim(), everyProfile)
            return id
        }
        fun switchOn(profile: WritingProfile, id: String) {
            switches[profile] = switches[profile].orEmpty() + (id to true)
        }
        val profiles = WritingProfile.entries + customProfileIds()
        fun choosing(field: String, id: String) = profiles.filter {
            preferences.getString("${it.key}$field", null) == id
        }

        val global = preferences.getString("additionalInstructions", "")!!
        if (global.isNotBlank())
            addRule("every_profile", "Instructions for every profile", global, true)
        profiles.forEach { profile ->
            val instructions = preferences.getString("${profile.key}Instructions", "")!!
            if (instructions.isNotBlank()) {
                val label =
                    builtInProfileLabels[profile]
                        ?: preferences.getString("${profile.key}Name", "")!!.trim()
                switchOn(
                    profile,
                    addRule("${profile.id}_instructions", "$label instructions", instructions),
                )
            }
        }
        list<RetiredTone>("customTones").forEach { tone ->
            val name = tone.name.trim()
            val id =
                addRule(
                    tone.id,
                    "$name tone",
                    "Write in this tone: $name. ${tone.instruction.trim()}",
                )
            choosing("CustomTone", tone.id).forEach { switchOn(it, id) }
        }
        list<RetiredLevel>("customCleanupLevels").forEach { level ->
            val id = addRule(level.id, level.name, level.instructions)
            val base =
                if (level.base == "CustomOnly") CleanupStrength.LightCleanup
                else enumOf(level.base, CleanupStrength.Balanced)
            choosing("CustomCleanup", level.id).forEach {
                switchOn(it, id)
                putString("${it.key}Cleanup", base.name)
            }
        }

        if (rules.isEmpty()) return
        putList("refinementRules", rules)
        switches.forEach { (profile, on) ->
            putString("${profile.key}Rules", json.encodeToString(on))
        }
    }

    private fun loadVocabulary(): List<VocabularyWord> =
        json
            .parseToJsonElement(preferences.getString("vocabulary", "[]")!!)
            .jsonArray
            .map {
                // Earlier releases stored each word as its bare term.
                if (it is JsonPrimitive) VocabularyWord(it.content)
                else json.decodeFromJsonElement(it)
            }
            .let(::normalizedVocabulary)

    /**
     * The desktop's CorrectionSettingsCodec, with its keys; an entry missing its text is dropped.
     */
    private fun loadCorrections(): Corrections =
        Corrections(
            loadVocabulary(),
            list<LearnedCorrection>("learnedCorrections").filter {
                it.id.isNotEmpty() && it.original.isNotBlank() && it.corrected.isNotBlank()
            },
            list<PendingCorrection>("correctionEvidence").filter {
                it.original.isNotEmpty() && it.corrected.isNotEmpty() && it.count > 0
            },
        )

    private fun customProfileIds(): List<WritingProfile> = list("customProfiles")

    private inline fun <reified T> list(key: String): List<T> =
        json.decodeFromString(preferences.getString(key, "[]")!!)

    private inline fun <reified T> SharedPreferences.Editor.putList(key: String, items: List<T>) {
        putString(key, json.encodeToString(items))
    }

    private fun loadRefinement(provider: Provider): RefinementChoice {
        val default = provider.defaultRefinement
        val model = preferences.getString("${provider.name}RefinementModel", default.model)!!
        return RefinementChoice(
            // A stored choice follows its model's replacement in the picker.
            replacedModels[model] ?: model,
            preferences.getString("${provider.name}RefinementEffort", default.effort)!!,
        )
    }

    private companion object {
        const val NO_OFFSET = Int.MIN_VALUE
        const val VERSION = 5

        /** Held while one of the process's stores upgrades the settings they share. */
        val UPGRADE = Any()
        const val NAME_FIELD = "Name"
        /** What save stores of each Writing Profile, under its key prefix plus the field's name. */
        val profileFields: Map<String, (WritingProfileSettings) -> String?> =
            mapOf(
                // Blank follows the default level.
                "Cleanup" to { it.cleanupStrength?.name.orEmpty() },
                "Tone" to { it.tone.name },
                "Rules" to { json.encodeToString(it.rules) },
                NAME_FIELD to { it.name },
                "OutputLanguage" to { it.outputLanguage },
            )

        /**
         * Every key stays in what is stored, so an earlier release reads it back. Keys it doesn't
         * know are skipped and an enum constant it doesn't know loads as the property's default, so
         * what a later release stored still loads.
         */
        val json = Json {
            encodeDefaults = true
            ignoreUnknownKeys = true
            coerceInputValues = true
        }
        val replacedModels =
            mapOf(
                "claude-sonnet-5" to "claude-sonnet-5-5",
                "gpt-6-sol" to "gpt-6.1-sol",
                "claude-haiku-4-5" to "claude-haiku-5-5",
                "claude-haiku-4-5-20251001" to "claude-haiku-5-5",
            )
    }
}

/** A [RecognitionRule] as stored, with an empty id for no app type or no profile. */
@Serializable
private data class StoredRule(
    val match: String,
    val category: String,
    val profile: String,
    val catalogPicksProfile: Boolean = false,
) {
    constructor(
        rule: RecognitionRule,
    ) : this(
        rule.match,
        rule.category?.id.orEmpty(),
        rule.profile?.id.orEmpty(),
        rule.catalogPicksProfile,
    )

    val rule: RecognitionRule
        get() =
            RecognitionRule(
                match,
                AppCategory.entries.firstOrNull { it.id == category },
                profile.takeIf(String::isNotEmpty)?.let(::WritingProfile),
                catalogPicksProfile,
            )
}

/** A custom tone as releases before version 3 stored it, read only to migrate it. */
@Serializable
private data class RetiredTone(val id: String, val name: String, val instruction: String)

/**
 * A custom cleanup level as releases before version 3 stored it, with its base by enum name, read
 * only to migrate it.
 */
@Serializable
private data class RetiredLevel(
    val id: String,
    val name: String,
    val base: String,
    val instructions: String,
)

/**
 * The preference key prefix of a profile. The built-ins keep the enum constant names earlier
 * releases stored them under; a custom profile uses its id.
 */
private val WritingProfile.key: String
    get() = builtInKeys[this] ?: id

private val builtInKeys =
    mapOf(
        WritingProfile.Work to "Work",
        WritingProfile.Email to "Email",
        WritingProfile.Personal to "Personal",
        WritingProfile.AiCoding to "AiCoding",
        WritingProfile.Other to "Other",
    )

/** The profile a stored key names, or Other for none. */
private fun profileOf(key: String?): WritingProfile =
    builtInKeys.entries.firstOrNull { it.value == key }?.key
        ?: key?.takeIf { it.startsWith("custom_") }?.let(::WritingProfile)
        ?: WritingProfile.Other

/** The constant [name] names, or [default] when it is missing or a later release renamed it. */
private inline fun <reified E : Enum<E>> enumOf(name: String?, default: E): E =
    enumEntries<E>().firstOrNull { it.name == name } ?: default
