package app.speecher.android.history

import android.content.Context
import android.util.Log
import app.speecher.android.settings.SettingsStore
import java.io.File
import java.util.UUID
import java.util.concurrent.Executors
import java.util.concurrent.TimeUnit
import kotlin.time.Duration.Companion.hours
import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.asCoroutineDispatcher
import kotlinx.coroutines.delay
import kotlinx.coroutines.flow.Flow
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.StateFlow
import kotlinx.coroutines.flow.asStateFlow
import kotlinx.coroutines.flow.distinctUntilChanged
import kotlinx.coroutines.flow.map
import kotlinx.coroutines.flow.update
import kotlinx.coroutines.launch
import kotlinx.coroutines.withContext

/**
 * The way to [History]: opens it on first use and runs everything asked of it on one thread, in the
 * order asked, so nothing waits on the disk and a clear can't be undone by what came before it. The
 * process has one, [app.speecher.android.SpeecherApplication.history]. Applies retention at the
 * start, every hour and after each dictation.
 */
class HistoryStore(private val context: Context) {
    private val audioFolder = File(context.filesDir, "history-audio")
    private val executor = Executors.newSingleThreadExecutor()
    private val dispatcher = executor.asCoroutineDispatcher()
    /** Counts the changes. */
    private val version = MutableStateFlow(0)
    private val unreadable = MutableStateFlow(false)
    /** Whether the last question had no answer, as the database can't be opened or read. */
    val broken: StateFlow<Boolean> = unreadable.asStateFlow()
    private val opened =
        lazy(LazyThreadSafetyMode.NONE) {
            History(context, audioFolder, File(context.filesDir, "insights.jsonl")) {
                version.update { it + 1 }
            }
        }

    init {
        CoroutineScope(dispatcher).launch {
            while (true) {
                attempt { opened.value.retain() }
                delay(1.hours)
            }
        }
    }

    /** What [block] answers. Throws what kept the database from it. */
    suspend fun <T> use(block: History.() -> T): T =
        withContext(dispatcher) { opened.value.block() }

    /**
     * What [block] answers now and again after each change, [whenBroken] while the database can't
     * be read. A list that pages asks for its [query][HistoryQuery] with a higher limit as it nears
     * the end.
     */
    fun <T> observe(whenBroken: T, block: History.() -> T): Flow<T> =
        version
            .map {
                withContext(dispatcher) {
                    var answer = whenBroken
                    unreadable.value = !attempt { answer = opened.value.block() }
                    answer
                }
            }
            .distinctUntilChanged()

    /** Queues [block], whoever asked going away; [onFailure] hears when it couldn't be done. */
    fun post(onFailure: () -> Unit = {}, block: History.() -> Unit) = executor.execute {
        if (!attempt { opened.value.block() }) onFailure()
    }

    /** Applies retention, for a screen to call once it changed the settings of it. */
    fun applyRetention() = post { retain() }

    private fun History.retain() = prune(SettingsStore(context).history())

    /** A name for a new recording's file. */
    fun newAudioName(): String = "${UUID.randomUUID()}.wav"

    /** The WAV file an entry's [audio][HistoryEntry.audio] names. */
    fun audioFile(name: String) = File(audioFolder, name)

    /** Closes it once everything asked is done, for a test that opens it again. */
    internal fun close() {
        executor.execute { if (opened.isInitialized()) opened.value.close() }
        executor.shutdown()
        executor.awaitTermination(10, TimeUnit.SECONDS)
    }
}

/** Whether [block] went through; what kept it from that is logged. */
internal fun attempt(block: () -> Unit): Boolean =
    try {
        block()
        true
    } catch (error: Exception) {
        // Only what kind of failure: its message may hold a path.
        Log.w("Speecher", "history failed: ${error.javaClass.simpleName}")
        false
    }
