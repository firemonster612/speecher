package app.speecher.android.ui

import android.content.pm.PackageInstaller
import androidx.compose.animation.AnimatedContent
import androidx.compose.animation.SizeTransform
import androidx.compose.animation.animateColorAsState
import androidx.compose.animation.core.Spring
import androidx.compose.animation.core.animateFloatAsState
import androidx.compose.animation.core.spring
import androidx.compose.animation.fadeIn
import androidx.compose.animation.fadeOut
import androidx.compose.animation.scaleIn
import androidx.compose.animation.togetherWith
import androidx.compose.foundation.background
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.ColumnScope
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.width
import androidx.compose.foundation.shape.CircleShape
import androidx.compose.material3.Button
import androidx.compose.material3.Card
import androidx.compose.material3.CardDefaults
import androidx.compose.material3.LinearWavyProgressIndicator
import androidx.compose.material3.ListItem
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.Text
import androidx.compose.material3.TextButton
import androidx.compose.runtime.Composable
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.saveable.rememberSaveable
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.tooling.preview.PreviewLightDark
import androidx.compose.ui.unit.IntSize
import androidx.compose.ui.unit.dp
import app.speecher.android.R
import app.speecher.android.dictation.DictationRecord
import app.speecher.android.dictation.InsightsRange
import app.speecher.android.dictation.LatestTranscript
import app.speecher.android.dictation.countWords
import app.speecher.android.dictation.insightTiles
import app.speecher.android.dictation.summarize
import app.speecher.android.history.HistoryEntry
import app.speecher.android.history.HistoryKeep
import app.speecher.android.history.HistoryOutcome
import app.speecher.android.provider.Provider
import app.speecher.android.provider.label
import app.speecher.android.provider.providerOrder
import app.speecher.android.provider.resolveSignedIn
import app.speecher.android.provider.resolveSpeech
import app.speecher.android.settings.SpeecherSettings
import app.speecher.android.update.UpdateState
import app.speecher.android.update.installFailure
import java.time.LocalDate

/**
 * The Home tab: whether dictation is ready and what it still needs, any update, a field to try it
 * in, the latest transcript and the last 30 days' figures.
 */
@Composable
fun Home(
    status: SetupStatus,
    settings: SpeecherSettings,
    insights: List<DictationRecord>,
    latest: HistoryEntry?,
    /** What was said last, when History doesn't keep it. */
    inMemory: LatestTranscript?,
    onOpen: (Page) -> Unit,
    onSignIn: (Provider) -> Unit,
    actions: EntryActions = EntryActions(),
    snackbarHost: @Composable () -> Unit = {},
    update: UpdateState? = null,
    onUpdate: () -> Unit = {},
    onDismissUpdate: () -> Unit = {},
    whatsNewVersion: String? = null,
    onOpenWhatsNew: () -> Unit = {},
    onDismissWhatsNew: () -> Unit = {},
    today: LocalDate = LocalDate.now(),
) {
    val fade = MaterialTheme.motionScheme.defaultEffectsSpec<Float>()
    val size = MaterialTheme.motionScheme.defaultEffectsSpec<IntSize>()
    SpeecherScreen("Speecher", onBack = null, snackbarHost = snackbarHost) {
        ReadyCard(status, settings, onOpen, onSignIn)
        // The update comes first, as on the desktop: What's New waits for it to go.
        AnimatedContent(
            update ?: whatsNewVersion,
            Modifier.fillMaxWidth(),
            transitionSpec = {
                fadeIn(fade) + scaleIn(fade, initialScale = 0.92f) togetherWith
                    fadeOut(fade) using
                    SizeTransform { _, _ -> size }
            },
            // One card follows an update through its states, rather than a new one for each.
            contentKey = { if (it is UpdateState) UpdateState::class else it },
        ) { card ->
            when (card) {
                is UpdateState -> UpdateCard(card, onUpdate, onDismissUpdate)
                is String -> WhatsNewCard(card, onOpenWhatsNew, onDismissWhatsNew)
            }
        }
        Section("Try it")
        PracticeField(Modifier.padding(horizontal = 16.dp))
        val entry = latest?.takeIf {
            settings.history.keeps >= HistoryKeep.Text || it.outcome == HistoryOutcome.Unfinished
        }
        val transcript = inMemory?.takeIf { entry == null || it.at > entry.stats.finishedAt }
        Reveal(transcript ?: entry) {
            if (it is LatestTranscript) LatestTranscriptCard(it)
            else if (it is HistoryEntry) LatestCard(it, settings, actions)
        }
        if (settings.insightsEnabled && insights.isNotEmpty())
            Figures(insights, today) { onOpen(Page.Insights) }
        else
            RowGroup {
                SettingRow(
                    "Insights",
                    if (settings.insightsEnabled) "Nothing yet" else "Off",
                    leading = { RowIcon(R.drawable.ic_insights, IconTone.Tertiary) },
                ) {
                    onOpen(Page.Insights)
                }
            }
    }
}

/** Whether dictation is ready, and a row for each thing in its way that opens the fix. */
@Composable
private fun ReadyCard(
    status: SetupStatus,
    settings: SpeecherSettings,
    onOpen: (Page) -> Unit,
    onSignIn: (Provider) -> Unit,
) {
    val account = resolveSpeech(settings.transcriptionProvider, status.signedIn).account
    val ready = status.complete && account !in status.sessionEnded
    val ended = status.signedIn intersect status.sessionEnded
    val colors = MaterialTheme.colorScheme
    val container by
        animateColorAsState(
            if (ready) colors.primaryContainer else colors.surfaceContainerHighest,
            MaterialTheme.motionScheme.defaultEffectsSpec(),
        )
    val content = if (ready) colors.onPrimaryContainer else colors.onSurface
    Card(
        Modifier.fillMaxWidth().padding(horizontal = 16.dp),
        shape = MaterialTheme.shapes.extraLarge,
        colors = CardDefaults.cardColors(containerColor = container, contentColor = content),
    ) {
        Column(Modifier.padding(start = 24.dp, top = 24.dp, end = 24.dp, bottom = 8.dp)) {
            HeroMark(ready, pill = content, bars = container)
            AnimatedContent(ready, Modifier.fillMaxWidth().padding(top = 24.dp)) { isReady ->
                Column {
                    Text(
                        if (isReady) "Ready to dictate" else "Not ready to dictate",
                        style = MaterialTheme.typography.headlineMedium,
                    )
                    if (isReady) {
                        Text(
                            providersText(status, settings),
                            Modifier.padding(top = 4.dp),
                            style = MaterialTheme.typography.bodyMedium,
                        )
                    }
                }
            }
        }
        Reveal(!status.complete || ended.isNotEmpty()) {
            RowGroup {
                FixRow(
                    status.signedIn.isEmpty() && !status.ownServer,
                    "Sign in to one account",
                    R.drawable.ic_account,
                ) {
                    onOpen(Page.Setup)
                }
                providerOrder.forEach { provider ->
                    FixRow(
                        provider in ended,
                        "Sign in to ${provider.label} again",
                        R.drawable.ic_account,
                        "Your session ended.",
                    ) {
                        onSignIn(provider)
                    }
                }
                FixRow(!status.microphoneGranted, "Allow the microphone", R.drawable.ic_mic) {
                    onOpen(Page.Setup)
                }
                FixRow(
                    !status.keyboardEnabled,
                    "Turn on the Speecher keyboard",
                    R.drawable.ic_keyboard,
                ) {
                    onOpen(Page.Setup)
                }
                FixRow(!status.chipEnabled, "Turn on the dictation button", R.drawable.ic_button) {
                    onOpen(Page.Setup)
                }
            }
        }
        Spacer(Modifier.height(16.dp))
    }
}

/** One thing dictation needs, there while it is [missing]. */
@Composable
private fun ColumnScope.FixRow(
    missing: Boolean,
    title: String,
    icon: Int,
    supporting: String? = null,
    onClick: () -> Unit,
) {
    Reveal(missing) {
        SettingRow(
            title,
            supporting,
            leading = { RowIcon(icon, IconTone.Error) },
            onClick = onClick,
        )
    }
}

/** A bar of the mark at rest: as tall as it is wide. */
private const val DOT = 7f / 56f

/** The mark, its bars springing up from dots when dictation is ready. */
@Composable
private fun HeroMark(ready: Boolean, pill: Color, bars: Color) {
    // Saved, so coming back to Home doesn't play it again.
    var grown by rememberSaveable { mutableStateOf(false) }
    LaunchedEffect(ready) { grown = ready }
    val heights = MarkBarHeights.mapIndexed { index, height ->
        // Each bar is a little slower than the one before, so they rise as a wave.
        val rise = spring<Float>(Spring.DampingRatioMediumBouncy, 320f - 60f * index)
        animateFloatAsState(if (grown) height else DOT, rise).value
    }
    MarkBars(heights, bars, Modifier.width(112.dp).background(pill, CircleShape))
}

/**
 * What dictation will actually use: if the chosen provider isn't signed in, it falls back to the
 * connected account, so this names that rather than the raw setting.
 */
private fun providersText(status: SetupStatus, settings: SpeecherSettings): String {
    val speech = resolveSpeech(settings.transcriptionProvider, status.signedIn)
    val transcribing =
        "Transcribing with " + (speech.account?.accountLabel(status.sessionEnded) ?: speech.label)
    if (status.signedIn.isEmpty() || !settings.refinementEnabled) return transcribing
    val refinement = resolveSignedIn(settings.refinementProvider.account, status.signedIn)
    return "$transcribing, cleaning up with ${refinement.accountLabel(status.sessionEnded)}"
}

/** The newest dictation, which opens in History, or what it still needs. */
@Composable
private fun LatestCard(
    latest: HistoryEntry,
    settings: SpeecherSettings,
    actions: EntryActions,
) {
    val unfinished = latest.outcome == HistoryOutcome.Unfinished
    val words = rememberDateWords()
    RowGroup(if (unfinished) "Latest dictation" else "Latest transcript") {
        ListItem(
            { actions.onOpen(latest.id) },
            supportingContent = {
                if (unfinished) {
                    val detail = entryDetail(latest, words.time(latest.stats.finishedAt), settings)
                    UnfinishedDetail(latest, detail, actions)
                } else Text(latestSummary(latest.problem, latest.stats.words, latest.stats.app))
            },
            trailingContent =
                latest.text?.takeUnless { unfinished }?.let { { CopyTranscriptButton(it) } },
            verticalAlignment = Alignment.CenterVertically,
            colors = rowColors(),
        ) {
            Text(
                if (unfinished) NOT_TRANSCRIBED else latest.text.orEmpty(),
                maxLines = 3,
                overflow = TextOverflow.Ellipsis,
            )
        }
    }
}

/** What was said last, which is nowhere else, so there is no page to open. */
@Composable
private fun LatestTranscriptCard(latest: LatestTranscript) {
    RowGroup("Latest transcript") {
        ListItem(
            supportingContent = {
                Text(latestSummary(latest.problem, countWords(latest.text), latest.app))
            },
            trailingContent = { CopyTranscriptButton(latest.text) },
            verticalAlignment = Alignment.CenterVertically,
            colors = rowColors(),
        ) {
            Text(latest.text, maxLines = 3, overflow = TextOverflow.Ellipsis)
        }
    }
}

/** "12 words, Slack", after the [problem] if there was one. */
private fun latestSummary(problem: String?, words: Int, app: String?): String =
    listOfNotNull(problem, listOfNotNull(count(words, "word", "words"), app).joinToString())
        .joinToString(" ")

/** Words, dictations and pace of the last 30 days. */
@Composable
private fun Figures(records: List<DictationRecord>, today: LocalDate, onOpen: () -> Unit) {
    val range = InsightsRange.Last30Days
    val (words, dictations, _, pace) = insightTiles(summarize(records, range, today))
    Section(range.label)
    Card(
        onOpen,
        Modifier.fillMaxWidth().padding(horizontal = 16.dp),
        shape = MaterialTheme.shapes.large,
        colors = CardDefaults.cardColors(containerColor = MaterialTheme.colorScheme.surfaceBright),
    ) {
        Row(Modifier.padding(16.dp), verticalAlignment = Alignment.CenterVertically) {
            Row(Modifier.weight(1f), Arrangement.spacedBy(8.dp)) {
                listOf(words, dictations, pace).forEach {
                    Column(Modifier.weight(1f)) {
                        Figure(it, MaterialTheme.typography.headlineSmall)
                        Text(
                            it.title,
                            style = MaterialTheme.typography.labelMedium,
                            color = MaterialTheme.colorScheme.onSurfaceVariant,
                        )
                    }
                }
            }
            Chevron()
        }
    }
}

/** An update on offer, on its way in, or refused, with what can be done about it. */
@Composable
private fun UpdateCard(state: UpdateState, onUpdate: () -> Unit, onDismiss: () -> Unit) {
    val update = state.update ?: return
    val failed = state is UpdateState.InstallFailed
    HomeCard(
        when (state) {
            is UpdateState.Downloading -> downloadingText(state)
            is UpdateState.WaitingForDictation -> INSTALLING_AFTER_DICTATION
            is UpdateState.Installing -> installingText(state)
            else -> availableText(update)
        },
        if (failed) R.drawable.ic_error else R.drawable.ic_import_file,
        if (failed) IconTone.Error else IconTone.Tertiary,
    ) {
        if (state is UpdateState.InstallFailed) {
            Text(
                state.message,
                Modifier.padding(top = 12.dp),
                style = MaterialTheme.typography.bodyMedium,
                color = MaterialTheme.colorScheme.error,
            )
        }
        if (state is UpdateState.Downloading)
            DownloadProgress(state.percent, Modifier.padding(top = 16.dp))
        if (state is UpdateState.Available || state is UpdateState.InstallFailed) {
            CardActions(
                if (state is UpdateState.InstallFailed) retryCaption(state) else "Update",
                onUpdate,
                onDismiss,
            )
        }
    }
}

/** [percent] is null while the download's size is unknown. */
@Composable
internal fun DownloadProgress(percent: Int?, modifier: Modifier = Modifier) {
    if (percent == null) {
        LinearWavyProgressIndicator(modifier.fillMaxWidth())
        return
    }
    val progress by
        animateFloatAsState(percent / 100f, MaterialTheme.motionScheme.defaultEffectsSpec())
    LinearWavyProgressIndicator({ progress }, modifier.fillMaxWidth())
}

/** After an upgrade, until seen or dismissed, as the desktop's What's New banner. */
@Composable
private fun WhatsNewCard(installedVersion: String, onOpen: () -> Unit, onDismiss: () -> Unit) {
    // The bare number: a nightly's suffix says nothing to someone reading what changed.
    HomeCard(
        "Speecher ${installedVersion.substringBefore('-')} is installed",
        R.drawable.ic_check,
        IconTone.Tertiary,
    ) {
        CardActions("See what's new", onOpen, onDismiss)
    }
}

@Composable
private fun HomeCard(
    title: String,
    icon: Int,
    tone: IconTone,
    content: @Composable ColumnScope.() -> Unit,
) {
    Card(
        Modifier.fillMaxWidth().padding(start = 16.dp, end = 16.dp, top = 16.dp),
        shape = MaterialTheme.shapes.large,
        colors = CardDefaults.cardColors(containerColor = MaterialTheme.colorScheme.surfaceBright),
    ) {
        Column(Modifier.padding(16.dp)) {
            Row(
                horizontalArrangement = Arrangement.spacedBy(16.dp),
                verticalAlignment = Alignment.CenterVertically,
            ) {
                RowIcon(icon, tone)
                Text(title, style = MaterialTheme.typography.titleMedium)
            }
            content()
        }
    }
}

@Composable
private fun ColumnScope.CardActions(action: String, onAction: () -> Unit, onDismiss: () -> Unit) {
    Row(
        Modifier.align(Alignment.End).padding(top = 8.dp),
        horizontalArrangement = Arrangement.spacedBy(8.dp),
    ) {
        TextButton(onDismiss) { Text("Dismiss") }
        Button(onAction) { Text(action) }
    }
}

@Composable
private fun HomePreview(
    status: SetupStatus,
    latest: HistoryEntry? = null,
    settings: SpeecherSettings = SpeecherSettings(),
) = SpeecherTheme {
    Home(status, settings, previewRecords, latest, null, {}, {}, today = previewToday)
}

@PreviewLightDark @Composable internal fun HomeReadyPreview() = HomePreview(previewReady)

@PreviewLightDark
@Composable
internal fun HomeSetupPendingPreview() =
    HomePreview(SetupStatus(setOf(Provider.Claude), true, false, false))

/** Set up, but the only account's session ended. */
@PreviewLightDark
@Composable
internal fun HomeSessionEndedPreview() =
    HomePreview(SetupStatus(setOf(Provider.Claude), true, true, true, setOf(Provider.Claude)))

@PreviewLightDark
@Composable
internal fun HomeLatestTranscriptPreview() = HomePreview(previewReady, previewTranscripts.first())

@PreviewLightDark
@Composable
internal fun HomeUnfinishedPreview() = HomePreview(previewReady, previewTranscripts[1])

/** Home with [update] showing, or the What's New card for none. */
@Composable
private fun HomeUpdatePreview(update: UpdateState?) = SpeecherTheme {
    Home(
        previewReady,
        SpeecherSettings(),
        emptyList(),
        null,
        null,
        {},
        {},
        update = update,
        whatsNewVersion = "0.3.0",
    )
}

@PreviewLightDark
@Composable
internal fun HomeUpdateAvailablePreview() = HomeUpdatePreview(UpdateState.Available(previewUpdate))

@PreviewLightDark
@Composable
internal fun HomeUpdateDownloadingPreview() =
    HomeUpdatePreview(UpdateState.Downloading(previewUpdate, 42))

@PreviewLightDark
@Composable
internal fun HomeUpdateWaitingPreview() =
    HomeUpdatePreview(UpdateState.WaitingForDictation(previewUpdate))

@PreviewLightDark
@Composable
internal fun HomeUpdateInstallingPreview() =
    HomeUpdatePreview(UpdateState.Installing(previewUpdate))

@PreviewLightDark
@Composable
internal fun HomeUpdateStableReplacementPreview() =
    HomeUpdatePreview(
        UpdateState.Available(previewUpdate.copy(version = "0.2.0", replacesNightly = true)),
    )

@PreviewLightDark
@Composable
internal fun HomeUpdateFailedPreview() =
    HomeUpdatePreview(installFailure(previewUpdate, PackageInstaller.STATUS_FAILURE_CONFLICT))

@PreviewLightDark @Composable internal fun HomeWhatsNewPreview() = HomeUpdatePreview(null)

@PreviewLightDark
@Composable
internal fun HomeServerPreview() =
    HomePreview(
        SetupStatus(emptySet(), true, true, true, ownServer = true),
        settings = previewServerSettings,
    )
