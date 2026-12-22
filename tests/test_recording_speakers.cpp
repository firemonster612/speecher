#include "common/recording_fixtures.h"
#include "common/test_suites.h"

#include <QSignalSpy>

#include <algorithm>
#include <utility>

using namespace speecher;
using namespace speecher::test;

// Who speaks in a running recording.
class RecordingSpeakersTests : public RecordingSuite {
    Q_OBJECT

private slots:
    void init()
    {
        resetProviders();
        m_codexes.clear();
    }

    // Two people on the call who leave no pause between them get a line each,
    // named apart, as the service is asked for each one's words on their own.
    // The microphone stays "me" and waits for nobody.
    void aRecordingCutsTheCallWhereTheSpeakerChanges()
    {
        registerStreamingCodex();
        QPointer<FakeSpeakerTracker> tracker;
        trackSpeakersWith(tracker);
        SettingsStore settings;
        settings.edit([](AppSettings &draft) { draft.recording.first = ServiceChoice{QStringLiteral("codex")}; return true; });
        QPointer<FakeAudioInput> microphone;
        QPointer<FakeAudioInput> systemAudio;
        RecordingSession recording(
            &settings, m_registry.get(),
            [&](QObject *parent) { return microphone = new FakeAudioInput(parent); },
            [&](QObject *parent) { return systemAudio = new FakeAudioInput(parent); });
        QSignalSpy stopped(&recording, &RecordingSession::stopped);
        QSignalSpy lines(&recording, &RecordingSession::lineWritten);
        QString error;
        const QString path = startRecording(recording, QString(), &error);
        QVERIFY2(!path.isEmpty(), qPrintable(error));
        FakeSpeechTranscriber *me = streamingCodexes().at(0);
        FakeSpeechTranscriber *them = streamingCodexes().at(1);
        QList<qsizetype> msAtEnds;
        const QStringList said{QStringLiteral("Who has the release?"), QStringLiteral("I do.")};
        them->onEndUtterance = [&] {
            msAtEnds << byteCount(them->audioChunks) / 32;
            them->emitFinalText(said.value(msAtEnds.size() - 1));
        };

        microphone->pushAudio(microphoneChunk(8000));
        for (int i = 0; i < 40; ++i) {
            systemAudio->pushAudio(microphoneChunk(4000));
        }
        QTRY_VERIFY_WITH_TIMEOUT(!me->audioChunks.isEmpty(), 5000);
        QVERIFY(them->audioChunks.isEmpty());
        tracker->settle({{0, 2000, 1}, {2000, 4000, 2, true}});
        QTRY_COMPARE_WITH_TIMEOUT(recordedLines(path), QStringList{QStringLiteral("Speaker 1: Who has the release?")}, 5000);
        QCOMPARE(msAtEnds, QList<qsizetype>{2000});
        const QList<RecordingSpeaker> speakers = recording.speakers();
        QCOMPARE(speakers.size(), 3);
        QCOMPARE(speakers.at(0).speaker, QStringLiteral("me"));
        QCOMPARE(speakers.at(1).speaker, QStringLiteral("Speaker 1"));
        QVERIFY(!speakers.at(1).turns.last().open);
        QCOMPARE(speakers.at(2).turns.last().endMs - speakers.at(2).turns.last().startMs, 2000);
        QVERIFY(speakers.at(2).turns.last().open);
        // Named while it runs, both of them, one before saying a word.
        recording.renameSpeaker(QStringLiteral("Speaker 1"), QStringLiteral("Priya Raman"));
        recording.renameSpeaker(QStringLiteral("Speaker 2"), QStringLiteral("Tomas"));
        QCOMPARE(recordedLines(path), QStringList{QStringLiteral("Priya Raman: Who has the release?")});
        QCOMPARE(recording.speakers().at(1).speaker, QStringLiteral("Priya Raman"));
        recording.stop();
        QTRY_COMPARE_WITH_TIMEOUT(stopped.count(), 1, 5000);
        QCOMPARE(recordedLines(path), QStringList({QStringLiteral("Priya Raman: Who has the release?"),
                                                   QStringLiteral("Tomas: I do.")}));
        QCOMPARE(msAtEnds, (QList<qsizetype>{2000, 4000}));
        // Each line knows when it was spoken, however late its text came.
        const auto first = lines.at(0).first().value<HistoryLine>();
        const auto second = lines.at(1).first().value<HistoryLine>();
        QCOMPARE(first.startMs, speakers.at(1).turns.first().startMs);
        QCOMPARE(first.endMs - first.startMs, 2000);
        QCOMPARE(second.startMs - first.startMs, 2000);
        QCOMPARE(second.endMs - second.startMs, 2000);
    }

    // In a room one microphone hears everyone: they are told apart in it, nobody
    // is me, and the computer's own sound isn't recorded. Paused, nothing is
    // heard until it goes on.
    void aRoomIsHeardByOneMicrophoneAndPauses()
    {
        registerStreamingCodex();
        QPointer<FakeSpeakerTracker> tracker;
        trackSpeakersWith(tracker);
        SettingsStore settings;
        settings.edit([](AppSettings &draft) { draft.recording.first = ServiceChoice{QStringLiteral("codex")}; return true; });
        QPointer<FakeAudioInput> microphone;
        bool heardComputer = false;
        RecordingSession recording(
            &settings, m_registry.get(), [&](QObject *parent) { return microphone = new FakeAudioInput(parent); },
            [&](QObject *parent) { heardComputer = true; return new FakeAudioInput(parent); });
        QSignalSpy stopped(&recording, &RecordingSession::stopped);
        std::optional<QString> outcome;
        const QTemporaryDir folder;
        const QString path = folder.filePath(QStringLiteral("room.md"));
        recording.start({.path = path, .room = true}, [&](const QString &error) { outcome = error; });
        QTRY_VERIFY_WITH_TIMEOUT(outcome.has_value(), 5000);
        QCOMPARE(*outcome, QString());
        QVERIFY(!heardComputer);
        QVERIFY(recording.speakers().isEmpty());
        FakeSpeechTranscriber *room = streamingCodexes().first();
        QList<int> loudest;
        room->onEndUtterance = [&] {
            const QByteArray heard = std::exchange(room->audioChunks, {}).join();
            const auto *samples = reinterpret_cast<const qint16 *>(heard.constData());
            loudest << *std::max_element(samples, samples + heard.size() / 2);
            room->emitFinalText(QStringLiteral("Words %1.").arg(loudest.size()));
        };
        const auto hear = [&](int chunks, qint16 level) {
            for (int i = 0; i < chunks; ++i) {
                microphone->pushAudio(microphoneChunk(level));
            }
        };
        hear(10, 4000);
        hear(10, 0);
        recording.setPaused(true);
        QVERIFY(recording.isPaused());
        hear(20, 9000);
        recording.setPaused(false);
        hear(10, 5000);
        hear(20, 0);
        tracker->settle({{0, 1000, 1}, {4000, 5000, 2}});
        QTRY_COMPARE_WITH_TIMEOUT(loudest, (QList<int>{4000, 5000}), 5000);
        QCOMPARE(recordedLines(path), QStringList({QStringLiteral("Speaker 1: Words 1."), QStringLiteral("Speaker 2: Words 2.")}));
        QCOMPARE(recording.speakers().size(), 2);
        recording.stop();
        QTRY_COMPARE_WITH_TIMEOUT(stopped.count(), 1, 5000);
        QVERIFY(stopped.first().first().value<RecordingStatus>().room);
    }

    // The call comes in bursts, as its speakers are settled, and a wait for the
    // next one is no pause in the speech.
    void aWaitForTheSpeakersDoesNotEndAnUtterance()
    {
        registerStreamingCodex();
        QPointer<FakeSpeakerTracker> tracker;
        trackSpeakersWith(tracker);
        SettingsStore settings;
        settings.edit([](AppSettings &draft) { draft.recording.first = ServiceChoice{QStringLiteral("codex")}; return true; });
        QPointer<FakeAudioInput> systemAudio;
        RecordingSession recording(
            &settings, m_registry.get(), [](QObject *parent) { return new FakeAudioInput(parent); },
            [&](QObject *parent) { return systemAudio = new FakeAudioInput(parent); });
        QString error;
        QVERIFY2(!startRecording(recording, QString(), &error).isEmpty(), qPrintable(error));
        FakeSpeechTranscriber *them = streamingCodexes().at(1);
        QList<qsizetype> msAtEnds;
        them->onEndUtterance = [&] { msAtEnds << byteCount(them->audioChunks) / 32; };
        const auto hear = [&](int chunks, qint16 level) {
            for (int i = 0; i < chunks; ++i) {
                systemAudio->pushAudio(microphoneChunk(level));
            }
        };
        hear(20, 4000);
        tracker->settle({{0, 2000, 1, true}});
        QTest::qWait(1200);
        QCOMPARE(msAtEnds, QList<qsizetype>());
        // A pause in the audio ends it, however fast the audio comes.
        hear(10, 4000);
        hear(20, 0);
        tracker->settle({{0, 3000, 1}});
        QTRY_COMPARE_WITH_TIMEOUT(msAtEnds, QList<qsizetype>{3800}, 5000);
        // Someone too quiet to count as voice is heard, as the tracker is sure
        // of them.
        hear(10, 100);
        hear(20, 0);
        tracker->settle({{0, 3000, 1}, {5000, 6000, 2}});
        QTRY_COMPARE_WITH_TIMEOUT(msAtEnds, (QList<qsizetype>{3800, 6800}), 5000);
    }

    // A word too short to tell whose it is belongs to the only other person on
    // the call.
    void aShortWordIsTheOnlyOtherPersons()
    {
        registerStreamingCodex();
        QPointer<FakeSpeakerTracker> tracker;
        trackSpeakersWith(tracker);
        SettingsStore settings;
        settings.edit([](AppSettings &draft) { draft.recording.first = ServiceChoice{QStringLiteral("codex")}; return true; });
        QPointer<FakeAudioInput> systemAudio;
        RecordingSession recording(
            &settings, m_registry.get(), [](QObject *parent) { return new FakeAudioInput(parent); },
            [&](QObject *parent) { return systemAudio = new FakeAudioInput(parent); });
        QString error;
        const QString path = startRecording(recording, QString(), &error);
        QVERIFY2(!path.isEmpty(), qPrintable(error));
        FakeSpeechTranscriber *them = streamingCodexes().at(1);
        them->onEndUtterance = [&] { them->emitFinalText(QStringLiteral("Words.")); };
        for (int chunk = 0; chunk < 61; ++chunk) {
            systemAudio->pushAudio(microphoneChunk(chunk < 20 || chunk == 40 ? 4000 : 0));
        }
        tracker->settle({{0, 2000, 1}, {20000, 20000, 1}});
        QTRY_COMPARE_WITH_TIMEOUT(recordedLines(path), QStringList(2, QStringLiteral("Speaker 1: Words.")), 5000);
    }

    // A line ends where the speech does, not with the pause that ended it.
    void aLineEndsWithTheSpeech()
    {
        registerStreamingCodex();
        QPointer<FakeSpeakerTracker> tracker;
        trackSpeakersWith(tracker);
        SettingsStore settings;
        settings.edit([](AppSettings &draft) { draft.recording.first = ServiceChoice{QStringLiteral("codex")}; return true; });
        QPointer<FakeAudioInput> microphone;
        QPointer<FakeAudioInput> systemAudio;
        RecordingSession recording(
            &settings, m_registry.get(), [&](QObject *parent) { return microphone = new FakeAudioInput(parent); },
            [&](QObject *parent) { return systemAudio = new FakeAudioInput(parent); });
        QSignalSpy lines(&recording, &RecordingSession::lineWritten);
        QString error;
        QVERIFY2(!startRecording(recording, QString(), &error).isEmpty(), qPrintable(error));
        for (FakeSpeechTranscriber *side : streamingCodexes()) {
            side->onEndUtterance = [side] { side->emitFinalText(QStringLiteral("Yes.")); };
        }
        for (AudioInput *input : {static_cast<AudioInput *>(microphone), static_cast<AudioInput *>(systemAudio)}) {
            for (int chunk = 0; chunk < 25; ++chunk) {
                static_cast<FakeAudioInput *>(input)->pushAudio(microphoneChunk(chunk < 5 ? 4000 : 0));
            }
        }
        tracker->settle({{0, 500, 1}});
        QTRY_COMPARE_WITH_TIMEOUT(lines.count(), 2, 5000);
        for (const QList<QVariant> &written : std::as_const(lines)) {
            const auto line = written.first().value<HistoryLine>();
            QVERIFY2(line.endMs - line.startMs == 500, qPrintable(QStringLiteral("%1: %2").arg(line.speaker).arg(line.endMs - line.startMs)));
        }
    }

    // What was written before the tracker knew anyone is the only other
    // person's too, in the file as well.
    void theFirstWordsAreTheOnlyOtherPersons()
    {
        registerStreamingCodex();
        QPointer<FakeSpeakerTracker> tracker;
        trackSpeakersWith(tracker);
        SettingsStore settings;
        settings.edit([](AppSettings &draft) { draft.recording.first = ServiceChoice{QStringLiteral("codex")}; return true; });
        QPointer<FakeAudioInput> systemAudio;
        RecordingSession recording(
            &settings, m_registry.get(), [](QObject *parent) { return new FakeAudioInput(parent); },
            [&](QObject *parent) { return systemAudio = new FakeAudioInput(parent); });
        QSignalSpy renamed(&recording, &RecordingSession::speakerRenamed);
        QString error;
        const QString path = startRecording(recording, QString(), &error);
        QVERIFY2(!path.isEmpty(), qPrintable(error));
        FakeSpeechTranscriber *them = streamingCodexes().at(1);
        them->onEndUtterance = [&] { them->emitFinalText(QStringLiteral("Words.")); };
        for (int chunk = 0; chunk < 80; ++chunk) {
            systemAudio->pushAudio(microphoneChunk(chunk < 5 ? 4000 : 0));
        }
        QTRY_COMPARE_WITH_TIMEOUT(recordedLines(path), QStringList{QStringLiteral("them: Words.")}, 5000);
        tracker->settle({{0, 500, 1}});
        QCOMPARE(recordedLines(path), QStringList{QStringLiteral("Speaker 1: Words.")});
        QCOMPARE(renamed.first(), (QVariantList{QStringLiteral("them"), QStringLiteral("Speaker 1")}));
    }

    // The one on the call named before saying a word has that name, and keeps it
    // where nobody can be told apart.
    void whoeverIsNamedFirstKeepsTheName_data()
    {
        QTest::addColumn<bool>("toldApart");
        QTest::newRow("told apart") << true;
        QTest::newRow("the tracker failed") << false;
    }
    void whoeverIsNamedFirstKeepsTheName()
    {
        QFETCH(bool, toldApart);
        registerStreamingCodex();
        QPointer<FakeSpeakerTracker> tracker;
        trackSpeakersWith(tracker);
        SettingsStore settings;
        settings.edit([](AppSettings &draft) { draft.recording.first = ServiceChoice{QStringLiteral("codex")}; return true; });
        QPointer<FakeAudioInput> systemAudio;
        RecordingSession recording(
            &settings, m_registry.get(), [](QObject *parent) { return new FakeAudioInput(parent); },
            [&](QObject *parent) { return systemAudio = new FakeAudioInput(parent); });
        QString error;
        const QString path = startRecording(recording, QString(), &error);
        QVERIFY2(!path.isEmpty(), qPrintable(error));
        FakeSpeechTranscriber *them = streamingCodexes().at(1);
        them->onEndUtterance = [&] { them->emitFinalText(QStringLiteral("Words.")); };
        if (!toldApart) {
            emit tracker->failed(QStringLiteral("Out of memory."));
        }
        recording.renameSpeaker(QStringLiteral("them"), QStringLiteral("Anna"));
        for (int chunk = 0; chunk < 30; ++chunk) {
            systemAudio->pushAudio(microphoneChunk(chunk < 10 ? 4000 : 0));
        }
        if (toldApart) {
            tracker->settle({{0, 1000, 1}});
        }
        QTRY_COMPARE_WITH_TIMEOUT(recordedLines(path), QStringList{QStringLiteral("Anna: Words.")}, 5000);
        QCOMPARE(recording.speakers().last().speaker, QStringLiteral("Anna"));
    }

    // The call's words wait six seconds at most for a computer too slow to tell
    // speakers apart as they talk, and stay the only other person's meanwhile.
    void aTrackerThatFallsBehindHoldsNothingUp()
    {
        registerStreamingCodex();
        QPointer<FakeSpeakerTracker> tracker;
        trackSpeakersWith(tracker);
        SettingsStore settings;
        settings.edit([](AppSettings &draft) { draft.recording.first = ServiceChoice{QStringLiteral("codex")}; return true; });
        QPointer<FakeAudioInput> systemAudio;
        RecordingSession recording(
            &settings, m_registry.get(), [](QObject *parent) { return new FakeAudioInput(parent); },
            [&](QObject *parent) { return systemAudio = new FakeAudioInput(parent); });
        QString error;
        const QString path = startRecording(recording, QString(), &error);
        QVERIFY2(!path.isEmpty(), qPrintable(error));
        FakeSpeechTranscriber *them = streamingCodexes().at(1);
        const auto hear = [&](int seconds, qint16 level) {
            for (int i = 0; i < seconds * 10; ++i) {
                systemAudio->pushAudio(microphoneChunk(level));
            }
        };
        hear(2, 4000);
        tracker->settle({{0, 2000, 1, true}});
        them->onEndUtterance = [them] { them->emitFinalText(QStringLiteral("Words.")); };
        hear(38, 0);
        hear(2, 4000);
        hear(8, 0);
        QTRY_COMPARE_WITH_TIMEOUT(byteCount(them->audioChunks) / 32, 44000, 15000);
        QTRY_COMPARE_WITH_TIMEOUT(recordedLines(path), QStringList(2, QStringLiteral("Speaker 1: Words.")), 5000);
        QCOMPARE(recording.speakers().size(), 2);
        // Once it has caught up, it tells them apart again.
        tracker->settle({{0, 2000, 1}, {40000, 42000, 2}});
        QCOMPARE(recording.speakers().last().speaker, QStringLiteral("Speaker 2"));
    }

    // Someone on the call shows as talking at once, as whoever spoke last, until
    // the tracker says who it is.
    void whoeverTalksShowsAtOnce()
    {
        registerStreamingCodex();
        QPointer<FakeSpeakerTracker> tracker;
        trackSpeakersWith(tracker);
        SettingsStore settings;
        settings.edit([](AppSettings &draft) { draft.recording.first = ServiceChoice{QStringLiteral("codex")}; return true; });
        QPointer<FakeAudioInput> systemAudio;
        RecordingSession recording(
            &settings, m_registry.get(), [](QObject *parent) { return new FakeAudioInput(parent); },
            [&](QObject *parent) { return systemAudio = new FakeAudioInput(parent); });
        QString error;
        QVERIFY2(!startRecording(recording, QString(), &error).isEmpty(), qPrintable(error));
        const auto hear = [&](int chunks, qint16 level) {
            for (int i = 0; i < chunks; ++i) {
                systemAudio->pushAudio(microphoneChunk(level));
            }
        };
        // Each one's turns, in ms from the call's start, + for who talks now.
        const auto spoken = [&] {
            QStringList found;
            qint64 from = -1;
            for (const RecordingSpeaker &speaker : recording.speakers().mid(1)) {
                QStringList turns;
                for (const SpeakerTurn &turn : speaker.turns) {
                    from = from < 0 ? turn.startMs : from;
                    turns << QStringLiteral("%1-%2%3").arg(turn.startMs - from).arg(turn.endMs - from).arg(turn.open ? "+" : "");
                }
                found << speaker.speaker + QLatin1Char(' ') + turns.join(QLatin1Char(' '));
            }
            return found;
        };
        QSignalSpy changed(&recording, &RecordingSession::speakersChanged);
        hear(2, 4000);
        QCOMPARE(changed.count(), 1);
        QCOMPARE(spoken(), QStringList{QStringLiteral("them 0-200+")});
        hear(8, 4000);
        hear(4, 0);
        QCOMPARE(spoken(), QStringList{QStringLiteral("them 0-1000")});
        tracker->settle({{0, 1000, 1}});
        hear(6, 0);
        hear(5, 4000);
        QCOMPARE(spoken(), QStringList{QStringLiteral("Speaker 1 0-1000 2000-2500+")});
        tracker->settle({{0, 1000, 1}, {2000, 2500, 2, true}});
        QCOMPARE(spoken(), QStringList({QStringLiteral("Speaker 1 0-1000"), QStringLiteral("Speaker 2 2000-2500+")}));
        hear(3, 4000);
        QCOMPARE(spoken().last(), QStringLiteral("Speaker 2 2000-2800+"));
        hear(4, 0);
        QCOMPARE(spoken().last(), QStringLiteral("Speaker 2 2000-2800"));
    }

    // Without what tells speakers apart, the call is written as "them" and all
    // of it still reaches the service.
    void aRecordingGoesOnWhenItsSpeakersCannotBeToldApart()
    {
        registerStreamingCodex();
        QPointer<FakeSpeakerTracker> tracker;
        trackSpeakersWith(tracker);
        SettingsStore settings;
        settings.edit([](AppSettings &draft) { draft.recording.first = ServiceChoice{QStringLiteral("codex")}; return true; });
        QPointer<FakeAudioInput> systemAudio;
        RecordingSession recording(
            &settings, m_registry.get(), [](QObject *parent) { return new FakeAudioInput(parent); },
            [&](QObject *parent) { return systemAudio = new FakeAudioInput(parent); });
        QString error;
        const QString path = startRecording(recording, QString(), &error);
        QVERIFY2(!path.isEmpty(), qPrintable(error));
        FakeSpeechTranscriber *them = streamingCodexes().at(1);
        them->onEndUtterance = [&] { them->emitFinalText(QStringLiteral("Hello.")); };
        systemAudio->pushAudio(microphoneChunk(4000));
        emit tracker->failed(QStringLiteral("Out of memory."));
        systemAudio->pushAudio(microphoneChunk(4000));
        for (int i = 0; i < 8; ++i) {
            systemAudio->pushAudio(microphoneChunk(0));
        }
        QTRY_COMPARE_WITH_TIMEOUT(recordedLines(path), QStringList{QStringLiteral("them: Hello.")}, 5000);
        QCOMPARE(byteCount(them->audioChunks) / 32, 1000);
    }

private:
    // tracker is the one a recording made last.
    void trackSpeakersWith(QPointer<FakeSpeakerTracker> &tracker)
    {
        m_registry->registerSpeakerTracker([&tracker](const LocalRunsOn &, SpeakerTracker::Mode, QObject *parent) {
            return tracker = new FakeSpeakerTracker(parent);
        });
    }
};

SPEECHER_TEST_SUITE(recording_speakers, RecordingSpeakersTests)

#include "test_recording_speakers.moc"
