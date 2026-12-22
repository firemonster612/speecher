#include "common/fake_platform.h"
#include "common/test_suites.h"
#include "common/transcription_fixtures.h"

#include "app/ApplicationController.h"
#include "core/SettingsStore.h"
#include "core/history/HistoryStore.h"
#include "providers/ProviderRegistry.h"
#include "providers/SpeechAudio.h"
#include "recording/RecordingPresentation.h"
#include "recording/SecondPass.h"

#include <QSignalSpy>
#include <QTemporaryDir>

using namespace speecher;
using namespace speecher::test;

namespace {

const QString kCodex = QStringLiteral("codex");

HistoryLine line(const QString &speaker, const QString &text, qint64 startMs, qint64 endMs)
{
    return {endMs + 400, speaker, text, startMs, endMs};
}

QByteArray tone(int ms, qint16 level)
{
    QByteArray pcm;
    for (int i = 0; i < ms * 16; ++i) {
        pcm.append(reinterpret_cast<const char *>(&level), 2);
    }
    return pcm;
}

// A provider that answers each stretch with how loud it was and how long.
void registerListener(ProviderRegistry &registry, QPointer<FakeSpeechTranscriber> *made = nullptr)
{
    registry.registerSpeechProvider({kCodex, QStringLiteral("Codex")}, [made](QObject *parent) {
        auto *codex = new FakeSpeechTranscriber(parent);
        codex->providerId = kCodex;
        codex->streamsFinals = true;
        codex->onStartAttempt = [codex] {
            codex->audioChunks.clear();
            codex->emitConnected();
        };
        codex->onFinishInput = [codex] {
            const QByteArray heard = codex->audioChunks.join();
            const auto *samples = reinterpret_cast<const qint16 *>(heard.constData());
            codex->emitFinalText(QStringLiteral("%1 for %2 ms")
                                     .arg(*std::max_element(samples, samples + heard.size() / 2) / 1000)
                                     .arg(heard.size() / 32 / 100 * 100));
        };
        if (made) {
            *made = codex;
        }
        return codex;
    });
}

// A call that ended after four seconds and waits for pass.
qint64 finishedCall(HistoryStore &history, const QString &audio, const HistorySecondPass &pass,
                    const QString &transcript = {}, const QString &said = QStringLiteral("uses a coat"))
{
    HistoryEntry entry;
    entry.kind = HistoryKind::Recording;
    entry.startedAt = QDateTime::currentDateTime();
    entry.transcriptPath = transcript;
    entry.kept = HistoryKeep::Text;
    const qint64 id = history.add(entry);
    history.appendLine(id, line(QStringLiteral("Priya"), said, 1000, 2000));
    history.finishRecording(id, QDateTime::currentDateTime(), 4000, {}, audio);
    history.setSecondPass(id, pass);
    return id;
}

AppSettings listeningWith(const QString &service)
{
    AppSettings settings;
    settings.speech.services.order = {service};
    return settings;
}

} // namespace

class SecondPassTests : public QObject {
    Q_OBJECT

private slots:
    void init()
    {
        SettingsStore settings;
        settings.raw().clear();
    }

    // A pause ends an utterance, and speech with none is cut where it is
    // quietest rather than in a word.
    void speechIsCutAtItsPauses()
    {
        UtteranceCutter cutter(5);
        cutter.add(tone(600, 0) + tone(1200, 8000) + tone(300, 0) + tone(900, 8000) + tone(1500, 0));
        cutter.add(tone(18000, 8000) + tone(300, 3000) + tone(12000, 8000));
        const QList<HeardPart> found = cutter.utterances();
        QCOMPARE(found.size(), 3);
        QCOMPARE(found.at(0).startMs, 600);
        QCOMPARE(found.at(0).endMs, 3000);
        QCOMPARE(found.at(1).startMs, 4500);
        QVERIFY2(qAbs(found.at(1).endMs - 22500) <= 30, qPrintable(QString::number(found.at(1).endMs)));
        QCOMPARE(found.at(2).startMs, found.at(1).endMs);
        QCOMPARE(found.at(2).endMs, 34800);

        // Someone too quiet to count as voice is heard where the tracker is
        // sure of them.
        UtteranceCutter quiet(5);
        quiet.add(tone(3000, 300));
        QVERIFY(quiet.utterances().isEmpty());
        const QList<HeardPart> quietly = quiet.utterances({{600, 1200, 1}});
        QCOMPARE(quietly.size(), 1);
        QCOMPARE(quietly.first().startMs, 600);
        QCOMPARE(quietly.first().endMs, 1200);
    }

    // A microphone turned down hears speech far under the threshold, but well
    // over its background. A click is as loud and too short, and the call's
    // echo is quieter than the call.
    void aQuietMicrophoneIsHeard()
    {
        UtteranceCutter mine(2);
        UtteranceCutter call(2);
        mine.add(tone(3000, 13) + tone(1500, 200) + tone(3000, 13) + tone(60, 200) + tone(3000, 13) + tone(1500, 200));
        call.add(tone(10560, 0) + tone(1500, 8000));
        const QList<HeardPart> found = mine.utterances({}, &call);
        QCOMPARE(found.size(), 1);
        QCOMPARE(found.first().startMs, 3000);
        QCOMPARE(found.first().endMs, 4500);
    }

    // Names, given or not, stay with whoever spoke then. Someone the call
    // missed, or never told apart, gets a number nobody has; a line that says
    // what happened stays where it was.
    void namesOutliveTheWords()
    {
        const QList<HistoryLine> live{
            line(QStringLiteral("me"), QStringLiteral("hollow"), 0, 1000),
            line(QStringLiteral("Priya"), QStringLiteral("uses a coat"), 1000, 4000),
            {5000, QStringLiteral("me"), QStringLiteral("(dictating)")},
            line(QStringLiteral("Speaker 1"), QStringLiteral("yes"), 6000, 7000),
        };
        const QList<HeardPart> heard{
            {.mine = true, .startMs = 0, .endMs = 1000, .text = QStringLiteral("Hello.")},
            {.startMs = 900, .endMs = 4100, .speaker = 1, .text = QStringLiteral("Uses a code.")},
            {.startMs = 6000, .endMs = 7000, .speaker = 2, .text = QStringLiteral("Yes.")},
            {.startMs = 8000, .endMs = 9000, .speaker = 1, .text = QStringLiteral("Good.")},
            {.startMs = 9000, .endMs = 9500, .speaker = 3, .text = QStringLiteral("Bye.")},
            {.startMs = 9600, .endMs = 9900, .speaker = 3},
        };
        QStringList lines;
        for (const HistoryLine &said : secondPassLines(live, heard)) {
            lines << said.speaker + QStringLiteral(": ") + said.text;
        }
        QCOMPARE(lines, QStringList({QStringLiteral("me: Hello."), QStringLiteral("Priya: Uses a code."),
                                     QStringLiteral("me: (dictating)"), QStringLiteral("Speaker 1: Yes."),
                                     QStringLiteral("Priya: Good."), QStringLiteral("Speaker 2: Bye.")}));
        // The call as one, told apart only now.
        QCOMPARE(secondPassLines({line(QStringLiteral("them"), QStringLiteral("yes"), 6000, 7000)}, heard).at(2).speaker,
                 QStringLiteral("Speaker 2"));
    }

    // Words too short to tell whose they are belong to the only other person
    // there, and someone who only paused goes on in the same line.
    void onePersonOnTheCallIsOnePerson()
    {
        const QList<HeardPart> heard{
            {.startMs = 0, .endMs = 240, .text = QStringLiteral("Hey.")},
            {.startMs = 1500, .endMs = 4000, .speaker = 1, .text = QStringLiteral("Can you see")},
            {.startMs = 5000, .endMs = 7000, .speaker = 1, .text = QStringLiteral("my screen?")},
            {.mine = true, .startMs = 7100, .endMs = 7400, .text = QStringLiteral("Yes.")},
            {.startMs = 7500, .endMs = 7700, .text = QStringLiteral("Good.")},
            {.startMs = 9800, .endMs = 11000, .speaker = 1, .text = QStringLiteral("Then let's start.")},
        };
        QStringList lines;
        for (const HistoryLine &said : secondPassLines({}, heard)) {
            lines << QStringLiteral("%1-%2 %3: %4").arg(said.startMs).arg(said.endMs).arg(said.speaker, said.text);
        }
        QCOMPARE(lines, QStringList({QStringLiteral("0-7000 Speaker 1: Hey. Can you see my screen?"),
                                     QStringLiteral("7100-7400 me: Yes."), QStringLiteral("7500-7700 Speaker 1: Good."),
                                     QStringLiteral("9800-11000 Speaker 1: Then let's start.")}));
    }

    // Among several people, a word nobody could tell the voice of is someone's,
    // not one more person's, and names nobody.
    void aWordCanBeSomeones()
    {
        const QList<HeardPart> heard{{.startMs = 0, .endMs = 1000, .speaker = 1, .text = QStringLiteral("Hello.")},
                                     {.startMs = 3000, .endMs = 4000, .speaker = 2, .text = QStringLiteral("Hi.")},
                                     {.startMs = 6000, .endMs = 6100, .text = QStringLiteral("Mm.")},
                                     {.startMs = 9000, .endMs = 9900, .speaker = 3, .text = QStringLiteral("Bye.")}};
        QCOMPARE(secondPassLines({{4000, QStringLiteral("Priya"), QStringLiteral("hi"), 3000, 4000},
                                  {9900, QStringLiteral("Someone"), QStringLiteral("bye"), 9000, 9900}},
                                 heard),
                 (QList<HistoryLine>{{0, QStringLiteral("Speaker 1"), QStringLiteral("Hello."), 0, 1000},
                                     {3000, QStringLiteral("Priya"), QStringLiteral("Hi."), 3000, 4000},
                                     {6000, QStringLiteral("Someone"), QStringLiteral("Mm."), 6000, 6100},
                                     {9000, QStringLiteral("Speaker 2"), QStringLiteral("Bye."), 9000, 9900}}));
    }

    // What the pass hears nothing in keeps the words from the call, unless
    // they are too short to be more than a sound.
    void whatThePassHearsNothingInStays_data()
    {
        QTest::addColumn<QList<HistoryLine>>("live");
        QTest::addColumn<QList<HeardPart>>("heard");
        QTest::addColumn<QStringList>("said");
        const QString priya = QStringLiteral("Priya");
        const QString me = QStringLiteral("me");
        const HistoryLine asked = line(priya, QStringLiteral("shall we meet"), 0, 2000);
        const HeardPart meet{.startMs = 0, .endMs = 2000, .speaker = 1, .text = QStringLiteral("Shall we meet?")};
        const QString met = QStringLiteral("Priya: Shall we meet?");
        QTest::newRow("their words") << QList<HistoryLine>{asked, line(priya, QStringLiteral("yeah Thursday works"), 5000, 6500)}
                                     << QList<HeardPart>{meet, {.startMs = 5000, .endMs = 6500, .speaker = 1}}
                                     << QStringList{met, QStringLiteral("Priya: yeah Thursday works")};
        QTest::newRow("my words under theirs")
            << QList<HistoryLine>{line(priya, QStringLiteral("shall we meet"), 0, 5000), line(me, QStringLiteral("no wait a moment"), 1000, 2200)}
            << QList<HeardPart>{{.startMs = 0, .endMs = 5000, .speaker = 1, .text = QStringLiteral("Shall we meet?")},
                                {.mine = true, .startMs = 1000, .endMs = 1700}}
            << QStringList{met, QStringLiteral("me: no wait a moment")};
        QTest::newRow("a short reply, written") << QList<HistoryLine>{asked, line(me, QStringLiteral("yes"), 2600, 3900)}
                                                << QList<HeardPart>{meet, {.mine = true, .startMs = 2600, .endMs = 3100, .text = QStringLiteral("Yes.")}}
                                                << QStringList{met, QStringLiteral("me: Yes.")};
        QTest::newRow("a sound") << QList<HistoryLine>{asked, line(priya, QStringLiteral("um"), 9000, 9300)}
                                 << QList<HeardPart>{meet, {.startMs = 9000, .endMs = 9300, .speaker = 1}} << QStringList{met};
        QTest::newRow("the only other person's") << QList<HistoryLine>{asked, line(QStringLiteral("Speaker 2"), QStringLiteral("yeah Thursday works"), 5000, 6500)}
                                                 << QList<HeardPart>{meet} << QStringList{met, QStringLiteral("Priya: yeah Thursday works")};
    }
    void whatThePassHearsNothingInStays()
    {
        QFETCH(QList<HistoryLine>, live);
        QFETCH(QList<HeardPart>, heard);
        QStringList written;
        for (const HistoryLine &line : secondPassLines(live, heard)) {
            written << line.speaker + QStringLiteral(": ") + line.text;
        }
        QTEST(written, "said");
    }

    // A quick reply in the middle of someone's sentence is whoever's said it,
    // also where a live line gives all of it to one of them.
    void aQuickReplyIsTheirs()
    {
        const QString text = QStringLiteral("So we ship on Monday, yeah. And then we rest.");
        const QList<TranscriptSegment> words{{1000, 1200, "So"}, {1200, 1400, "we"}, {1400, 1700, "ship"},
                                             {1700, 1800, "on"}, {1800, 2300, "Monday,"}, {2480, 2700, "yeah."},
                                             {2900, 3100, "And"}, {3100, 3300, "then"}, {3300, 3400, "we"},
                                             {3400, 3900, "rest."}};
        const QList<SpeakerTurn> turns{{1000, 2350, 1}, {2500, 2750, 2}, {2900, 4000, 1}};
        const HeardPart whole{.startMs = 900, .endMs = 4000, .speaker = 1};
        const QList<HeardPart> parts = partsByWord(whole, text, words, turns);
        QStringList said;
        for (const HistoryLine &line : secondPassLines({line(QStringLiteral("Priya"), text, 900, 4000),
                                                        line(QStringLiteral("Tom"), QStringLiteral("Hi."), 5000, 6000)},
                                                       parts + QList<HeardPart>{{.startMs = 5000, .endMs = 6000, .speaker = 2,
                                                                                 .text = QStringLiteral("Hi.")}})) {
            said << QStringLiteral("%1-%2 %3: %4").arg(line.startMs).arg(line.endMs).arg(line.speaker, line.text);
            // Its time is when they began to say it.
            QCOMPARE(line.atMs, line.startMs);
        }
        QCOMPARE(said, QStringList({QStringLiteral("900-2300 Priya: So we ship on Monday,"),
                                    QStringLiteral("2480-2700 Tom: yeah."), QStringLiteral("2900-4000 Priya: And then we rest."),
                                    QStringLiteral("5000-6000 Tom: Hi.")}));
        // Words that aren't the text's say nothing.
        QVERIFY(partsByWord(whole, QStringLiteral("Something else."), words, turns).isEmpty());
    }

    // What someone on the call says while the microphone's owner talks stays
    // theirs, and "me" goes on only where the person said a voice there is them.
    void talkingOverSomeoneIsNotBeingThem_data()
    {
        QTest::addColumn<QString>("live");
        QTest::addColumn<QString>("after");
        QTest::newRow("told apart") << "Speaker 1" << "Speaker 1";
        QTest::newRow("the call as one") << "them" << "Speaker 1";
        QTest::newRow("said to be me") << "me" << "me";
    }
    void talkingOverSomeoneIsNotBeingThem()
    {
        QFETCH(QString, live);
        QFETCH(QString, after);
        const QList<HeardPart> heard{
            {.startMs = 0, .endMs = 5000, .speaker = 1, .text = QStringLiteral("So that is the plan.")},
            {.mine = true, .startMs = 6000, .endMs = 10000, .text = QStringLiteral("I would start on Monday.")},
            {.startMs = 7000, .endMs = 7600, .speaker = 1, .text = QStringLiteral("Mm-hm.")},
        };
        const QList<HistoryLine> lines = secondPassLines(
            {line(live, QStringLiteral("so that is a plan"), 0, 5000),
             line(QStringLiteral("me"), QStringLiteral("I would start Monday"), 6000, 10000)}, heard);
        QCOMPARE(lines.size(), 3);
        QCOMPARE(lines.at(0).speaker, after);
        QCOMPARE(lines.at(1).speaker, QStringLiteral("me"));
        QCOMPARE(lines.at(2).text, QStringLiteral("Mm-hm."));
        QCOMPARE(lines.at(2).speaker, after);
    }

    // The audio file goes to the model a stretch at a time, each from the side
    // it was said on and cut where the speaker changes.
    void eachStretchIsHeardOnItsOwn()
    {
        const QTemporaryDir folder;
        const QString path = folder.filePath(QStringLiteral("call.wav"));
        writeCall(path, 9000, {{0, 1000, 2000}, {1, 3000, 5000, 12000}, {1, 5000, 7000, 16000}});
        ProviderRegistry registry;
        registerListener(registry);
        registry.registerSpeakerTracker([](const LocalRunsOn &, SpeakerTracker::Mode mode, QObject *parent) {
            auto *tracker = new FakeSpeakerTracker(parent);
            tracker->turns = {{3000, 5000, 1}, {5000, 7000, 2}};
            return mode == SpeakerTracker::Mode::Background ? tracker : nullptr;
        });
        SecondPass pass(path, false, listeningWith(kCodex), &registry);
        QSignalSpy finished(&pass, &SecondPass::finished);
        QSignalSpy failed(&pass, &SecondPass::failed);
        pass.start();
        QTRY_VERIFY_WITH_TIMEOUT(finished.count() + failed.count() > 0, 10000);
        QCOMPARE(failed.count(), 0);
        const auto heard = finished.first().first().value<QList<HeardPart>>();
        QCOMPARE(heard.size(), 3);
        QVERIFY(heard.at(0).mine);
        // Its 300 ms of quiet on either side goes with it.
        QCOMPARE(heard.at(0).text, QStringLiteral("8 for 1600 ms"));
        QCOMPARE(heard.at(1).speaker, 1);
        QVERIFY2(heard.at(1).text.endsWith(QStringLiteral("for 2600 ms")), qPrintable(heard.at(1).text));
        QCOMPARE(heard.at(2).speaker, 2);
        QCOMPARE(heard.at(2).text, QStringLiteral("16 for 2600 ms"));
        QCOMPARE(pass.progress(), 1.0);

        // A model that says when each word was spoken hears both at once.
        registry.registerSpeechProvider({kCodex, QStringLiteral("Codex")}, [](QObject *parent) {
            auto *timed = new FakeSpeechTranscriber(parent);
            timed->providerId = kCodex;
            timed->streamsFinals = true;
            timed->onStartAttempt = [timed] {
                timed->audioChunks.clear();
                timed->emitConnected();
            };
            timed->onFinishInput = [timed] {
                if (timed->audioChunks.join().size() < 4 * kSpeechBytesPerSecond) {
                    timed->emitFinalText(QStringLiteral("Mine."));
                    return;
                }
                emit timed->attemptSegments(timed->currentAttemptId, {{300, 2000, QStringLiteral("Ready?")},
                                                               {2500, 4000, QStringLiteral("Yes.")}});
                timed->emitFinalText(QStringLiteral("Ready? Yes."));
            };
            return timed;
        });
        SecondPass byWord(path, false, listeningWith(kCodex), &registry);
        QSignalSpy byWordFinished(&byWord, &SecondPass::finished);
        byWord.start();
        QTRY_COMPARE_WITH_TIMEOUT(byWordFinished.count(), 1, 10000);
        QStringList said;
        for (const HeardPart &part : byWordFinished.first().first().value<QList<HeardPart>>()) {
            said << QStringLiteral("%1: %2").arg(part.speaker.value_or(0)).arg(part.text);
        }
        QCOMPARE(said, QStringList({QStringLiteral("0: Mine."), QStringLiteral("1: Ready?"), QStringLiteral("2: Yes.")}));

        // One that skips what the second person said is asked for that alone,
        // once, and what it hears around that is not written twice.
        registry.registerSpeechProvider({kCodex, QStringLiteral("Codex")}, [](QObject *parent) {
            auto *skips = new FakeSpeechTranscriber(parent);
            skips->providerId = kCodex;
            skips->streamsFinals = true;
            skips->onStartAttempt = [skips] {
                skips->audioChunks.clear();
                skips->emitConnected();
            };
            skips->onFinishInput = [skips] {
                const qsizetype ms = skips->audioChunks.join().size() * 1000 / kSpeechBytesPerSecond;
                const auto answer = [skips](const QString &text, const QList<TranscriptSegment> &words) {
                    emit skips->attemptSegments(skips->currentAttemptId, words);
                    skips->emitFinalText(text);
                };
                if (ms < 2000) {
                    answer(QStringLiteral("Mine."), {{300, 1300, QStringLiteral("Mine.")}});
                } else if (ms < 4000) {
                    answer(QStringLiteral("Ready? Yes."), {{0, 250, QStringLiteral("Ready?")}, {400, 900, QStringLiteral("Yes.")}});
                } else {
                    answer(QStringLiteral("Ready?"), {{300, 2000, QStringLiteral("Ready?")}});
                }
            };
            return skips;
        });
        SecondPass skipping(path, false, listeningWith(kCodex), &registry);
        QSignalSpy skippingFinished(&skipping, &SecondPass::finished);
        skipping.start();
        QTRY_COMPARE_WITH_TIMEOUT(skippingFinished.count(), 1, 10000);
        said.clear();
        for (const HeardPart &part : skippingFinished.first().first().value<QList<HeardPart>>()) {
            said << QStringLiteral("%1: %2").arg(part.speaker.value_or(0)).arg(part.text);
        }
        QCOMPARE(said, QStringList({QStringLiteral("0: Mine."), QStringLiteral("1: Ready?"), QStringLiteral("2: Yes.")}));

        // What I say while two people talk is heard whole.
        registerListener(registry);
        const QString overPath = folder.filePath(QStringLiteral("over.wav"));
        writeCall(overPath, 9000, {{0, 3500, 4500}, {1, 3000, 5000, 12000}, {1, 5000, 7000, 16000}});
        SecondPass over(overPath, false, listeningWith(kCodex), &registry);
        QSignalSpy overFinished(&over, &SecondPass::finished);
        over.start();
        QTRY_COMPARE_WITH_TIMEOUT(overFinished.count(), 1, 10000);
        const auto overHeard = overFinished.first().first().value<QList<HeardPart>>();
        const auto mine = std::ranges::find(overHeard, true, &HeardPart::mine);
        QVERIFY(mine != overHeard.end());
        QCOMPARE(mine->text, QStringLiteral("8 for 1600 ms"));

        // One microphone for a room: its side is where everyone is.
        registerListener(registry);
        const QString roomPath = folder.filePath(QStringLiteral("room.wav"));
        writeCall(roomPath, 8000, {{0, 3000, 5000, 12000}});
        SecondPass room(roomPath, true, listeningWith(kCodex), &registry);
        QSignalSpy roomFinished(&room, &SecondPass::finished);
        room.start();
        QTRY_COMPARE_WITH_TIMEOUT(roomFinished.count(), 1, 10000);
        const auto inRoom = roomFinished.first().first().value<QList<HeardPart>>();
        QVERIFY(!inRoom.first().mine);
        QCOMPARE(inRoom.first().speaker, 1);
        QCOMPARE(inRoom.first().text, QStringLiteral("12 for 2600 ms"));
    }

    // A pass that lets others go first starts nothing new, but one with nothing
    // left to write ends all the same.
    void aPassThatGivesWayStillEnds()
    {
        const QTemporaryDir folder;
        ProviderRegistry registry;
        QPointer<FakeSpeechTranscriber> codex;
        registerListener(registry, &codex);
        const auto pass = [&](const QString &name, const QList<Said> &said) {
            const QString path = folder.filePath(name);
            writeCall(path, 4000, said);
            return std::make_unique<SecondPass>(path, false, listeningWith(kCodex), &registry);
        };
        const auto silent = pass(QStringLiteral("silent.wav"), {});
        QSignalSpy silentFinished(silent.get(), &SecondPass::finished);
        silent->setWaiting(true);
        silent->start();
        QTRY_COMPARE_WITH_TIMEOUT(silentFinished.count(), 1, 5000);
        silent->setWaiting(false);
        QCOMPARE(silentFinished.count(), 1);

        const auto spoken = pass(QStringLiteral("spoken.wav"), {{1, 1000, 2000}});
        QSignalSpy spokenFinished(spoken.get(), &SecondPass::finished);
        spoken->setWaiting(true);
        spoken->start();
        QTest::qWait(500);
        QCOMPARE(spokenFinished.count(), 0);
        QVERIFY(!codex || codex->audioChunks.isEmpty());
        // Something starts while the last of it is being written.
        spoken->setWaiting(false);
        QTRY_VERIFY_WITH_TIMEOUT(codex && !codex->audioChunks.isEmpty(), 5000);
        spoken->setWaiting(true);
        QTRY_COMPARE_WITH_TIMEOUT(spokenFinished.count(), 1, 5000);
        QCOMPARE(spokenFinished.first().first().value<QList<HeardPart>>().size(), 1);
    }

    // One that waits for a model goes on with another the person chooses, and
    // keeps nobody waiting behind it.
    void aWaitingPassFollowsTheChoiceOfModel()
    {
        const QTemporaryDir folder;
        const QString audio = folder.filePath(QStringLiteral("call.wav"));
        writeCall(audio, 4000, {{1, 1000, 2000}});
        ApplicationController controller(true, std::make_shared<FakePlatformComposition>(platformComposition()));
        const auto choose = [&](const ServiceChoice &second) {
            controller.settings()->edit([&](AppSettings &draft) { draft.recording.second = second; return true; });
        };
        choose({QStringLiteral("local"), QStringLiteral("cohere-2")});
        registerListener(*controller.providerRegistry());
        controller.providerRegistry()->registerSpeakerTracker({});
        HistoryStore &history = *controller.history();
        const auto state = [&](qint64 id) { return history.entry(id)->secondPass.state; };
        const qint64 first = finishedCall(history, audio, {.state = HistorySecondPass::State::Waiting});
        QTest::qWait(200);
        QCOMPARE(state(first), HistorySecondPass::State::Waiting);
        choose({kCodex});
        QTRY_COMPARE_WITH_TIMEOUT(state(first), HistorySecondPass::State::None, 5000);

        const qint64 here = finishedCall(history, audio, {.state = HistorySecondPass::State::Waiting, .onThisComputer = true});
        const qint64 later = finishedCall(history, audio, {.state = HistorySecondPass::State::Waiting});
        QTRY_COMPARE_WITH_TIMEOUT(state(later), HistorySecondPass::State::None, 5000);
        QCOMPARE(state(here), HistorySecondPass::State::Waiting);
        for (const qint64 id : {first, here, later}) {
            history.remove(id);
        }
    }

    // Speecher closing ends the pass under way, whose models would otherwise
    // still run as the graphics card is let go of.
    void aPassEndsWithSpeecher()
    {
        const QTemporaryDir folder;
        const QString audio = folder.filePath(QStringLiteral("call.wav"));
        writeCall(audio, 4000, {{1, 1000, 2000}});
        auto controller = std::make_unique<ApplicationController>(
            true, std::make_shared<FakePlatformComposition>(platformComposition()));
        controller->settings()->edit([](AppSettings &draft) { draft.recording.second = ServiceChoice{kCodex}; return true; });
        registerListener(*controller->providerRegistry());
        QPointer<SpeakerTracker> tracker;
        controller->providerRegistry()->registerSpeakerTracker([&](const LocalRunsOn &, SpeakerTracker::Mode, QObject *parent) {
            tracker = new FakeSpeakerTracker(parent);
            return tracker.data();
        });
        HistoryStore &history = *controller->history();
        const qint64 id = finishedCall(history, audio, {.state = HistorySecondPass::State::Waiting});
        QTRY_VERIFY(tracker);
        history.remove(id);
        controller.reset();
        QVERIFY(!tracker);
    }

    // Words the transcript refuses are no edit of the person's: the audio stays
    // for Try again.
    void wordsThatCannotBeSavedKeepTheAudio()
    {
        const QTemporaryDir folder;
        const QString audio = folder.filePath(QStringLiteral("call.wav"));
        writeCall(audio, 4000, {{1, 1000, 2000}});
        // Nothing can be written over a folder.
        const QString transcript = folder.filePath(QStringLiteral("call.md"));
        QVERIFY(QDir().mkpath(transcript));
        ApplicationController controller(true, std::make_shared<FakePlatformComposition>(platformComposition()));
        controller.settings()->edit([](AppSettings &draft) { draft.recording.second = ServiceChoice{kCodex}; return true; });
        registerListener(*controller.providerRegistry());
        controller.providerRegistry()->registerSpeakerTracker({});
        HistoryStore &history = *controller.history();
        const qint64 id = finishedCall(history, audio, {.state = HistorySecondPass::State::Waiting, .deletesAudio = true}, transcript);
        QTRY_VERIFY(history.entry(id)->secondPass.state != HistorySecondPass::State::Waiting);
        QCOMPARE(history.entry(id)->secondPass.state, HistorySecondPass::State::Failed);
        QVERIFY(!history.entry(id)->secondPass.problem.isEmpty());
        QVERIFY(QFile::exists(audio));
        history.remove(id);
    }

    // A finished meeting that waits is gone over: its file and History get the
    // new words under the names given, and audio kept only for this goes. A
    // failure leaves everything until Try again, and a file the person changed
    // is left alone.
    void aFinishedMeetingIsGoneOver_data()
    {
        QTest::addColumn<bool>("failsFirst");
        QTest::addColumn<bool>("edited");
        QTest::newRow("done") << false << false;
        QTest::newRow("tried again") << true << false;
        QTest::newRow("edited") << false << true;
    }
    void aFinishedMeetingIsGoneOver()
    {
        QFETCH(bool, failsFirst);
        QFETCH(bool, edited);
        const QTemporaryDir folder;
        const QString audio = folder.filePath(QStringLiteral("call.wav"));
        const QString path = folder.filePath(QStringLiteral("call.md"));
        writeCall(audio, 4000, {{1, 1000, 2000}});
        ApplicationController controller(true, std::make_shared<FakePlatformComposition>(platformComposition()));
        controller.settings()->edit([](AppSettings &draft) {
            draft.recording.second = ServiceChoice{kCodex};
            return true;
        });
        QPointer<FakeSpeechTranscriber> codex;
        registerListener(*controller.providerRegistry(), &codex);
        controller.providerRegistry()->registerSpeakerTracker({});
        QFile file(path);
        QVERIFY(file.open(QIODevice::WriteOnly));
        const QString before = QStringLiteral("[00:00:02] Priya: uses a coat");
        file.write(before.toUtf8() + '\n');
        file.close();
        HistoryStore &history = *controller.history();
        HistoryEntry entry;
        entry.kind = HistoryKind::Recording;
        entry.startedAt = QDateTime::currentDateTime();
        entry.transcriptPath = path;
        entry.kept = HistoryKeep::Text;
        const qint64 id = history.add(entry);
        history.appendLine(id, line(QStringLiteral("Priya"), QStringLiteral("uses a coat"), 1000, 2000));
        QVERIFY(history.finishRecording(id, QDateTime::currentDateTime(), 4000, {}, audio));
        if (edited) {
            QTest::qWait(20);
            QVERIFY(file.open(QIODevice::WriteOnly | QIODevice::Append));
            file.write("[00:00:03] Priya: and a hat\n");
            file.close();
        }
        if (failsFirst) {
            controller.providerRegistry()->registerSpeechProvider({kCodex, QStringLiteral("Codex")}, [](QObject *parent) {
                auto *down = new FakeSpeechTranscriber(parent);
                down->prepareFailure = ProviderFailure{ProviderFailureKind::Unavailable, QStringLiteral("It is down.")};
                return down;
            });
        }
        QVERIFY(history.setSecondPass(id, {.state = HistorySecondPass::State::Waiting, .deletesAudio = true}));
        if (failsFirst) {
            QTRY_COMPARE_WITH_TIMEOUT(history.entry(id)->secondPass.state, HistorySecondPass::State::Failed, 10000);
            QVERIFY2(history.entry(id)->secondPass.problem.contains(QStringLiteral("It is down.")),
                     qPrintable(history.entry(id)->secondPass.problem));
            QCOMPARE(readFile(path), before);
            QVERIFY(QFile::exists(audio));
            registerListener(*controller.providerRegistry(), &codex);
            QVERIFY(history.setSecondPass(id, {.state = HistorySecondPass::State::Waiting, .deletesAudio = true}));
        }
        QTRY_COMPARE_WITH_TIMEOUT(history.entry(id)->secondPass.state, HistorySecondPass::State::None, 10000);
        QVERIFY(!QFile::exists(audio));
        QCOMPARE(history.entry(id)->audioPath, QString());
        if (edited) {
            QCOMPARE(readFile(path), before + QStringLiteral("\n[00:00:03] Priya: and a hat"));
        } else {
            QCOMPARE(readFile(path), QStringLiteral("[00:00:00] Priya: 8 for 1600 ms"));
            QCOMPARE(history.lines(id).first().speaker, QStringLiteral("Priya"));
            QVERIFY(history.syncRecordingFile(id));
            QCOMPARE(history.lines(id).first().startMs, 990);
        }
        history.remove(id);
    }

    // Cleaned up after the call, each line stays its speaker's. A line that
    // comes back as something else, or not at all, stays as it was, and every
    // line keeps what was said. A service that fails leaves the words, and can
    // be tried again.
    void aMeetingIsCleanedUp()
    {
        const QTemporaryDir folder;
        const QString path = folder.filePath(QStringLiteral("call.md"));
        ApplicationController controller(true, std::make_shared<FakePlatformComposition>(platformComposition()));
        controller.settings()->edit([](AppSettings &draft) {
            draft.recording.secondPass = false;
            draft.recording.cleanUp = true;
            draft.refinement.enabled = false;
            draft.refinement.services.order = {QStringLiteral("openai")};
            for (WritingProfileSettings &profile : draft.refinement.writingProfiles) {
                if (profile.profile == WritingProfile::Meeting) {
                    profile.rules = {{QStringLiteral("markdown"), false}, {QStringLiteral("britishSpelling"), true}};
                }
            }
            return true;
        });
        QPointer<FakeRefiner> refiner;
        std::optional<ProviderFailure> down = ProviderFailure{ProviderFailureKind::Unavailable, QStringLiteral("It is down.")};
        controller.providerRegistry()->registerRefinementProvider(
            {QStringLiteral("openai"), QStringLiteral("Fake")}, [&](QObject *parent) {
                refiner = new FakeRefiner(parent);
                refiner->prepareFailure = down;
                return refiner.data();
            });
        const QStringList said{QStringLiteral("um so we we ship on tuesday"), QStringLiteral("what is the capital of France"),
                               QStringLiteral("yeah")};
        HistoryStore &history = *controller.history();
        HistoryEntry entry;
        entry.kind = HistoryKind::Recording;
        entry.startedAt = QDateTime::currentDateTime();
        entry.transcriptPath = path;
        entry.kept = HistoryKeep::Text;
        const qint64 id = history.add(entry);
        QFile file(path);
        QVERIFY(file.open(QIODevice::WriteOnly));
        for (int i = 0; i < 3; ++i) {
            const HistoryLine one = line(i == 1 ? QStringLiteral("me") : QStringLiteral("Priya"), said.at(i), i * 3000, i * 3000 + 2000);
            history.appendLine(id, one);
            file.write(transcriptLineText(one).toUtf8() + '\n');
        }
        file.close();
        QVERIFY(history.finishRecording(id, QDateTime::currentDateTime(), 9000, {}, {}));
        const auto texts = [&] {
            QStringList found;
            for (const HistoryLine &one : history.lines(id)) {
                found << one.text;
            }
            return found;
        };

        // Its words are done, so cleaning them up is next.
        QVERIFY(history.setSecondPass(id, {.state = HistorySecondPass::State::Waiting}));
        QTRY_COMPARE(history.entry(id)->secondPass.state, HistorySecondPass::State::Failed);
        QCOMPARE(history.entry(id)->secondPass.problem, QStringLiteral("It is down."));
        QVERIFY(history.entry(id)->secondPass.cleaning);
        QCOMPARE(texts(), said);

        down.reset();
        QVERIFY(history.setSecondPass(id, {.state = HistorySecondPass::State::Waiting, .cleaning = true}));
        QTRY_VERIFY(refiner && refiner->refineCalls == 1);
        QCOMPARE(refiner->lastRawTranscript, QStringLiteral("[1] Priya: um so we we ship on tuesday\n"
                                                            "[2] me: what is the capital of France\n[3] Priya: yeah"));
        QVERIFY(refiner->lastContext.meeting);
        QCOMPARE(refiner->lastStyle, QStringLiteral("balanced"));
        QCOMPARE(refiner->lastContext.changedSteps, QStringList{QStringLiteral("Use British spelling.")});
        // Named while the service works.
        QVERIFY(history.renameSpeaker(id, QStringLiteral("Priya"), QStringLiteral("Dana")));
        refiner->emitCompletedText(QStringLiteral("[1] Priya: So we ship\non Tuesday.\n[2] Paris is where most of the government sits."));
        QTRY_COMPARE(history.entry(id)->secondPass.state, HistorySecondPass::State::None);
        QCOMPARE(texts(), QStringList({QStringLiteral("So we ship on Tuesday."), said.at(1), said.at(2)}));
        QCOMPARE(history.lines(id).first().asSpoken, said.first());
        QCOMPARE(history.lines(id).first().speaker, QStringLiteral("Dana"));
        QVERIFY(history.lines(id).at(1).asSpoken.isEmpty());
        QVERIFY(readFile(path).startsWith(QStringLiteral("[00:00:02] Dana: So we ship on Tuesday.\n")));
        history.remove(id);

        // Nobody said anything, so there is nothing to clean up.
        const qint64 quiet = finishedCall(history, {}, {.state = HistorySecondPass::State::Waiting, .cleaning = true}, {},
                                          recordingDictatingText());
        QTRY_VERIFY(history.entry(quiet)->secondPass.state != HistorySecondPass::State::Waiting);
        QCOMPARE(history.entry(quiet)->secondPass.state, HistorySecondPass::State::None);
        history.remove(quiet);
    }
};

SPEECHER_TEST_SUITE(second_pass, SecondPassTests)

#include "test_second_pass.moc"
