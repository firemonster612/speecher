package app.speecher.android.history

import android.Manifest
import android.view.View
import android.view.inputmethod.BaseInputConnection
import app.speecher.android.dictation.ActiveDictation
import app.speecher.android.dictation.DictationSession
import app.speecher.android.dictation.DictationState
import app.speecher.android.dictation.TargetApp
import app.speecher.android.dictation.latestTranscript
import app.speecher.android.provider.SpeechProvider
import app.speecher.android.settings.SettingsStore
import app.speecher.android.settings.SpeecherSettings
import app.speecher.android.speecher
import app.speecher.protocol.SpeechEndpoint
import java.io.File
import java.util.concurrent.CopyOnWriteArrayList
import kotlinx.coroutines.runBlocking
import mockwebserver3.MockResponse
import mockwebserver3.MockWebServer
import org.junit.After
import org.junit.Assert.assertEquals
import org.junit.Assert.assertTrue
import org.junit.Before
import org.junit.runner.RunWith
import org.robolectric.RobolectricTestRunner
import org.robolectric.RuntimeEnvironment
import org.robolectric.Shadows.shadowOf
import org.robolectric.shadows.ShadowAudioRecord

/** Runs whole sessions: a fake microphone, a local speech server, a field and the real History. */
@RunWith(RobolectricTestRunner::class)
abstract class DictationRig {
    protected val app = RuntimeEnvironment.getApplication()
    protected val server = MockWebServer()
    protected val messages = TargetApp("org.example.messages", "Messages", null, secure = false)
    protected val password = TargetApp("org.example.bank", "Bank", null, secure = true)
    /** What went into the fields. */
    protected val committed = CopyOnWriteArrayList<String>()
    protected lateinit var store: HistoryStore
    /** The sample the microphone hears, so a file shows what was said when. */
    @Volatile protected var voice: Short = ORDINARY
    /** How much the microphone heard, in milliseconds. */
    @Volatile protected var heardMillis = 0

    /** What no thread caught, which on a phone ends the app. */
    protected val crashes = CopyOnWriteArrayList<Throwable>()
    private val crashHandler = Thread.getDefaultUncaughtExceptionHandler()

    init {
        Thread.setDefaultUncaughtExceptionHandler { _, error -> crashes += error }
    }

    @Before
    fun setUp() {
        server.start()
        shadowOf(app).grantPermissions(Manifest.permission.RECORD_AUDIO)
        shadowOf(app).grantPermissions(Manifest.permission.ACCESS_LOCAL_NETWORK)
        ShadowAudioRecord.setSourceProvider {
            object : ShadowAudioRecord.AudioRecordSource {
                override fun readInShortArray(
                    audio: ShortArray,
                    offset: Int,
                    size: Int,
                    blocking: Boolean,
                ): Int {
                    Thread.sleep(5)
                    audio.fill(voice, offset, offset + size)
                    heardMillis += size / 16
                    return size
                }
            }
        }
        keep(HistoryKeep.Text)
        store = app.speecher.history
    }

    @After
    fun tearDown() {
        ActiveDictation.end()
        store.close()
        ShadowAudioRecord.clearSource()
        server.close()
        latestTranscript = null
        Thread.setDefaultUncaughtExceptionHandler(crashHandler)
        assertEquals(emptyList<Throwable>(), crashes)
        assertEquals(emptyList<Throwable>(), crashes)
    }

    protected fun keep(keeps: HistoryKeep) =
        SettingsStore(app)
            .save(
                SpeecherSettings(
                    transcriptionProvider = SpeechProvider.Endpoint,
                    speechEndpoint = SpeechEndpoint(server.url("/").toString()),
                    refinementEnabled = false,
                    history = HistorySettings(keeps),
                ),
            )

    protected fun answer(text: String) =
        server.enqueue(MockResponse.Builder().body("{\"text\":\"$text\"}").build())

    protected fun refuse(code: Int) = server.enqueue(MockResponse.Builder().code(code).build())

    protected val audioFiles: List<File>
        get() = File(app.filesDir, "history-audio").listFiles().orEmpty().toList()

    protected fun waitUntil(condition: () -> Boolean) {
        val deadline = System.nanoTime() + 10_000_000_000
        while (!condition()) {
            assertTrue("timed out", System.nanoTime() < deadline)
            Thread.sleep(5)
        }
    }

    protected fun entries() = runBlocking { store.use { entries(HistoryQuery()) } }

    /** Hears [millis] more of the microphone. */
    protected fun speak(millis: Int = 1_000) {
        val until = heardMillis + millis
        waitUntil { heardMillis >= until }
    }

    /** The person moves to [target], as the keyboard sees it. */
    protected fun DictationSession.focus(target: TargetApp) {
        finishInput()
        this.target = target
        startInput(field(), false)
    }

    private fun field() =
        object : BaseInputConnection(View(app), false) {
            override fun commitText(text: CharSequence, newCursorPosition: Int) =
                committed.add(text.toString())
        }

    /** Dictates into [target] until the microphone has heard something. */
    protected fun dictate(target: TargetApp = messages): DictationSession {
        val session = ActiveDictation.start(app, target)
        session.startInput(field(), false)
        waitUntil { (session.engine.state as DictationState.Listening).level > 0.5f }
        return session
    }

    protected fun DictationSession.awaitFailure(): DictationState.Failed {
        waitUntil { engine.state is DictationState.Failed }
        return engine.state as DictationState.Failed
    }

    /** Whether any file of the app holds [sample] as audio. */
    protected fun onDisk(sample: Short): Boolean {
        val low = sample.toByte()
        val high = (sample.toInt() shr 8).toByte()
        val run = ByteArray(64) { if (it % 2 == 0) low else high }
        val pattern = String(run, Charsets.ISO_8859_1)
        return app.dataDir.walk().filter(File::isFile).any {
            pattern in String(it.readBytes(), Charsets.ISO_8859_1)
        }
    }

    /** Whether any file of the app holds [text]. */
    protected fun onDisk(text: String): Boolean =
        app.dataDir.walk().filter(File::isFile).any {
            text in String(it.readBytes(), Charsets.ISO_8859_1)
        }

    protected companion object {
        const val ORDINARY: Short = 8_000
        /** What is said into a password field. */
        const val SECRET: Short = 7_001
    }
}
