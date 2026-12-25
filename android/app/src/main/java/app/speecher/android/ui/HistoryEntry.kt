package app.speecher.android.ui

import android.content.Intent
import android.media.AudioAttributes
import android.media.MediaPlayer
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.ColumnScope
import androidx.compose.foundation.layout.FlowRow
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.text.selection.SelectionContainer
import androidx.compose.foundation.verticalScroll
import androidx.compose.material3.ButtonDefaults
import androidx.compose.material3.Card
import androidx.compose.material3.CardDefaults
import androidx.compose.material3.FilledTonalButton
import androidx.compose.material3.Icon
import androidx.compose.material3.IconButton
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.saveable.rememberSaveable
import androidx.compose.runtime.setValue
import androidx.compose.ui.Modifier
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.res.painterResource
import androidx.compose.ui.tooling.preview.PreviewLightDark
import androidx.compose.ui.unit.dp
import androidx.lifecycle.compose.LifecycleStartEffect
import androidx.lifecycle.compose.collectAsStateWithLifecycle
import app.speecher.android.R
import app.speecher.android.dictation.clockText
import app.speecher.android.history.HistoryEntry
import app.speecher.android.history.HistoryKeep
import app.speecher.android.history.HistoryOutcome
import app.speecher.android.history.HistoryStore
import app.speecher.android.settings.SpeecherSettings
import java.io.File
import java.io.IOException
import java.time.LocalDate
import kotlinx.coroutines.delay

/**
 * Entry [id] in full. The page closes itself once that is deleted, or where a restored one was
 * meanwhile.
 */
@Composable
internal fun HistoryEntryHome(
    id: Long,
    history: HistoryStore,
    settings: SpeecherSettings,
    actions: EntryActions,
    onDelete: (Long) -> Unit,
    onClose: () -> Unit,
) {
    // A list, so that one that is gone differs from one not read yet.
    val found by
        remember(id) { history.observe(emptyList()) { listOfNotNull(entry(id)) } }
            .collectAsStateWithLifecycle(null)
    var shown by remember { mutableStateOf<HistoryEntry?>(null) }
    LaunchedEffect(found) {
        val entries = found ?: return@LaunchedEffect
        // The last of it stays while the page slides away.
        if (entries.isEmpty()) onClose() else shown = entries.single()
    }
    val entry = shown ?: return
    HistoryEntryPage(
        entry,
        entry.audio?.let(history::audioFile),
        settings,
        actions,
        { onDelete(id) },
        onClose,
    )
}

/** The whole text of [entry], as inserted or as spoken, and what can be done with it. */
@Composable
internal fun HistoryEntryPage(
    entry: HistoryEntry,
    audio: File?,
    settings: SpeecherSettings,
    actions: EntryActions,
    onDelete: () -> Unit,
    onBack: () -> Unit,
    today: LocalDate = LocalDate.now(),
) {
    val words = rememberDateWords()
    val at = entry.stats.finishedAt
    val time = "${words.day(at.toLocalDate(), today)} ${words.time(at)}"
    PageWithDelete(entry.stats.app, onDelete, onBack) {
        if (entry.outcome == HistoryOutcome.Unfinished) {
            RowGroup {
                SettingRow(
                    NOT_TRANSCRIBED,
                    leading = { RowIcon(R.drawable.ic_error, IconTone.Error) },
                    supportingContent = {
                        UnfinishedDetail(
                            entry,
                            entryDetail(entry, time, settings, app = null),
                            actions,
                        )
                    },
                )
            }
            Actions(null, audio, entry.stats.audioMillis)
            return@PageWithDelete
        }
        val refined = entry.text
        val spoken = entry.rawText
        var asSpoken by rememberSaveable { mutableStateOf(false) }
        if (refined != null && spoken != null && refined != spoken) {
            ConnectedChoice(
                mapOf(false to "Refined", true to "As spoken"),
                asSpoken,
                Modifier.padding(horizontal = 16.dp, vertical = 8.dp),
            ) {
                asSpoken = it
            }
        }
        val text = if (asSpoken) spoken else refined
        if (text != null) {
            Card(
                Modifier.padding(horizontal = 16.dp, vertical = 8.dp),
                shape = MaterialTheme.shapes.large,
                colors =
                    CardDefaults.cardColors(
                        containerColor = MaterialTheme.colorScheme.surfaceBright,
                    ),
            ) {
                SelectionContainer {
                    Text(text, Modifier.padding(16.dp), style = MaterialTheme.typography.bodyLarge)
                }
            }
        }
        Actions(text, audio, entry.stats.audioMillis)
        Note(
            "${count(entry.stats.words, "word", "words")} · ${entryDetail(entry, time, settings, app = null)}",
        )
    }
}

@Composable
private fun PageWithDelete(
    title: String,
    onDelete: () -> Unit,
    onBack: () -> Unit,
    content: @Composable ColumnScope.() -> Unit,
) {
    PageFrame(
        title,
        onBack,
        actions = {
            IconButton(onDelete) {
                Icon(painterResource(R.drawable.ic_delete), contentDescription = "Delete")
            }
        },
    ) { padding ->
        Column(
            Modifier.fillMaxSize().verticalScroll(rememberScrollState()).padding(padding),
            content = content,
        )
    }
}

/** Copy and Share for [text], and Play for [audio], each while there is one. */
@Composable
private fun Actions(text: String?, audio: File?, audioMillis: Long) {
    FlowRow(
        Modifier.padding(horizontal = 16.dp, vertical = 8.dp),
        Arrangement.spacedBy(8.dp),
    ) {
        if (text != null) {
            val context = LocalContext.current
            val copy = rememberCopy(text)
            ActionButton(
                if (copy.copied) R.drawable.ic_check else R.drawable.ic_copy,
                if (copy.copied) "Copied" else "Copy",
                copy.copy,
            )
            ActionButton(R.drawable.ic_share, "Share") {
                val send = Intent(Intent.ACTION_SEND).setType("text/plain")
                context.startActivity(
                    Intent.createChooser(send.putExtra(Intent.EXTRA_TEXT, text), null),
                )
            }
        }
        if (audio != null) PlayButton(audio, audioMillis)
    }
}

@Composable
private fun ActionButton(icon: Int, label: String, onClick: () -> Unit) {
    FilledTonalButton(onClick, contentPadding = ButtonDefaults.ButtonWithIconContentPadding) {
        Icon(
            painterResource(icon),
            contentDescription = null,
            Modifier.padding(end = ButtonDefaults.IconSpacing).size(ButtonDefaults.IconSize),
        )
        Text(label)
    }
}

/** Plays [audio], with its length, or stops it, with how far it is. */
@Composable
private fun PlayButton(audio: File, audioMillis: Long) {
    val playback = remember(audio) { Playback(audio) }
    LifecycleStartEffect(playback) { onStopOrDispose { playback.stop() } }
    LaunchedEffect(playback.playing) {
        while (playback.playing) {
            playback.update()
            delay(200)
        }
    }
    if (playback.playing)
        ActionButton(R.drawable.ic_stop, clockText(playback.position), playback::stop)
    else ActionButton(R.drawable.ic_play, "Play ${clockText(audioMillis)}", playback::start)
}

/** Plays one file at a time, on the main thread. */
private class Playback(private val file: File) {
    private var player: MediaPlayer? = null
    var playing by mutableStateOf(false)
        private set

    var position by mutableStateOf(0L)
        private set

    fun start() {
        val player = MediaPlayer()
        this.player = player
        playing = true
        player.setAudioAttributes(
            AudioAttributes.Builder()
                .setUsage(AudioAttributes.USAGE_MEDIA)
                .setContentType(AudioAttributes.CONTENT_TYPE_SPEECH)
                .build(),
        )
        player.setOnPreparedListener(MediaPlayer::start)
        player.setOnCompletionListener { stop() }
        player.setOnErrorListener { _, _, _ ->
            stop()
            true
        }
        try {
            player.setDataSource(file.path)
            player.prepareAsync()
        } catch (_: IOException) {
            // Retention took it in the meantime.
            stop()
        }
    }

    fun update() {
        position = player?.takeIf { it.isPlaying }?.currentPosition?.toLong() ?: 0
    }

    fun stop() {
        player?.release()
        player = null
        playing = false
        position = 0
    }
}

@Composable
private fun EntryPreview(entry: HistoryEntry, audio: File? = null, trying: Set<Long> = emptySet()) =
    SpeecherTheme {
        HistoryEntryPage(
            entry,
            audio,
            SpeecherSettings(),
            EntryActions(trying, speech = "groq"),
            {},
            {},
            previewToday,
        )
    }

@PreviewLightDark
@Composable
internal fun HistoryEntryPreview() =
    EntryPreview(
        previewTranscripts.first().copy(kept = HistoryKeep.TextAndAudio, audio = "1.wav"),
        File("1.wav"),
    )

@PreviewLightDark
@Composable
internal fun HistoryEntryUnfinishedPreview() = EntryPreview(previewTranscripts[1], File("2.wav"))

/** The speech service chosen takes no recording this long. */
@PreviewLightDark
@Composable
internal fun HistoryEntryTooLongPreview() =
    EntryPreview(
        previewTranscripts[1].copy(
            problem = "That recording is too long for Groq. Choose another speech service.",
            tooLongFor = setOf("groq"),
        ),
        File("2.wav"),
    )

@PreviewLightDark
@Composable
internal fun HistoryEntryTryingPreview() =
    EntryPreview(previewTranscripts[1], File("2.wav"), setOf(2))
