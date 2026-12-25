package app.speecher.android.dictation

/**
 * Whether anything of a dictation may be kept, which the fields it has had decide. One password
 * field among them, the one [tapped] in or any the person moves to, makes it secret for good,
 * whichever field its words end up in. The recording, the upload's file, History and a refused
 * insertion ask this and nothing else.
 */
class FieldSecrecy(tapped: Boolean) {
    @Volatile
    var secret = tapped
        private set

    /** The chip can miss that a field is a password's, so only the keyboard's word counts. */
    @Volatile private var seen = false

    /** Whether what is heard may be written to disk: not before the keyboard has seen the field. */
    val mayKeep: Boolean
        get() = seen && !secret

    /** The keyboard starts in a field, a [password]'s or not. */
    fun sees(password: Boolean) {
        if (password) secret = true
        seen = true
    }
}
