package app.speecher.android.dictation

import app.speecher.android.provider.CleanupProvider
import app.speecher.android.provider.SpeechProvider
import app.speecher.android.provider.transcribesAfterStop
import app.speecher.protocol.ProviderFailure
import app.speecher.protocol.ProviderFailureKind
import app.speecher.protocol.SpeechEvent
import java.io.File
import java.io.IOException
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Test

/** What was said is never lost: how a dictation's recording outlives what goes wrong. */
class SavedDictationTest {
    /** 100 ms of speech. */
    private val speech = ByteArray(3_200) { (it % 7 + 1).toByte() }

    private fun TestDictation.hearSpeech(chunks: Int = 1) =
        repeat(chunks) { hear(*speech, level = 0.5f) }

    private fun TestDictation.start(provider: SpeechProvider = SpeechProvider.Claude) = apply {
        engine.start(provider)
        // An upload has nothing to connect until the stop.
        if (!provider.transcribesAfterStop) speak(SpeechEvent.Connected)
        hearSpeech(10)
    }

    private val dropped =
        SpeechEvent.Failed(ProviderFailureKind.Network, "closed 1006", retryable = true)

    @Test
    fun `audio is on disk as it is heard, and gone from there once cancelled in silence`() {
        val t = TestDictation()
        t.engine.start(SpeechProvider.Claude)
        t.hear(1, 2)
        t.hear(3, 4)
        assertEquals(listOf<Byte>(1, 2, 3, 4), t.file.readBytes().drop(44))
        assertEquals(listOf<RecordingEvent>(RecordingEvent.Started), t.recording)
        t.engine.cancel()
        assertFalse(t.file.exists())
        assertEquals(listOf(RecordingEvent.Started, RecordingEvent.Dropped), t.recording)
    }

    @Test
    fun `cancelling after speech saves it with why`() {
        val t = TestDictation().start()
        t.engine.cancel("Canceled.")
        assertEquals(RecordingEvent.Saved(1_000, "Canceled."), t.recording.last())
        assertEquals(32_000 + 44L, t.file.length())
    }

    @Test
    fun `with no service left the dictation goes on, and Insert sends it all once more`() {
        val sent = mutableListOf<Int>()
        val t =
            TestDictation(
                    transcribeAgain = {
                        sent += it.size
                        "all of it"
                    },
                )
                .start()
        t.speak(SpeechEvent.Final("some"))
        repeat(3) { t.speak(dropped) }
        t.hearSpeech(10)
        assertEquals(
            DictationState.Listening(
                "some",
                "",
                0.5f,
                textAfterStop = true,
                notice = ListeningNotice.OnlyRecording,
            ),
            t.engine.state,
        )
        assertTrue(t.engine.insert())
        assertEquals(listOf(64_000), sent)
        assertEquals(listOf("all of it"), t.commits)
        assertFalse(t.inserted.single().wordsMissing)
    }

    @Test
    fun `words a dropped or paused stream still owed come from the recording at the Insert`() {
        val reconnected = TestDictation(transcribeAgain = { "every word" }).start()
        reconnected.speak(SpeechEvent.Final("every"))
        reconnected.speak(dropped)
        reconnected.speak(SpeechEvent.Connected)
        reconnected.engine.insert()
        reconnected.speak(SpeechEvent.Completed)
        val paused = TestDictation(transcribeAgain = { "every word" }).start()
        paused.speak(SpeechEvent.Final("every"))
        paused.engine.pause()
        paused.speak(dropped)
        paused.engine.insert()
        assertEquals(List(2) { "every word" }, reconnected.commits + paused.commits)
    }

    @Test
    fun `a failed service leaves the dictation saved, and Retry inserts its words once, refined`() {
        var answers = 0
        val t =
            TestDictation(
                    refine = { _, raw, _, _ -> "$raw, refined" },
                    transcribeAgain = {
                        if (++answers < 3)
                            throw ProviderFailure(ProviderFailureKind.RateLimited, "HTTP 429")
                        "hello"
                    },
                )
                .start()
        t.engine.insertRefined(CleanupProvider.Claude)
        t.speak(dropped)
        val failed =
            DictationState.Failed(
                FailureReason.Speech(SpeechProvider.Claude, ProviderFailureKind.RateLimited),
                "HTTP 429",
                "",
                savedMillis = 1_000,
            )
        assertEquals(failed, t.engine.state)
        assertEquals(
            RecordingEvent.Saved(1_000, "Claude hit a usage limit. Try again later."),
            t.recording.last(),
        )
        assertFalse(t.engine.retry())
        assertEquals(failed, t.engine.state)
        t.engine.retry()
        t.engine.retry()
        assertEquals(listOf("hello, refined"), t.commits)
    }

    @Test
    fun `Insert after a failure takes what was heard, and says the rest is missing`() {
        val t = TestDictation().start()
        t.speak(SpeechEvent.Final("the start"))
        t.engine.insert()
        t.speak(dropped)
        t.engine.insert()
        assertEquals(listOf("the start"), t.commits)
        assertTrue(t.inserted.single().wordsMissing)
    }

    @Test
    fun `a service that hears no words in speech fails, and in silence just ends`() {
        val spoken = TestDictation().start()
        spoken.engine.insert()
        spoken.speak(SpeechEvent.Completed)
        assertEquals(
            FailureReason.Speech(SpeechProvider.Claude, ProviderFailureKind.InvalidResult),
            (spoken.engine.state as DictationState.Failed).reason,
        )
        assertTrue(spoken.file.exists())
        val silent = TestDictation()
        silent.engine.start(SpeechProvider.Claude)
        silent.hear(0, 0)
        silent.engine.insert()
        silent.speak(SpeechEvent.Completed)
        assertEquals("", silent.inserted.single().text)
        assertFalse(silent.file.exists())
    }

    @Test
    fun `a password is never written, and one found late is erased, saved or not`() {
        val password = TestDictation(recorded = false).start()
        assertFalse(password.file.exists())
        val late = TestDictation().start()
        late.engine.forgetRecording()
        assertFalse(late.file.exists())
        late.hearSpeech()
        late.engine.cancel("Canceled.")
        val failed = TestDictation().start()
        failed.speak(SpeechEvent.Failed(ProviderFailureKind.Authentication))
        failed.engine.forgetRecording()
        assertFalse(late.file.exists() || failed.file.exists())
        assertEquals(RecordingEvent.Dropped, late.recording.last())
        assertEquals(RecordingEvent.Dropped, failed.recording.last())
    }

    @Test
    fun `a disk that takes nothing still leaves Retry all of the audio, and promises nothing`() {
        var sent = 0
        val t =
            TestDictation(
                    file = File("/proc/no-such-folder/dictation.wav"),
                    transcribeAgain = {
                        sent = it.size
                        "from memory"
                    },
                )
                .start()
        t.speak(SpeechEvent.Failed(ProviderFailureKind.Server, "HTTP 500"))
        t.engine.insert() // The recording went on, so this sends it.
        assertEquals(32_000, sent)
        assertEquals(listOf("from memory"), t.commits)
        assertEquals(emptyList<RecordingEvent>(), t.recording)

        val offline = TestDictation(file = File("/proc/no-such-folder/dictation.wav")).start()
        offline.engine.insert()
        offline.speak(dropped)
        assertNull((offline.engine.state as DictationState.Failed).savedMillis)
    }

    @Test
    fun `a microphone that cuts out is opened again, and the dictation goes on`() {
        val tasks = ManualExecutor()
        val t = TestDictation(executor = tasks, cutsOut = 3)
        t.engine.start(SpeechProvider.Claude)
        tasks.runNext() // The microphone, which cuts out after each 100 ms until the last time.
        assertEquals(listOf(500L, 500L, 500L), t.pauses)
        t.hearSpeech()
        val state = t.engine.state as DictationState.Listening
        assertEquals(ListeningNotice.MicrophoneCutOut, state.notice)
        assertEquals(3_200 * 4 + 44L, t.file.length())
        t.engine.pause()
        assertNull((t.engine.state as DictationState.Listening).notice)
    }

    @Test
    fun `a microphone that never comes back fails with what it heard saved`() {
        val t = TestDictation()
        t.engine.start(SpeechProvider.Claude)
        t.hearSpeech()
        t.engine.pause()
        t.microphoneFailure = IllegalStateException("Microphone unavailable")
        t.engine.resume()
        assertEquals(listOf(500L, 500L, 500L), t.pauses)
        assertEquals(RecordingEvent.Saved(100, "The microphone cut out."), t.recording.last())
    }

    @Test
    fun `silence from the start is said after 4 s, and later only digital silence is`() {
        val t = TestDictation()
        t.engine.start(SpeechProvider.Claude)
        fun hearFor(millis: Int, level: Float, sample: Byte): ListeningNotice? {
            repeat(millis / 100) { t.hear(*ByteArray(3_200) { sample }, level = level) }
            return (t.engine.state as DictationState.Listening).notice
        }
        assertEquals(
            listOf(
                null,
                ListeningNotice.NotHearing,
                null, // Speech.
                null, // A quiet room, while the person thinks.
                ListeningNotice.NotHearing, // Muted.
            ),
            listOf(
                hearFor(3_900, 0.05f, 1),
                hearFor(100, 0.05f, 1),
                hearFor(100, 0.5f, 9),
                hearFor(10_000, 0f, 1),
                hearFor(4_000, 0f, 0),
            ),
        )
    }

    @Test
    fun `one too long for its service is saved as that, for History not to send it there again`() {
        val t = TestDictation().start(SpeechProvider.Endpoint)
        t.engine.insert()
        t.speak(SpeechEvent.Failed(ProviderFailureKind.TooLong))
        assertEquals(
            RecordingEvent.Saved(
                1_000,
                "That recording is too long for Custom Endpoint. Choose another speech service.",
                "Endpoint",
            ),
            t.recording.last(),
        )
        assertEquals(
            Recovery.ChooseSpeechService,
            (t.engine.state as DictationState.Failed).reason.recovery,
        )
    }

    @Test
    fun `an upload that fails after a pause saves all that was heard, the resume's words too`() {
        val sent = mutableListOf<Int>()
        val t =
            TestDictation(
                    transcribeAgain = {
                        sent += it.size
                        "before and after"
                    },
                )
                .start(SpeechProvider.Endpoint)
        t.engine.pause()
        t.engine.resume()
        t.hearSpeech(5)
        t.speak(SpeechEvent.Failed(ProviderFailureKind.Server, "HTTP 500"))
        assertEquals(1_500L, (t.engine.state as DictationState.Failed).savedMillis)
        t.engine.retry()
        assertEquals(listOf(48_000), sent)
        assertEquals(listOf("before and after"), t.commits)
    }

    @Test
    fun `an upload that can't be prepared after a pause never leaves only the first part`() {
        // Dictates a part, pauses, goes on with the disk full and taps Insert.
        fun insertWithFullDisk(t: TestDictation): TestDictation {
            t.start(SpeechProvider.Endpoint)
            t.engine.pause()
            t.speak(SpeechEvent.Final("the first part"))
            t.speak(SpeechEvent.Completed)
            t.connectFailure = IOException("No space left on device")
            t.engine.resume()
            t.hearSpeech(5)
            t.engine.insert()
            return t
        }
        val room = insertWithFullDisk(TestDictation(transcribeAgain = { "both parts" }))
        assertEquals(listOf("both parts"), room.commits)
        val noRoom = insertWithFullDisk(TestDictation())
        assertEquals(1_500L, (noRoom.engine.state as DictationState.Failed).savedMillis)
        assertEquals(emptyList<String>(), noRoom.commits)

        // A password has no recording to send again, so it can only say so.
        val password = TestDictation(recorded = false)
        password.start(SpeechProvider.Endpoint)
        password.engine.pause()
        password.engine.resume()
        password.hearSpeech(5)
        password.engine.insert()
        password.connectFailure = IOException("No space left on device")
        password.speak(SpeechEvent.Final("the first part"))
        password.speak(SpeechEvent.Completed)
        assertEquals("the first part", (password.engine.state as DictationState.Failed).transcript)
        assertEquals(emptyList<String>(), password.commits)
    }

    @Test
    fun `words the field refuses go to History as they were to go in`() {
        val t = TestDictation(refine = { _, _, _, _ -> "Hello." })
        t.fieldTakesText = false
        t.start()
        t.speak(SpeechEvent.Final("hello"))
        t.engine.insertRefined(CleanupProvider.Claude)
        t.speak(SpeechEvent.Completed)
        assertEquals("Hello." to "hello", t.refused.single().let { it.text to it.heard })
    }
}
