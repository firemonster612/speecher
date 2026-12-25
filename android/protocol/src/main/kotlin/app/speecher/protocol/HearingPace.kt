package app.speecher.protocol

/** A service is taken to hear 16 kHz PCM16 twice as fast as speech, as on the desktop. */
private const val HEARING_NANOS_PER_BYTE = 15_625L

/** The most a service may be behind for what it has answered to be known: more than one chunk. */
private const val MOST_BEHIND_NANOS = 100_000_000L

/**
 * How far a live service has got with the audio [sent] to it. It can be well behind when a stream
 * takes over and gets older audio faster than that was spoken.
 */
internal class HearingPace(private val clock: () -> Long) {
    /** When it has heard all it was sent. */
    @Volatile private var heardBy = clock()

    val behindNanos: Long
        get() = heardBy - clock()

    /** Whether it has all but heard what it was sent, so its answers can be matched to that. */
    val keepsUp: Boolean
        get() = behindNanos <= MOST_BEHIND_NANOS

    fun sent(bytes: Int) {
        val now = clock()
        heardBy = maxOf(heardBy, now) + bytes * HEARING_NANOS_PER_BYTE
    }
}
