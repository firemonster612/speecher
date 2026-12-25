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
    fun `audio is on disk a second after it is heard, and gone once cancelled in silence`() {
        val t = TestDictation()
        t.engine.start(SpeechProvider.Claude)
        repeat(15) { t.hear(*ByteArray(3_200) { 1 }) }
        assertEquals(16_000 + 44L, t.file.length())
        assertEquals(listOf<RecordingEvent>(RecordingEvent.Started), t.recording)
        t.engine.pause()
        assertEquals(48_000 + 44L, t.file.length())
        t.engine.cancel()
        assertFalse(t.file.exists())
        assertEquals(
            listOf(RecordingEvent.Started, RecordingEvent.Dropped, RecordingEvent.LetGo),
            t.recording,
        )
    }

    @Test
    fun `cancelling after speech saves it with why`() {
        val t = TestDictation().start()
        t.engine.cancel("Canceled.")
        assertEquals(
            listOf(
                RecordingEvent.Started,
                RecordingEvent.Saved(1_000, "Canceled."),
                RecordingEvent.LetGo,
            ),
            t.recording,
        )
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
        t.speak(SpeechEvent.Failed(ProviderFailureKind.RateLimited))
        t.engine.insertRefined(CleanupProvider.Claude)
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
    fun `nothing is written before the keyboard has seen an ordinary field, nor in a password's`() {
        for (tapped in listOf(false, true)) {
            val secrecy = FieldSecrecy(tapped)
            val t = TestDictation(secrecy = secrecy).start()
            t.hearSpeech(20)
            t.engine.pause()
            assertFalse(t.file.exists())
            secrecy.sees(password = tapped)
            t.engine.cancel("Canceled.")
            assertEquals(!tapped, t.file.exists())
        }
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
        assertEquals(listOf<RecordingEvent>(RecordingEvent.LetGo), t.recording)

        val offline = TestDictation(file = File("/proc/no-such-folder/dictation.wav")).start()
        offline.engine.insert()
        repeat(3) { offline.speak(dropped) }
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
        t.engine.pause()
        assertEquals(3_200 * 4 + 44L, t.file.length())
        assertNull((t.engine.state as DictationState.Listening).notice)
    }

    @Test
    fun `a microphone that never comes back fails with what it heard saved`() {
        val t = TestDictation()
        t.engine.start(SpeechProvider.Claude)
        t.hearSpeech()
        t.engine.pause()
        t.microphoneFailure = IllegalStateException("Microphone unavailable")
        t.speak(SpeechEvent.Completed)
        t.engine.resume()
        assertEquals(listOf(500L, 500L, 500L), t.pauses)
        // The stream the resume opened finishes first.
        t.speak(SpeechEvent.Completed)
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
    fun `an upload that fails after a pause is made up for by the Insert, the resume's words too`() {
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
        t.hearSpeech(5)
        t.engine.insert()
        assertEquals(listOf(64_000), sent)
        assertEquals(listOf("before and after"), t.commits)
    }

    @Test
    fun `an upload that can't be prepared after a pause never drops the second part in silence`() {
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
        assertEquals(
            listOf("the first part" to true),
            noRoom.inserted.map { it.text to it.wordsMissing },
        )

        // A password's is sent from memory, all the same.
        val secret = TestDictation(secrecy = FieldSecrecy(true), transcribeAgain = { "both parts" })
        assertEquals(listOf("both parts"), insertWithFullDisk(secret).commits)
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

    @Test
    fun `nothing a service does turns the microphone off while the person talks`() {
        val failures =
            mapOf(
                "expired sign-in" to
                    (SpeechProvider.Claude to
                        SpeechEvent.Failed(ProviderFailureKind.Authentication)),
                "upload out of usage" to
                    (SpeechProvider.Endpoint to
                        SpeechEvent.Failed(ProviderFailureKind.RateLimited)),
            )
        for ((name, failure) in failures) {
            val sent = mutableListOf<Int>()
            val t =
                TestDictation(
                        transcribeAgain = {
                            sent += it.size
                            throw ProviderFailure(failure.second.kind, "again")
                        },
                    )
                    .start(failure.first)
            t.engine.pause()
            t.engine.resume()
            t.speak(failure.second)
            t.hearSpeech(10)
            val state = t.engine.state as DictationState.Listening
            assertEquals(name, ListeningNotice.OnlyRecording, state.notice)
            t.engine.insert()
            assertEquals(name, listOf(64_000), sent)
            val failed = t.engine.state as DictationState.Failed
            assertEquals(name, failure.second.kind, (failed.reason as FailureReason.Speech).kind)
            assertEquals(name, 2_000L, failed.savedMillis)
        }
    }

    @Test
    fun `a pause before the first connection fails records on, for the Insert to send it all`() {
        val tasks = ManualExecutor()
        val t = TestDictation(executor = tasks, transcribeAgain = { "both parts" })
        t.connectFailure = IOException("offline")
        t.engine.start(SpeechProvider.Claude)
        tasks.runNext() // The microphone.
        t.hearSpeech(10)
        t.engine.pause()
        tasks.runNext() // The connection.
        assertTrue(tasks.isEmpty())
        t.engine.resume()
        tasks.runNext() // The microphone again.
        t.hearSpeech(10)
        t.engine.insert()
        tasks.runNext()
        assertEquals(listOf("both parts"), t.commits)
    }

    @Test
    fun `words with an end nobody heard go in by themselves only where the recording is saved`() {
        for (kept in listOf(true, false)) {
            // A password field, or a disk that takes nothing.
            val unsaved =
                listOf(
                    TestDictation(secrecy = FieldSecrecy(true)),
                    TestDictation(file = File("/proc/no-such-folder/dictation.wav")),
                )
            for (t in if (kept) listOf(TestDictation()) else unsaved) {
                t.start()
                t.speak(SpeechEvent.Final("the start"))
                t.speak(SpeechEvent.Failed(ProviderFailureKind.RateLimited))
                t.engine.insert()
                assertEquals(if (kept) listOf("the start") else emptyList(), t.commits)
                if (kept) continue
                assertTrue((t.engine.state as DictationState.Failed).unsaved)
                t.engine.insert()
                assertEquals(listOf("the start"), t.commits)
            }
        }
    }

    @Test
    fun `a second pass that hears all of it leaves no words missing`() {
        for (secondPass in listOf("the start and the end", null)) {
            val t =
                TestDictation(transcribe = { _, _ -> secondPass ?: throw IOException("offline") })
                    .start(SpeechProvider.ChatGpt)
            t.speak(SpeechEvent.Final("the start"))
            t.speak(SpeechEvent.Failed(ProviderFailureKind.RateLimited))
            t.engine.insert()
            assertEquals(
                listOf((secondPass ?: "the start") to (secondPass == null)),
                t.inserted.map { it.text to it.wordsMissing },
            )
        }
    }

    @Test
    fun `not being signed in is said at the Insert, with all of it saved`() {
        val t = TestDictation()
        t.connectFailure = ProviderFailure(ProviderFailureKind.Unavailable, "Not signed in")
        t.engine.start(SpeechProvider.Claude)
        t.hearSpeech(20)
        assertTrue(t.engine.state is DictationState.Listening)
        t.engine.insert()
        assertEquals(2_000L, (t.engine.state as DictationState.Failed).savedMillis)
    }

    @Test
    fun `a password found mid-dictation is sent whole from memory, and only what came before is saved`() {
        for (live in listOf(true, false)) {
            var sent = 0
            val t =
                TestDictation(
                        transcribeAgain = {
                            sent = it.size
                            throw ProviderFailure(ProviderFailureKind.Server, "HTTP 500")
                        },
                    )
                    .start(if (live) SpeechProvider.Claude else SpeechProvider.Endpoint)
            t.hearSpeech(20)
            t.secrecy.sees(password = true)
            t.hearSpeech(10)
            // However the field changes after that.
            t.secrecy.sees(password = false)
            t.engine.pause()
            t.engine.resume()
            t.speak(SpeechEvent.Failed(ProviderFailureKind.Server))
            assertEquals(
                ListeningNotice.OnlyHeard,
                (t.engine.state as DictationState.Listening).notice,
            )
            t.engine.insert()
            assertEquals(128_000, sent)
            val failed = t.engine.state as DictationState.Failed
            assertEquals(null to true, failed.savedMillis to failed.unsaved)
            val service = if (live) "Claude" else "Custom Endpoint"
            // Three seconds had been said before it, and the last of them still waited.
            assertEquals(
                RecordingEvent.Saved(
                    2_000,
                    "$service had a server error. Try again. " +
                        "What you said into a password field isn't saved.",
                ),
                t.recording.last(),
            )
        }
    }
}
