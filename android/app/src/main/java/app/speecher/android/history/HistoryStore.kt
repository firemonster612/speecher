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
import kotlinx.coroutines.flow.distinctUntilChanged
import kotlinx.coroutines.flow.map
import kotlinx.coroutines.flow.update
import kotlinx.coroutines.launch
import kotlinx.coroutines.withContext

/**
 * The way to [History]: opens it on first use and runs everything asked of it on one thread, in the
 * order asked, so nothing waits on the disk and a clear can't be undone by what came before it.
 * Applies retention at the start, every hour and after each dictation.
 */
class HistoryStore internal constructor(private val context: Context) {
    private val audioFolder = File(context.filesDir, "history-audio")
    private val executor = Executors.newSingleThreadExecutor()
    private val dispatcher = executor.asCoroutineDispatcher()
    /** Counts the changes. */
    private val version = MutableStateFlow(0)
    private val opened =
        lazy(LazyThreadSafetyMode.NONE) {
            History(context, audioFolder, File(context.filesDir, "insights.jsonl")) {
                version.update { it + 1 }
            }
        }

    init {
        CoroutineScope(dispatcher).launch {
            while (true) {
                applyRetention()
                delay(1.hours)
            }
        }
    }

    /** What [block] answers. */
    suspend fun <T> use(block: History.() -> T): T =
        withContext(dispatcher) { opened.value.block() }

    /**
     * What [block] answers now and again after each change. A list that pages asks for its
     * [query][HistoryQuery] with a higher limit as it nears the end.
     */
    fun <T> observe(block: History.() -> T): Flow<T> =
        version.map { use(block) }.distinctUntilChanged()

    /** Queues [block], whoever asked going away; [onFailure] hears when it couldn't be done. */
    fun post(onFailure: () -> Unit = {}, block: History.() -> Unit) = executor.execute {
        if (!attempt(block)) onFailure()
    }

    /** Applies retention, for a screen to call once it changed the settings of it. */
    fun applyRetention() = post { prune(SettingsStore(context).history()) }

    /** A name for a new recording's file. */
    fun newAudioName(): String = "${UUID.randomUUID()}.wav"

    /** The WAV file an entry's [audio][HistoryEntry.audio] names. */
    fun audioFile(name: String) = File(audioFolder, name)

    private fun attempt(block: History.() -> Unit): Boolean = runCatching {
        opened.value.block()
    }
    // Only what kind of failure: its message may hold a path.
    .onFailure { Log.w("Speecher", "history failed: ${it.javaClass.simpleName}") }
        .isSuccess

    /** Closes it once everything asked is done, for a test that opens it again. */
    internal fun close() {
        if (instance === this) instance = null
        executor.execute { if (opened.isInitialized()) opened.value.close() }
        executor.shutdown()
        executor.awaitTermination(10, TimeUnit.SECONDS)
    }

    companion object {
        @Volatile private var instance: HistoryStore? = null

        /** The process's one store. */
        fun get(context: Context): HistoryStore =
            instance
                ?: synchronized(this) {
                    instance ?: HistoryStore(context.applicationContext).also { instance = it }
                }
    }
}
