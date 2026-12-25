package app.speecher.android.dictation

import app.speecher.protocol.SpeechAudio
import app.speecher.protocol.WAV_HEADER_BYTES
import app.speecher.protocol.wavHeaderPcm16Mono
import java.io.File
import java.io.IOException
import java.io.InputStream
import java.io.RandomAccessFile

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

    /** The panel is done with the dictation, so what it saved is History's now. */
    data object LetGo : RecordingEvent
}

/**
 * Everything one dictation's microphone heard, 16 kHz mono PCM16, for the speech service to hear
 * again. It is written to the WAV [file] as it is heard, so it survives the process dying, as far
 * as [secrecy] allows; what is said into a password field is only ever in memory.
 */
class Recording(
    private val file: File,
    private val secrecy: FieldSecrecy,
    private val onEvent: (RecordingEvent) -> Unit,
) {
    private val sound =
        SpeechAudio(file, wavHeaderPcm16Mono(0, RATE_HZ), mayWrite = secrecy::mayKeep)
    private var started = false
    private var closed = false
    private var saved = false

    val secret: Boolean
        get() = secrecy.secret

    val bytes: Long
        @Synchronized get() = sound.bytes

    /** All of it is in the file, once the microphone is off. */
    val isOnDisk: Boolean
        @Synchronized get() = sound.writtenBytes == sound.bytes

    /** History has all of it, so nothing is lost with this copy. */
    val isSafe: Boolean
        @Synchronized get() = saved && isOnDisk

    @Synchronized
    fun hear(pcm: ByteArray) {
        if (closed) return
        sound.add(pcm)
        announce()
    }

    /** The microphone is off, so all of it is of the fields seen so far. */
    @Synchronized
    fun settle() {
        sound.settle()
        announce()
    }

    private fun announce() {
        if (started || sound.writtenBytes == 0L) return
        started = true
        onEvent(RecordingEvent.Started)
    }

    /** At most [most] bytes of the audio, from byte [from] on. */
    @Synchronized fun read(from: Long, most: Int): ByteArray = sound.read(from, most)

    /** All of the audio, once it is [close]d or as far as it is heard. */
    @Synchronized fun audio(): InputStream = sound.open()

    /** Ends the recording, whose words may still go out. */
    @Synchronized
    fun close() {
        closed = true
        settle()
        sound.close()
        // Should that fail, the audio is there all the same, without its length in the header.
        try {
            if (started) mendRecording(file)
        } catch (_: IOException) {}
    }

    /**
     * Leaves the recording to History because of [problem], as far as it is on disk. The panel can
     * still transcribe all of it, and save it again with another problem.
     */
    @Synchronized
    fun save(problem: String?, tooLongFor: String? = null) {
        close()
        if (!started) return
        saved = true
        val missing =
            when {
                isOnDisk -> null
                secrecy.secret -> "What you said into a password field isn't saved."
                else -> "Only part of it could be written to disk."
            }
        onEvent(
            RecordingEvent.Saved(
                sound.writtenBytes / PCM_BYTES_PER_MILLI,
                listOfNotNull(problem, missing).joinToString(" ").ifEmpty { null },
                tooLongFor,
            ),
        )
    }

    /** Deletes its file, as the words are in, whether or not History can be told. */
    @Synchronized
    fun erase() {
        closed = true
        sound.delete()
    }

    /** Deletes it, unless History has it. */
    @Synchronized
    fun drop() {
        if (saved) return
        erase()
        if (started) onEvent(RecordingEvent.Dropped)
        started = false
    }

    /** The panel does nothing more with it. */
    @Synchronized fun letGo() = onEvent(RecordingEvent.LetGo)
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
