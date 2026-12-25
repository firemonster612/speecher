package app.speecher.android.dictation

import app.speecher.protocol.WAV_HEADER_BYTES
import app.speecher.protocol.wavHeaderPcm16Mono
import java.io.ByteArrayInputStream
import java.io.ByteArrayOutputStream
import java.io.File
import java.io.IOException
import java.io.InputStream
import java.io.RandomAccessFile
import java.io.SequenceInputStream

/** What becomes of a [Recording], for History to follow. */
sealed interface RecordingEvent {
    /** Its first audio is on disk. */
    data object Started : RecordingEvent

    /**
     * The words never came out, because of [problem]; null when there is nothing to say of it. It
     * is longer than the speech service [tooLongFor] takes, when that is set.
     */
    data class Saved(
        val audioMillis: Long,
        val problem: String?,
        val tooLongFor: String? = null,
    ) : RecordingEvent

    /** Nobody wants it, and its file is gone. */
    data object Dropped : RecordingEvent
}

/**
 * The safety copy of one dictation: everything its microphone heard, 16 kHz mono PCM16, written to
 * the WAV [file] as it is heard, so it survives the process dying at any point. What the disk no
 * longer takes stays in memory, so the panel can still try again with all of it.
 */
class Recording(private val file: File, private val onEvent: (RecordingEvent) -> Unit) {
    private var output: RandomAccessFile? = null
    /** The audio [file] holds, and what came after the disk refused some. */
    private var writtenBytes = 0L
    private val unwritten = ByteArrayOutputStream()
    private var closed = false
    private var saved = false
    private var refused = false

    val bytes: Long
        @Synchronized get() = writtenBytes + unwritten.size()

    /** History has all of it, so nothing is lost with this copy. */
    val isSafe: Boolean
        @Synchronized get() = saved && !refused && unwritten.size() == 0

    @Synchronized
    fun hear(pcm: ByteArray) {
        if (closed) return
        if (unwritten.size() > 0 || !write(pcm)) unwritten.write(pcm)
    }

    private fun write(pcm: ByteArray): Boolean {
        val first = output == null
        try {
            val output =
                output
                    ?: RandomAccessFile(file.apply { parentFile?.mkdirs() }, "rw").also {
                        output = it
                        it.write(wavHeaderPcm16Mono(0, RATE_HZ))
                    }
            output.write(pcm)
            writtenBytes += pcm.size
        } catch (_: IOException) {
            // A chunk cut short is whole in memory.
            try {
                output?.setLength(WAV_HEADER_BYTES + writtenBytes)
            } catch (_: IOException) {}
            return false
        }
        if (first) onEvent(RecordingEvent.Started)
        return true
    }

    /** All of the audio, once it is [close]d or as far as it is heard. */
    @Synchronized
    fun audio(): InputStream {
        val heard = ByteArrayInputStream(unwritten.toByteArray())
        return if (writtenBytes == 0L) heard else SequenceInputStream(recordedAudio(file), heard)
    }

    /** Ends the file, whose words may still go out. */
    @Synchronized
    fun close() {
        if (closed) return
        closed = true
        // Should that fail, the audio is there all the same, without its length in the header.
        try {
            output?.close()
            if (writtenBytes > 0) mendRecording(file)
        } catch (_: IOException) {}
    }

    /**
     * Leaves the recording to History because of [problem]. The panel can still transcribe it, and
     * save it again with another problem.
     */
    @Synchronized
    fun save(problem: String?, tooLongFor: String? = null) {
        close()
        if (writtenBytes == 0L) return
        saved = true
        val cutShort = "Only part of it could be written to disk."
        onEvent(
            RecordingEvent.Saved(
                writtenBytes / PCM_BYTES_PER_MILLI,
                if (unwritten.size() == 0) problem
                else listOfNotNull(problem, cutShort).joinToString(" "),
                tooLongFor,
            ),
        )
    }

    /** Deletes it, unless History has it. */
    @Synchronized
    fun drop() {
        if (!saved) erase()
    }

    /** Deletes it, from History too. */
    @Synchronized
    fun erase() {
        close()
        saved = false
        unwritten.reset()
        if (writtenBytes == 0L) return
        writtenBytes = 0
        file.delete()
        onEvent(RecordingEvent.Dropped)
    }

    /** History couldn't write its entry. */
    @Synchronized
    fun refuse() {
        refused = true
    }
}

/** The audio of a recording's WAV [file], without its header. */
fun recordedAudio(file: File): InputStream =
    file.inputStream().apply { channel.position(WAV_HEADER_BYTES.toLong()) }

/**
 * Writes the length of the audio into the header of the WAV [file], which lacks it until the
 * recording ends, so that players read it however it was cut off. Returns how long the audio is.
 */
fun mendRecording(file: File): Long {
    val bytes = file.length() - WAV_HEADER_BYTES
    if (bytes <= 0) return 0
    RandomAccessFile(file, "rw").use { it.write(wavHeaderPcm16Mono(bytes.toInt(), RATE_HZ)) }
    return bytes / PCM_BYTES_PER_MILLI
}

private const val RATE_HZ = 16_000

/** 16 kHz mono PCM16, as the microphone captures it. */
const val PCM_BYTES_PER_MILLI = 16 * 2
