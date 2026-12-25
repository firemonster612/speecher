package app.speecher.android.history

import app.speecher.android.auth.ApiKey
import app.speecher.android.auth.TokenStore
import app.speecher.android.dictation.ActiveDictation
import app.speecher.android.dictation.DictationRecord
import app.speecher.android.dictation.DictationState
import app.speecher.android.dictation.latestTranscript
import app.speecher.android.provider.SpeechProvider
import app.speecher.android.settings.SettingsStore
import app.speecher.protocol.WritingProfile
import app.speecher.protocol.WritingProfileSettings
import app.speecher.protocol.cloudSpeechService
import java.io.File
import java.io.RandomAccessFile
import java.time.LocalDateTime
import javax.crypto.KeyGenerator
import kotlinx.coroutines.flow.first
import kotlinx.coroutines.runBlocking
import kotlinx.coroutines.withTimeout
import mockwebserver3.MockResponse
import org.junit.Assert.assertEquals
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Test

/** Whole dictations, from the microphone through a speech server to the field and History. */
class DictationToHistoryTest : DictationRig() {
    @Test
    fun `a delivered dictation leaves its words, and its audio only where that is kept`() {
        listOf(HistoryKeep.Text, HistoryKeep.TextAndAudio).forEachIndexed { before, keeps ->
            keep(keeps)
            answer("hello there")
            dictate().engine.insert()
            // Its entry follows the words, so wait for that.
            waitUntil { entries().count { it.outcome == HistoryOutcome.Delivered } > before }
            assertEquals(listOf("hello there"), committed)
            committed.clear()
            val entry = entries().first()
            assertEquals("hello there" to "Messages", entry.text to entry.stats.app)
            // Home has them from here now.
            assertNull(latestTranscript)
            assertEquals(2 to listOf("Endpoint"), entry.stats.run { words to speechProviders })
            assertEquals(listOfNotNull(entry.audio), audioFiles.map { it.name })
            assertEquals(keeps == HistoryKeep.TextAndAudio, entry.audio != null)
        }
    }

    @Test
    fun `a dictation the process dies in is there after the next start`() {
        dictate()
        speak(2_000)
        // The entry is written with the first audio; this waits its turn behind that.
        runBlocking { store.use {} }
        // What the next process finds, while this one can't have ended anything.
        val next = HistoryStore(app)
        val found = runBlocking { next.use { entries(HistoryQuery()) } }.single()
        next.close()
        assertEquals(HistoryOutcome.Unfinished to null, found.outcome to found.problem)
        assertEquals("Messages", found.stats.app)
        assertTrue(found.stats.audioMillis > 0)
    }

    @Test
    fun `a failed service leaves it waiting, and Try again fills it in and pastes nothing`() {
        keep(HistoryKeep.Nothing)
        server.enqueue(MockResponse.Builder().code(500).build())
        val session = dictate()
        session.engine.insert()
        waitUntil { session.engine.state is DictationState.Failed }
        ActiveDictation.end("Canceled.")
        val waiting = entries().single()
        assertEquals("Custom Endpoint had a server error. Try again.", waiting.problem)

        val again = TranscribeSaved(app, store)
        fun tryAgain(): HistoryEntry {
            again.transcribe(waiting.id)
            runBlocking { withTimeout(10_000) { again.running.first { it.isEmpty() } } }
            return entries().single()
        }
        server.enqueue(MockResponse.Builder().code(429).build())
        assertEquals("Custom Endpoint hit a usage limit. Try again later.", tryAgain().problem)
        assertEquals(1, audioFiles.size)
        answer("found again")
        val found = tryAgain()
        assertEquals(HistoryOutcome.Transcribed, found.outcome)
        assertEquals("found again" to null, found.text to found.problem)
        assertEquals(emptyList<File>(), audioFiles)
        assertEquals(emptyList<String>(), committed)
        // Every try had the same recording.
        assertEquals(1, List(3) { server.takeRequest().bodySize / 1_000 }.toSet().size)
    }

    @Test
    fun `a recording too long for a service waits, playable, and goes to another but never back`() {
        val groq = SpeechProvider.Cloud(cloudSpeechService("groq")!!)
        val tokens = TokenStore(app, lazyOf(KeyGenerator.getInstance("AES").generateKey()))
        tokens.saveApiKey(ApiKey.CloudSpeech(groq.service), "gsk_one")
        fun choose(speech: SpeechProvider) =
            SettingsStore(app).run { save(load().copy(transcriptionProvider = speech)) }
        val again = TranscribeSaved(app, store, tokens)
        // Over the 25 MB Groq takes in one request.
        RandomAccessFile(store.audioFile("long.wav").apply { parentFile!!.mkdirs() }, "rw").use {
            it.setLength(26_000_000)
        }
        val id = runBlocking {
            store.use {
                put(
                    HistoryEntry(
                        outcome = HistoryOutcome.Unfinished,
                        stats =
                            DictationRecord(LocalDateTime.now(), 812_000, 0, "Messages", "other"),
                        kept = HistoryKeep.TextAndAudio,
                        audio = "long.wav",
                    ),
                )
            }
        }
        fun tryAgain(): HistoryEntry {
            again.transcribe(id)
            runBlocking { withTimeout(20_000) { again.running.first { it.isEmpty() } } }
            return entries().single()
        }
        choose(groq)
        val tooLong = tryAgain()
        assertEquals(
            "That recording is too long for Groq. Choose another speech service.",
            tooLong.problem,
        )
        assertEquals(setOf("groq"), tooLong.tooLongFor)
        assertEquals(listOf("long.wav"), audioFiles.map { it.name })

        choose(SpeechProvider.Endpoint)
        // One that said so itself isn't asked twice either.
        runBlocking { store.use { put(tooLong.copy(tooLongFor = setOf("groq", "Endpoint"))) } }
        tryAgain()
        assertEquals(0, server.requestCount)

        runBlocking { store.use { put(tooLong) } }
        answer("all of it")
        assertEquals("all of it" to null, tryAgain().run { text to problem })
    }

    /** The service sends the start of the words, then fails. */
    private fun answerPart() {
        val answer =
            "data: {\"type\":\"transcript.text.delta\",\"delta\":\"the start\"}\n\n" +
                "data: {\"type\":\"error\",\"error\":{}}\n\n"
        server.enqueue(
            MockResponse.Builder()
                .setHeader("Content-Type", "text/event-stream")
                .body(answer)
                .build(),
        )
    }

    @Test
    fun `a part that goes in says it is one, in History and until then on Home`() {
        for (keeps in listOf(HistoryKeep.Text, HistoryKeep.Stats)) {
            keep(keeps)
            answerPart()
            dictate().engine.insert()
            waitUntil { runBlocking { store.use { records() } }.isNotEmpty() }
            val kept =
                if (keeps == HistoryKeep.Text) entries().first().run { text to problem }
                else latestTranscript?.run { text to problem }
            assertEquals("the start" to "Only part of it was transcribed.", kept)
            // The recording waits beside it, to be tried again.
            assertEquals(1, entries().count { it.outcome == HistoryOutcome.Unfinished })
            runBlocking { store.use { clear(HistoryDates(), withStats = true) } }
        }
    }

    @Test
    fun `a part that was transcribed goes in and leaves the whole recording waiting, and no stats`() {
        keep(HistoryKeep.Nothing)
        answerPart()
        val session = dictate()
        session.engine.insert()
        waitUntil { entries().isNotEmpty() }
        assertEquals(listOf("the start"), committed)
        assertEquals("Only part of it was transcribed.", entries().single().problem)
        assertEquals(1, audioFiles.size)
        assertEquals(0, runBlocking { store.use { records() } }.size)
    }

    @Test
    fun `cancelling after speech leaves it in History, under its app and its profile's name`() {
        val notes = WritingProfile("custom_notes")
        val settings = SettingsStore(app).load()
        SettingsStore(app)
            .save(
                settings.copy(
                    writingProfiles =
                        settings.writingProfiles +
                            (notes to WritingProfileSettings(name = "Notes")),
                    defaultWritingProfile = notes,
                ),
            )
        dictate(messages.copy(label = ""))
        ActiveDictation.end("Canceled.")
        val entry = entries().single()
        assertEquals(HistoryOutcome.Unfinished to "Canceled.", entry.outcome to entry.problem)
        assertEquals(listOf(entry.audio), audioFiles.map { it.name })
        assertEquals(
            Triple("org.example.messages", "custom_notes", "Notes"),
            entry.stats.run { Triple(app, profile, profileName) },
        )
    }

    @Test
    fun `a password leaves its stats at most, and no audio anywhere`() {
        keep(HistoryKeep.TextAndAudio)
        answer("hunter2")
        val password = messages.copy(secure = true)
        fun files() = audioFiles + app.cacheDir.walk().filter { it.extension == "pcm" }
        // Known from the tap, before the keyboard has the field.
        val tapped = ActiveDictation.start(app, password)
        waitUntil { (tapped.engine.state as DictationState.Listening).level > 0.5f }
        assertEquals(emptyList<File>(), files())
        val session = dictate(password)
        assertEquals(emptyList<File>(), files())
        session.engine.insert()
        waitUntil { runBlocking { store.use { records() } }.size == 1 }
        assertEquals(listOf("hunter2"), committed)
        assertEquals(emptyList<File>(), files())
        assertEquals(emptyList<HistoryEntry>(), entries())
    }
}
