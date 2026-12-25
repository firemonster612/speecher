package app.speecher.android.ui

import android.content.res.Configuration
import android.graphics.Color.TRANSPARENT
import android.os.Bundle
import android.widget.ImageView
import androidx.activity.ComponentActivity
import androidx.activity.SystemBarStyle
import androidx.activity.compose.setContent
import androidx.activity.enableEdgeToEdge
import androidx.compose.foundation.background
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.imePadding
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.layout.statusBarsPadding
import androidx.compose.foundation.shape.CircleShape
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.CompositionLocalProvider
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.remember
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.focus.FocusRequester
import androidx.compose.ui.focus.focusRequester
import androidx.compose.ui.graphics.toArgb
import androidx.compose.ui.platform.LocalConfiguration
import androidx.compose.ui.platform.LocalDensity
import androidx.compose.ui.unit.dp
import androidx.compose.ui.viewinterop.AndroidView
import app.speecher.android.R
import app.speecher.android.dictation.FailureReason
import app.speecher.android.dictation.ListeningNotice
import app.speecher.android.provider.CleanupProvider
import app.speecher.android.provider.SpeechProvider
import app.speecher.android.settings.PanelSize
import app.speecher.protocol.ProviderFailureKind
import app.speecher.protocol.cloudSpeechService

private val bottom: (@Composable () -> Unit) -> @Composable () -> Unit = { content ->
    { Box(Modifier.fillMaxSize(), contentAlignment = Alignment.BottomCenter) { content() } }
}

/**
 * Focuses a field so the real keyboard comes up, then docks the chip where the overlay puts it: 16
 * px left of the keyboard's right edge and 16 px above its top (m2-spike-findings, spike 1).
 */
@Composable
private fun ChipOverKeyboard() {
    val focus = remember { FocusRequester() }
    LaunchedEffect(Unit) { focus.requestFocus() }
    Box(Modifier.fillMaxSize().imePadding()) {
        Box(Modifier.statusBarsPadding().padding(16.dp)) {
            PracticeField(Modifier.focusRequester(focus))
        }
        DictationChip(
            {},
            {},
            { _, _ -> },
            Modifier.align(Alignment.BottomEnd).padding(with(LocalDensity.current) { 16.toDp() }),
        )
    }
}

/**
 * The adaptive launcher icon as the launcher masks it, and its monochrome layer as themed icons
 * tint it.
 */
@Composable
private fun LauncherIcons() {
    val tint = MaterialTheme.colorScheme.onSecondaryContainer.toArgb()
    val themedBackground = MaterialTheme.colorScheme.secondaryContainer
    Row(
        Modifier.fillMaxSize(),
        horizontalArrangement = Arrangement.SpaceEvenly,
        verticalAlignment = Alignment.CenterVertically,
    ) {
        AndroidView(
            { ImageView(it).apply { setImageResource(R.mipmap.ic_launcher) } },
            Modifier.size(96.dp),
        )
        AndroidView(
            {
                ImageView(it).apply {
                    setImageResource(R.drawable.ic_launcher_foreground)
                    setColorFilter(tint)
                }
            },
            Modifier.size(144.dp).clip(CircleShape).background(themedBackground),
        )
    }
}

/** One entry per preview state, keyed by the `state` extra. */
private val states: Map<String, @Composable () -> Unit> =
    mapOf(
        "panel-listening-empty" to bottom { PanelListeningEmptyPreview() },
        "panel-listening" to bottom { PanelListeningPreview() },
        "panel-listening-no-refine" to bottom { PanelListeningNoRefinePreview() },
        "panel-listening-refined-only" to bottom { PanelListeningRefinedOnlyPreview() },
        "panel-compact" to bottom { PanelCompactPreview() },
        "panel-minimized" to bottom { PanelMinimizedPreview() },
        "panel-live-text-off" to bottom { PanelLiveTextOffPreview() },
        "panel-minimized-live-text-off" to bottom { PanelMinimizedLiveTextOffPreview() },
        "panel-reconnecting" to bottom { PanelReconnectingPreview() },
        "panel-not-hearing" to bottom { PanelNoticePreview(ListeningNotice.NotHearing) },
        "panel-only-recording" to bottom { PanelNoticePreview() },
        "panel-only-heard" to bottom { PanelNoticePreview(ListeningNotice.OnlyHeard) },
        "panel-microphone-cut-out-compact" to
            bottom { PanelNoticePreview(ListeningNotice.MicrophoneCutOut, PanelSize.Compact) },
        "panel-not-hearing-minimized" to
            bottom { PanelNoticePreview(ListeningNotice.NotHearing, PanelSize.Minimized) },
        "panel-failed-saved" to bottom { PanelFailedSavedPreview() },
        "panel-stopping" to bottom { PanelStoppingPreview() },
        "panel-hears-again" to bottom { PanelHearsAgainPreview() },
        "panel-rest-unsaved" to bottom { PanelHearsAgainPreview(ListeningNotice.RestUnsaved) },
        "panel-transcribing-again" to bottom { PanelTranscribingAgainPreview() },
        "panel-refining" to bottom { PanelRefiningPreview() },
        "panel-refining-refined-only" to bottom { PanelRefiningRefinedOnlyPreview() },
        "panel-refining-edit" to bottom { PanelRefiningEditPreview() },
        "panel-refining-stream" to bottom { PanelRefiningStreamPreview() },
        "panel-refining-live-text-off" to bottom { PanelRefiningLiveTextOffPreview() },
        "panel-failed-microphone" to bottom { PanelFailedMicrophonePreview() },
        "panel-failed-microphone-unavailable" to
            bottom { PanelFailedPreview(FailureReason.MicrophoneUnavailable) },
        "panel-failed-network-live-text-off" to bottom { PanelFailedNetworkLiveTextOffPreview() },
        "panel-failed-spoken-language" to bottom { PanelFailedSpokenLanguagePreview() },
        "panel-failed-commit" to bottom { PanelFailedPreview(FailureReason.Commit, heard = true) },
        "panel-failed-local-network" to
            bottom { PanelFailedPreview(FailureReason.LocalNetworkDenied) },
        "panel-failed-edit-cleanup" to
            bottom {
                PanelFailedPreview(
                    FailureReason.Cleanup(CleanupProvider.Claude, ProviderFailureKind.Server),
                    heard = true,
                    editsSelection = true,
                )
            },
        "panel-failed-edit-no-cleanup" to
            bottom {
                PanelFailedPreview(
                    FailureReason.SelectionNeedsCleanup,
                    heard = true,
                    editsSelection = true,
                )
            },
        "panel-failed-edit-selection-changed" to
            bottom {
                PanelFailedPreview(
                    FailureReason.SelectionChanged,
                    heard = true,
                    editsSelection = true,
                )
            },
    ) +
        // Every way a provider can fail as the panel words it, for speech with nothing heard
        // yet and for cleanup with the words kept.
        ProviderFailureKind.entries
            .filter { it != ProviderFailureKind.Cancelled }
            .flatMap { kind ->
                val name = kind.name.lowercase()
                listOf(
                    "panel-failed-speech-$name" to
                        bottom {
                            PanelFailedPreview(FailureReason.Speech(SpeechProvider.ChatGpt, kind))
                        },
                    "panel-failed-cleanup-$name" to
                        bottom {
                            PanelFailedPreview(
                                FailureReason.Cleanup(CleanupProvider.Claude, kind),
                                heard = true,
                            )
                        },
                )
            } +
        // A server of the person's own: the two failures its settings fix, and one it doesn't.
        listOf(
                ProviderFailureKind.Authentication,
                ProviderFailureKind.Unavailable,
                ProviderFailureKind.Network,
            )
            .associate { kind ->
                "panel-failed-server-${kind.name.lowercase()}" to
                    bottom {
                        PanelFailedPreview(FailureReason.Speech(SpeechProvider.Endpoint, kind))
                    }
            } +
        mapOf(
            "panel-failed-service-toolong" to
                bottom {
                    PanelFailedPreview(
                        FailureReason.Speech(
                            SpeechProvider.Cloud(cloudSpeechService("gemini")!!),
                            ProviderFailureKind.TooLong,
                        ),
                    )
                },
            "chip" to { ChipOverKeyboard() },
            "save-position-pill" to { SavePositionPillPreview() },
            "launcher-icon" to { LauncherIcons() },
            "home-ready" to { HomeReadyPreview() },
            "home-pending" to { HomeSetupPendingPreview() },
            "home-latest-transcript" to { HomeLatestTranscriptPreview() },
            "home-update-available" to { HomeUpdateAvailablePreview() },
            "home-update-downloading" to { HomeUpdateDownloadingPreview() },
            "home-update-waiting" to { HomeUpdateWaitingPreview() },
            "home-update-failed" to { HomeUpdateFailedPreview() },
            "home-whats-new" to { HomeWhatsNewPreview() },
            "whats-new" to { WhatsNewPreview() },
            "whats-new-failed" to { WhatsNewFailedPreview() },
            "whats-new-nightly" to { WhatsNewNightlyPreview() },
            "home-update-stable-replacement" to { HomeUpdateStableReplacementPreview() },
            "home-update-installing" to { HomeUpdateInstallingPreview() },
            "sign-in-steps" to { SignInStepsPreview() },
            "onboarding-fresh" to { OnboardingFreshPreview() },
            "onboarding-partway" to { OnboardingPartwayPreview() },
            "onboarding-done" to { OnboardingDonePreview() },
            "onboarding-server" to { OnboardingServerPreview() },
            "home-server" to { HomeServerPreview() },
            "settings" to { SettingsPreview() },
            "settings-signed-out" to { SettingsSignedOutPreview() },
            "settings-server" to { SettingsServerPreview() },
            "settings-transcription-server" to { SettingsTranscriptionServerPreview() },
            "settings-refinement" to { SettingsRefinementPreview() },
            "settings-refinement-ultrafast" to { SettingsRefinementUltrafastPreview() },
            "settings-vocabulary" to { SettingsVocabularyPreview() },
            "settings-replacements" to { SettingsReplacementsPreview() },
            "settings-replacements-empty" to { SettingsReplacementsEmptyPreview() },
            "settings-dictation-panel" to { SettingsDictationPanelPreview() },
            "settings-vocabulary-empty" to { SettingsVocabularyEmptyPreview() },
            "settings-profiles" to { SettingsProfilesPreview() },
            "microphone-test-detected" to { MicrophoneTestDetectedPreview() },
            "microphone-test-silent" to { MicrophoneTestSilentPreview() },
            "microphone-test-no-access" to { MicrophoneTestNoAccessPreview() },
            "insights" to { InsightsStatsPreview() },
            "insights-empty" to { InsightsEmptyPreview() },
            "insights-off" to { InsightsOffPreview() },
            "custom-update-interval" to { CustomIntervalDialogPreview() },
            "button-layouts" to { ButtonLayoutPickerPreview() },
            "panel-sizes" to { PanelSizePickerPreview() },
            "restricted-settings-illustrations" to { RestrictedSettingsIllustrationsPreview() },
            "home-session-ended" to { HomeSessionEndedPreview() },
            "writing" to { WritingPreview() },
            "profile-changed" to { ProfileChangedPreview() },
            "profile-custom" to { ProfileCustomPreview() },
            "app-rules" to { AppRulesPreview() },
            "your-rules" to { YourRulesPreview() },
            "your-rules-empty" to { YourRulesEmptyPreview() },
            "cleanup-context" to { CleanupContextPreview() },
            "custom-prompt" to { CustomPromptPreview() },
            "accounts" to { AccountsPreview() },
            "settings-transcription" to { SettingsTranscriptionPreview() },
            "settings-transcription-services" to { SettingsTranscriptionServicesPreview() },
            "add-speech-service" to { AddSpeechServicePreview() },
            "speech-service-new" to { SpeechServiceNewPreview() },
            "speech-service-in-use" to { SpeechServiceInUsePreview() },
            "speech-service-key-refused" to { SpeechServiceKeyRefusedPreview() },
            "speech-service-address" to { SpeechServiceAddressPreview() },
            "settings-transcription-language" to { SettingsTranscriptionLanguagePreview() },
            "settings-refinement-off" to { SettingsRefinementOffPreview() },
            "settings-dictation-button" to { SettingsDictationButtonPreview() },
            "settings-dictation-button-off" to { SettingsDictationButtonOffPreview() },
            "button-position" to { ButtonPositionPreview() },
            "settings-audio" to { SettingsAudioPreview() },
            "settings-vocabulary-long" to { SettingsVocabularyLongPreview() },
            "settings-corrections" to { SettingsCorrectionsPreview() },
            "settings-corrections-chip-off" to { SettingsCorrectionsChipOffPreview() },
            "about" to { AboutPreview() },
            "about-available" to { AboutAvailablePreview() },
            "about-downloading" to { AboutDownloadingPreview() },
            "about-check-failed" to { AboutCheckFailedPreview() },
            "history" to { HistoryListPreview() },
            "history-trying-again" to { HistoryTryingPreview() },
            "history-search" to { HistorySearchPreview() },
            "history-no-match" to { HistoryNoMatchPreview() },
            "history-broken" to { HistoryBrokenPreview() },
            "history-empty" to { HistoryEmptyPreview() },
            "history-stats-only" to { HistoryStatsOnlyPreview() },
            "history-off" to { HistoryOffPreview() },
            "history-filter" to { HistoryFilterPreview() },
            "history-entry" to { HistoryEntryPreview() },
            "history-entry-unfinished" to { HistoryEntryUnfinishedPreview() },
            "history-entry-too-long" to { HistoryEntryTooLongPreview() },
            "history-entry-trying-again" to { HistoryEntryTryingPreview() },
            "home-unfinished" to { HomeUnfinishedPreview() },
            "privacy" to { PrivacyPreview() },
            "privacy-audio" to { PrivacyAudioPreview() },
            "privacy-clear-fails" to { PrivacyClearFailsPreview() },
            "privacy-delete-kept" to { DeleteKeptDialogPreview() },
            "clear-history" to { ClearHistoryPreview() },
            "history-deleted" to { TabsPreview() },
            "onboarding-signing-in" to { OnboardingSigningInPreview() },
            "import-fetching" to { ComputerImportFetchingPreview() },
            "import-fetched" to { ComputerImportFetchedPreview() },
            "import-failed" to { ComputerImportFailedPreview() },
        )

/**
 * Debug builds only. Shows one preview state full screen so it can be screenshotted on a device:
 * `am start -n app.speecher.android/.ui.PreviewGalleryActivity --es state panel-listening --ez dark
 * true`.
 */
class PreviewGalleryActivity : ComponentActivity() {
    override fun onCreate(savedInstanceState: Bundle?) {
        val name = intent.getStringExtra("state")
        val dark = intent.getBooleanExtra("dark", false)
        val bars =
            if (dark) SystemBarStyle.dark(TRANSPARENT)
            else SystemBarStyle.light(TRANSPARENT, TRANSPARENT)
        enableEdgeToEdge(bars, bars)
        super.onCreate(savedInstanceState)
        setContent {
            val night =
                if (dark) Configuration.UI_MODE_NIGHT_YES else Configuration.UI_MODE_NIGHT_NO
            val config =
                Configuration(LocalConfiguration.current).apply {
                    uiMode = (uiMode and Configuration.UI_MODE_NIGHT_MASK.inv()) or night
                }
            CompositionLocalProvider(LocalConfiguration provides config) {
                SpeecherTheme {
                    Box(Modifier.fillMaxSize().background(MaterialTheme.colorScheme.background)) {
                        states[name]?.invoke()
                            ?: Text(
                                states.keys.joinToString("\n"),
                                Modifier.statusBarsPadding().padding(16.dp),
                            )
                    }
                }
            }
        }
    }
}
