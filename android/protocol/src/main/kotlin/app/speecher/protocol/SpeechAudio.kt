package app.speecher.protocol

import java.io.ByteArrayInputStream
import java.io.File
import java.io.IOException
import java.io.InputStream
import java.io.RandomAccessFile
import java.io.SequenceInputStream
import java.util.Collections

/**
 * Audio as it is heard, 16 kHz mono PCM16: in [file], after [header], as far as [mayWrite] allows,
 * and in memory from there on. The latest second always waits in memory, as that is how long it can
 * take to hear that it is being said into a password field; once [mayWrite] says no, it stays
 * there. What the disk refuses stays in memory too, so the audio is always whole. For one thread at
 * a time.
 */
class SpeechAudio(
    private val file: File,
    private val header: ByteArray = ByteArray(0),
    private val mayWrite: () -> Boolean,
) {
    private var output: RandomAccessFile? = null
    private var refused = false
    private val held = ArrayDeque<ByteArray>()
    private var heldBytes = 0

    /** How much of it is in the file. */
    var writtenBytes = 0L
        private set

    val bytes: Long
        get() = writtenBytes + heldBytes

    fun add(pcm: ByteArray) {
        held.add(pcm)
        heldBytes += pcm.size
        write(HELD_BYTES)
    }

    /** Writes the latest second too: nothing more is being said. */
    fun settle() = write(0)

    private fun write(keep: Int) {
        while (held.isNotEmpty() && heldBytes - held.first().size >= keep) {
            if (refused || !mayWrite()) return
            val chunk = held.first()
            try {
                val output =
                    output
                        ?: RandomAccessFile(file.apply { parentFile?.mkdirs() }, "rw").also {
                            output = it
                            if (writtenBytes == 0L) it.write(header)
                            it.seek(header.size + writtenBytes)
                        }
                output.write(chunk)
            } catch (_: IOException) {
                refused = true
                // A chunk cut short is whole in memory.
                try {
                    output?.setLength(header.size + writtenBytes)
                } catch (_: IOException) {}
                return
            }
            held.removeFirst()
            heldBytes -= chunk.size
            writtenBytes += chunk.size
        }
    }

    /** All of it so far. */
    fun open(): InputStream {
        val parts = mutableListOf<InputStream>()
        if (writtenBytes > 0)
            parts += file.inputStream().apply { channel.position(header.size.toLong()) }
        held.mapTo(parts, ::ByteArrayInputStream)
        return SequenceInputStream(Collections.enumeration(parts))
    }

    /** At most [most] bytes of it, from byte [from] on. */
    fun read(from: Long, most: Int): ByteArray {
        if (from < writtenBytes)
            return RandomAccessFile(file, "r").use {
                it.seek(header.size + from)
                ByteArray(minOf(most.toLong(), writtenBytes - from).toInt()).also(it::readFully)
            }
        var at = (from - writtenBytes).toInt()
        for (chunk in held) {
            if (at < chunk.size) return chunk.copyOfRange(at, minOf(at + most, chunk.size))
            at -= chunk.size
        }
        return ByteArray(0)
    }

    /** Lets go of the file, which stays; [settle] can still add to it. */
    fun close() {
        try {
            output?.close()
        } catch (_: IOException) {}
        output = null
    }

    /** Forgets all of it. */
    fun delete() {
        close()
        held.clear()
        heldBytes = 0
        if (writtenBytes > 0) file.delete()
        writtenBytes = 0
    }
}

/** One second. */
private const val HELD_BYTES = 32_000
