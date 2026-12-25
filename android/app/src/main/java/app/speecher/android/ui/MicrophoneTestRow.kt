package app.speecher.android.ui

import androidx.compose.animation.Crossfade
import androidx.compose.animation.animateColorAsState
import androidx.compose.animation.animateContentSize
import androidx.compose.animation.core.animateFloatAsState
import androidx.compose.foundation.Canvas
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.height
import androidx.compose.material3.FilledTonalButton
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.DisposableEffect
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.geometry.CornerRadius
import androidx.compose.ui.geometry.Offset
import androidx.compose.ui.geometry.Size
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.semantics.ProgressBarRangeInfo
import androidx.compose.ui.semantics.contentDescription
import androidx.compose.ui.semantics.progressBarRangeInfo
import androidx.compose.ui.semantics.semantics
import androidx.compose.ui.tooling.preview.PreviewLightDark
import androidx.compose.ui.unit.dp
import androidx.lifecycle.Lifecycle
import androidx.lifecycle.compose.LifecycleEventEffect
import app.speecher.android.dictation.Microphone
import kotlinx.coroutines.delay

/** A microphone test that stops when its screen goes away or the app leaves the foreground. */
@Composable
private fun rememberMicrophoneTest(
    capture: (() -> Boolean, (ByteArray, Float) -> Unit) -> Unit,
): MicrophoneTest {
    val test = remember { MicrophoneTest(capture) }
    DisposableEffect(test) { onDispose(test::stop) }
    LifecycleEventEffect(Lifecycle.Event.ON_STOP) { test.stop() }
    return test
}

@Composable
private fun rememberMicrophoneTest(): MicrophoneTest {
    val context = LocalContext.current.applicationContext
    // A microphone per run: a stopped run's capture may still be closing its recorder.
    return rememberMicrophoneTest { shouldContinue, onAudio ->
        Microphone(context).capture(shouldContinue, onAudio)
    }
}

@Composable
internal fun MicrophoneTestRow(test: MicrophoneTest = rememberMicrophoneTest()) {
    SettingRow("Test microphone", supportingContent = { MicrophoneTestControls(test) })
}

/** What the test has found, or how to use it, over a level meter beside its button. */
@Composable
internal fun MicrophoneTestControls(test: MicrophoneTest = rememberMicrophoneTest()) {
    Column(verticalArrangement = Arrangement.spacedBy(8.dp)) {
        StatusText(
            test.status ?: "Speak and watch the level to check that the microphone hears you.",
        )
        Row(
            horizontalArrangement = Arrangement.spacedBy(16.dp),
            verticalAlignment = Alignment.CenterVertically,
        ) {
            LevelMeter(test, Modifier.weight(1f))
            FilledTonalButton(test::toggle) {
                Text(if (test.running) "Stop test" else "Start test")
            }
        }
    }
}

/** A result that fades from one [text] to the next, making room for a longer one. */
@Composable
internal fun StatusText(text: String, color: Color = MaterialTheme.colorScheme.onSurfaceVariant) {
    val motion = MaterialTheme.motionScheme
    Crossfade(
        text,
        Modifier.animateContentSize(motion.defaultEffectsSpec()),
        motion.defaultEffectsSpec(),
    ) {
        Text(it, color = color, style = MaterialTheme.typography.bodyMedium)
    }
}

/** How many bars the meter has on each side of its middle one, and how often they move on. */
private const val METER_REACH = 11
private const val METER_MILLIS = 60L

/**
 * The input level as bars, the newest in the middle and older ones moving out to both sides. They
 * lie flat and still while no test runs.
 */
@Composable
private fun LevelMeter(test: MicrophoneTest, modifier: Modifier = Modifier) {
    val flat = List(METER_REACH + 1) { 0f }
    var heard by remember { mutableStateOf(flat) }
    LaunchedEffect(test.running) {
        while (test.running) {
            heard = listOf(test.level) + heard.dropLast(1)
            delay(METER_MILLIS)
        }
        heard = flat
    }
    val motion = MaterialTheme.motionScheme
    val colors = MaterialTheme.colorScheme
    val color by
        animateColorAsState(
            if (test.running) colors.primary else colors.outlineVariant,
            motion.defaultEffectsSpec(),
        )
    val bars = heard.map { animateFloatAsState(it, motion.fastSpatialSpec()) }
    Canvas(
        modifier.height(48.dp).semantics {
            contentDescription = "Input level"
            progressBarRangeInfo = ProgressBarRangeInfo(test.level, 0f..1f)
        },
    ) {
        // The mark's proportions: bars 7 wide on a 13 step.
        val width = size.width * 7 / (METER_REACH * 2 * 13 + 7)
        val step = width * 13 / 7
        bars.forEachIndexed { distance, bar ->
            val height = width + (size.height - width) * bar.value.coerceIn(0f, 1f)
            listOf(-distance, distance).forEach { place ->
                drawRoundRect(
                    color,
                    center + Offset(place * step - width / 2, -height / 2),
                    Size(width, height),
                    CornerRadius(width / 2),
                )
            }
        }
    }
}

/** The Audio page's row with a test started on [capture], standing in for the microphone. */
@Composable
private fun MicrophoneTestPreview(capture: (() -> Boolean, (ByteArray, Float) -> Unit) -> Unit) =
    SpeecherTheme {
        val test = rememberMicrophoneTest(capture)
        LaunchedEffect(test) { test.start() }
        SpeecherScreen("Sound and microphone", onBack = {}) { RowGroup { MicrophoneTestRow(test) } }
    }

/** Hears [audio] at [level], then keeps the test running until it stops. */
private fun heard(
    audio: ByteArray,
    level: Float,
): (() -> Boolean, (ByteArray, Float) -> Unit) -> Unit = { shouldContinue, onAudio ->
    onAudio(audio, level)
    while (shouldContinue()) Thread.sleep(100)
}

@PreviewLightDark
@Composable
internal fun MicrophoneTestDetectedPreview() =
    MicrophoneTestPreview(heard(ByteArray(3200) { 0x10 }, 0.6f))

@PreviewLightDark
@Composable
internal fun MicrophoneTestSilentPreview() = MicrophoneTestPreview(heard(ByteArray(160_000), 0f))

@PreviewLightDark
@Composable
internal fun MicrophoneTestNoAccessPreview() = MicrophoneTestPreview { _, _ ->
    throw SecurityException()
}
