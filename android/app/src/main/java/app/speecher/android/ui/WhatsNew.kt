package app.speecher.android.ui

import androidx.compose.animation.Crossfade
import androidx.compose.foundation.background
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.ColumnScope
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.material3.Button
import androidx.compose.material3.ExperimentalMaterial3ExpressiveApi
import androidx.compose.material3.LoadingIndicator
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.semantics.contentDescription
import androidx.compose.ui.semantics.heading
import androidx.compose.ui.semantics.semantics
import androidx.compose.ui.tooling.preview.PreviewLightDark
import androidx.compose.ui.unit.dp
import app.speecher.android.R
import app.speecher.android.update.AndroidRelease
import app.speecher.android.update.versionDisplay

internal enum class NoteKind {
    Heading,
    Bullet,
    Text,
}

internal data class NoteLine(val kind: NoteKind, val text: String)

/**
 * Release notes Markdown as the page shows it: headings, bullets and paragraphs, with hard-wrapped
 * lines joined onto the bullet or paragraph they continue.
 */
internal fun noteLines(markdown: String): List<NoteLine> {
    val lines = mutableListOf<NoteLine>()
    var continues = false
    for (raw in markdown.lines()) {
        val line = raw.trim()
        val last = lines.lastOrNull()
        when {
            line.isEmpty() -> continues = false
            line.startsWith("#") -> lines += NoteLine(NoteKind.Heading, line.trimStart('#').trim())
            line.startsWith("- ") || line.startsWith("* ") ->
                lines += NoteLine(NoteKind.Bullet, line.drop(2))
            continues && last != null && last.kind != NoteKind.Heading ->
                lines[lines.lastIndex] = last.copy(text = "${last.text} $line")
            else -> lines += NoteLine(NoteKind.Text, line)
        }
        if (line.isNotEmpty()) continues = true
    }
    return lines
}

/**
 * Release notes for the installed version and those since the last one seen, a card each; null
 * while they load. [onViewReleases] adds a link to every release, for a build without notes of its
 * own.
 */
@Composable
fun WhatsNewPage(
    notes: Result<List<AndroidRelease>>?,
    onRetry: () -> Unit,
    onBack: () -> Unit,
    onViewReleases: (() -> Unit)? = null,
) {
    SpeecherScreen("What's New", onBack) {
        val fade = MaterialTheme.motionScheme.defaultEffectsSpec<Float>()
        Crossfade(notes, animationSpec = fade) { shown ->
            Column(Modifier.fillMaxWidth()) {
                when {
                    shown == null -> Loading()
                    shown.isFailure -> {
                        EmptyState(
                            R.drawable.ic_error,
                            "Couldn't load the release notes",
                            "Check your connection and try again.",
                        )
                        Button(onRetry, Modifier.align(Alignment.CenterHorizontally)) {
                            Text("Try again")
                        }
                    }
                    else -> Releases(shown.getOrThrow(), onViewReleases)
                }
            }
        }
    }
}

@OptIn(ExperimentalMaterial3ExpressiveApi::class)
@Composable
private fun ColumnScope.Loading() {
    LoadingIndicator(
        Modifier.align(Alignment.CenterHorizontally).padding(48.dp).size(64.dp).semantics {
            contentDescription = "Loading release notes"
        },
    )
}

@Composable
private fun Releases(releases: List<AndroidRelease>, onViewReleases: (() -> Unit)?) {
    if (releases.isEmpty()) Note("No release notes for this version yet.")
    releases.forEach { release ->
        RowGroup("Speecher ${versionDisplay(release.version)}") {
            Column(
                Modifier.fillMaxWidth()
                    .background(MaterialTheme.colorScheme.surfaceBright)
                    .padding(16.dp),
                Arrangement.spacedBy(8.dp),
            ) {
                noteLines(release.notes).forEach { NoteRow(it) }
            }
        }
    }
    if (onViewReleases != null) {
        RowGroup { SettingRow("View releases", onClick = onViewReleases) }
    }
}

@Composable
private fun NoteRow(line: NoteLine) {
    when (line.kind) {
        NoteKind.Heading ->
            Text(
                line.text,
                Modifier.padding(top = 4.dp).semantics { heading() },
                style = MaterialTheme.typography.titleMedium,
            )
        NoteKind.Bullet ->
            Row {
                Text("•", Modifier.padding(end = 8.dp))
                Text(line.text)
            }
        NoteKind.Text -> Text(line.text)
    }
}

@PreviewLightDark
@Composable
internal fun WhatsNewPreview() = WhatsNewPreview(onViewReleases = null)

/** On a Nightly Build: the newest Stable Release's notes, and a link to every release. */
@PreviewLightDark
@Composable
internal fun WhatsNewNightlyPreview() = WhatsNewPreview(onViewReleases = {})

@Composable
private fun WhatsNewPreview(onViewReleases: (() -> Unit)?) = SpeecherTheme {
    WhatsNewPage(
        Result.success(
            listOf(
                AndroidRelease(
                    "0.3.0",
                    """
                    ## Added

                    - Check for updates from Settings, see the download's progress, and read
                      these notes after an update.
                    - A Nightly update channel with a build of every push to master.

                    ## Fixed

                    - An update no longer installs in the middle of a dictation.
                    """
                        .trimIndent(),
                    "",
                    null,
                ),
            ),
        ),
        {},
        {},
        onViewReleases,
    )
}

@PreviewLightDark
@Composable
internal fun WhatsNewFailedPreview() = SpeecherTheme {
    WhatsNewPage(Result.failure(IllegalStateException("offline")), {}, {})
}
