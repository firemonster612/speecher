package app.speecher.android.ui

import androidx.compose.animation.AnimatedContent
import androidx.compose.animation.SizeTransform
import androidx.compose.animation.fadeIn
import androidx.compose.animation.fadeOut
import androidx.compose.animation.slideInVertically
import androidx.compose.animation.slideOutVertically
import androidx.compose.animation.togetherWith
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.IntrinsicSize
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.fillMaxHeight
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.padding
import androidx.compose.material3.Card
import androidx.compose.material3.CardDefaults
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.saveable.rememberSaveable
import androidx.compose.runtime.setValue
import androidx.compose.ui.Modifier
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.text.TextStyle
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.tooling.preview.PreviewLightDark
import androidx.compose.ui.unit.IntOffset
import androidx.compose.ui.unit.dp
import app.speecher.android.R
import app.speecher.android.dictation.DictationRecord
import app.speecher.android.dictation.InsightTile
import app.speecher.android.dictation.InsightsRange
import app.speecher.android.dictation.insightTiles
import app.speecher.android.dictation.summarize
import app.speecher.android.history.HistoryKeep
import app.speecher.android.history.HistorySettings
import app.speecher.android.settings.SpeecherSettings
import java.time.LocalDate
import java.time.LocalDateTime

/**
 * The stats kept of inserted dictations, for a chosen period. Keeping and clearing them is on the
 * Privacy page, which [onOpenPrivacy] opens.
 */
@Composable
fun InsightsPage(
    records: List<DictationRecord>,
    settings: SpeecherSettings,
    onOpenPrivacy: () -> Unit,
    onBack: () -> Unit,
    today: LocalDate = LocalDate.now(),
) {
    SpeecherScreen("Insights", onBack) {
        when {
            !settings.insightsEnabled ->
                EmptyState(
                    R.drawable.ic_insights,
                    "Insights are off",
                    "Speecher isn't recording new dictation. History you already have stays on " +
                        "this phone until you clear it.",
                )
            records.isEmpty() ->
                EmptyState(
                    R.drawable.ic_insights,
                    "No insights yet",
                    "Your stats appear here after your next dictation. They're stored only on " +
                        "this phone and never sent to the cloud.",
                )
            else -> Stats(records, today)
        }
        RowGroup {
            SettingRow(
                "Privacy and data",
                "Turn insights on or off, or clear their history.",
                leading = { RowIcon(R.drawable.ic_privacy, IconTone.Secondary) },
                onClick = onOpenPrivacy,
            )
        }
    }
}

/** The periods as the choice names them; the heading under it gives the chosen one in full. */
private val shortRanges =
    mapOf(
        InsightsRange.Last7Days to "7 days",
        InsightsRange.Last30Days to "30 days",
        InsightsRange.ThisYear to "Year",
        InsightsRange.AllTime to "All",
    )

@Composable
private fun Stats(records: List<DictationRecord>, today: LocalDate) {
    var range by rememberSaveable { mutableStateOf(InsightsRange.Last30Days) }
    val (words, dictations, audio, pace) = insightTiles(summarize(records, range, today))
    val colors = MaterialTheme.colorScheme
    val type = MaterialTheme.typography
    ConnectedChoice(shortRanges, range, Modifier.padding(horizontal = 16.dp)) { range = it }
    Section(range.label)
    Column(Modifier.padding(horizontal = 16.dp), Arrangement.spacedBy(8.dp)) {
        Tile(
            words,
            colors.primaryContainer,
            type.displayLarge.copy(fontWeight = FontWeight.SemiBold),
            Modifier.fillMaxWidth(),
        )
        Row(Modifier.height(IntrinsicSize.Min), Arrangement.spacedBy(8.dp)) {
            listOf(dictations, audio).forEach {
                Tile(
                    it,
                    colors.surfaceBright,
                    type.displaySmall,
                    Modifier.weight(1f).fillMaxHeight(),
                )
            }
        }
        Tile(pace, colors.secondaryContainer, type.displaySmall, Modifier.fillMaxWidth())
    }
    Note("Insights are stored only on this phone and are never sent to the cloud.")
}

/** One stat, whose [figure] slides to its new value when the period changes. */
@Composable
private fun Tile(tile: InsightTile, container: Color, figure: TextStyle, modifier: Modifier) {
    val slide = MaterialTheme.motionScheme.defaultSpatialSpec<IntOffset>()
    val fade = MaterialTheme.motionScheme.defaultEffectsSpec<Float>()
    Card(
        modifier,
        shape = MaterialTheme.shapes.extraLarge,
        colors = CardDefaults.cardColors(containerColor = container),
    ) {
        Column(Modifier.padding(20.dp), Arrangement.spacedBy(4.dp)) {
            Text(tile.title, style = MaterialTheme.typography.titleSmall)
            AnimatedContent(
                tile,
                Modifier.fillMaxWidth(),
                transitionSpec = {
                    slideInVertically(slide) { it / 4 } + fadeIn(fade) togetherWith
                        slideOutVertically(slide) { -it / 4 } + fadeOut(fade) using
                        SizeTransform(clip = false)
                },
            ) { shown ->
                Column {
                    Figure(shown, figure)
                    shown.lines.forEach { Text(it, style = MaterialTheme.typography.bodySmall) }
                }
            }
        }
    }
}

/** A stat's number in [style], with its unit small beside it. */
@Composable
internal fun Figure(tile: InsightTile, style: TextStyle) {
    Row {
        Text(tile.value, Modifier.alignByBaseline(), style = style)
        if (tile.unit.isNotEmpty()) {
            Text(
                tile.unit,
                Modifier.alignByBaseline().padding(start = 4.dp),
                style = MaterialTheme.typography.bodyMedium,
            )
        }
    }
}

internal val previewToday = LocalDate.of(2026, 10, 5)

internal val previewRecords =
    listOf(
        DictationRecord(LocalDateTime.of(2026, 10, 5, 9, 12), 42_000, 118, "Messages", "personal"),
        DictationRecord(LocalDateTime.of(2026, 10, 4, 18, 40), 95_000, 241, "Gmail", "email"),
        DictationRecord(LocalDateTime.of(2026, 10, 2, 11, 5), 61_000, 160, "Slack", "work"),
        DictationRecord(LocalDateTime.of(2026, 9, 25, 8, 30), 120_000, 300, "Gmail", "email"),
    )

@Composable
private fun InsightsPreview(records: List<DictationRecord>, enabled: Boolean = true) =
    SpeecherTheme {
        InsightsPage(
            records,
            SpeecherSettings(
                history = HistorySettings(if (enabled) HistoryKeep.Stats else HistoryKeep.Nothing),
            ),
            {},
            {},
            previewToday,
        )
    }

@PreviewLightDark @Composable internal fun InsightsStatsPreview() = InsightsPreview(previewRecords)

@PreviewLightDark @Composable internal fun InsightsEmptyPreview() = InsightsPreview(emptyList())

@PreviewLightDark
@Composable
internal fun InsightsOffPreview() = InsightsPreview(previewRecords, enabled = false)
