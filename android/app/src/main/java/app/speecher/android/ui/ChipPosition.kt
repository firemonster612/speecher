package app.speecher.android.ui

import androidx.compose.foundation.background
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.BoxWithConstraints
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.fillMaxHeight
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.offset
import androidx.compose.foundation.layout.padding
import androidx.compose.material3.Button
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.OutlinedButton
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableIntStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.saveable.rememberSaveable
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.platform.LocalDensity
import androidx.compose.ui.tooling.preview.PreviewLightDark
import androidx.compose.ui.unit.IntOffset
import androidx.compose.ui.unit.dp
import kotlin.math.roundToInt

/** Rows of a phone keyboard as their keys' widths, ten to a full row. */
private val KeyRows =
    listOf(
        List(10) { 1f },
        List(9) { 1f },
        listOf(1.5f) + List(7) { 1f } + 1.5f,
        listOf(1.5f, 1f, 5f, 1f, 1.5f),
    )

/**
 * Places the dictation button for when it isn't docked on the mic key. The sketch stands in for the
 * keyboard, as wide as the real one. The saved position is the chip's top-left as a pixel offset
 * from the sketch's bottom-right corner, the same anchor the overlay uses on the real keyboard.
 * [onDock] goes back to the mic key instead.
 */
@Composable
fun ButtonPositionPage(
    offsetX: Int?,
    offsetY: Int?,
    onSave: (Int, Int) -> Unit,
    onDock: () -> Unit,
    onBack: () -> Unit,
) {
    val density = LocalDensity.current
    val chipWidth = with(density) { ChipSize.width.roundToPx() }
    val chipHeight = with(density) { ChipSize.height.roundToPx() }
    val margin = with(density) { ChipMargin.roundToPx() }
    // With nothing saved, start where the overlay's fallback corner puts it.
    var x by rememberSaveable { mutableIntStateOf(offsetX ?: -(chipWidth + margin)) }
    var y by rememberSaveable { mutableIntStateOf(offsetY ?: -(chipHeight + margin)) }
    var startX by remember { mutableIntStateOf(0) }
    var startY by remember { mutableIntStateOf(0) }
    SpeecherScreen("Button position", onBack) {
        Note("Drag the dictation button to where it should sit on your keyboard.")
        // Room above the keyboard too, since the button may sit just over it.
        BoxWithConstraints(Modifier.fillMaxWidth().height(364.dp)) {
            val width = constraints.maxWidth
            val height = constraints.maxHeight
            KeyboardSketch(Modifier.align(Alignment.BottomCenter).fillMaxWidth().height(300.dp))
            DictationChip(
                onTap = {},
                onDragStart = {
                    startX = x
                    startY = y
                },
                onDrag = { dx, dy ->
                    x = (startX + dx.roundToInt()).coerceIn(-width, -chipWidth)
                    y = (startY + dy.roundToInt()).coerceIn(-height, -chipHeight)
                },
                Modifier.offset { IntOffset(width + x, height + y) },
            )
        }
        Column(Modifier.padding(16.dp), Arrangement.spacedBy(8.dp)) {
            Button({ onSave(x, y) }, Modifier.fillMaxWidth()) { Text("Save position") }
            OutlinedButton(onDock, Modifier.fillMaxWidth()) { Text("Use the keyboard's mic key") }
        }
    }
}

/** A keyboard's keys, under the strip of suggestions most keyboards have. */
@Composable
private fun KeyboardSketch(modifier: Modifier) {
    val colors = MaterialTheme.colorScheme
    Column(
        modifier
            .background(colors.surfaceContainerHigh)
            .padding(start = 4.dp, end = 4.dp, top = 48.dp, bottom = 8.dp),
        Arrangement.spacedBy(8.dp),
        Alignment.CenterHorizontally,
    ) {
        KeyRows.forEach { keys ->
            Row(
                Modifier.weight(1f).fillMaxWidth(keys.sum() / 10),
                Arrangement.spacedBy(6.dp),
            ) {
                keys.forEach {
                    Box(
                        Modifier.weight(it)
                            .fillMaxHeight()
                            .background(colors.surfaceBright, MaterialTheme.shapes.small),
                    )
                }
            }
        }
    }
}

@PreviewLightDark
@Composable
internal fun ButtonPositionPreview() = SpeecherTheme {
    ButtonPositionPage(null, null, { _, _ -> }, {}, {})
}
