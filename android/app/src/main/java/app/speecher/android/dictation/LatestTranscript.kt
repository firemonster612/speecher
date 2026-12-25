package app.speecher.android.dictation

import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.setValue
import java.time.LocalDateTime

/**
 * The text Speecher last tried to insert, the app's name, when it had a field, and when. [problem]
 * says, as a sentence, that it isn't all of what was said.
 */
data class LatestTranscript(
    val text: String,
    val app: String?,
    val at: LocalDateTime,
    val problem: String? = null,
)

/**
 * Outlives the session, in memory only, so Home can copy the words again after they went into the
 * wrong field. Null once History has them, as deleting them there is then for good. Nothing a
 * password field had a part in is ever here.
 */
var latestTranscript by mutableStateOf<LatestTranscript?>(null)
