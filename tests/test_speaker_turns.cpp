#include "common/test_doubles.h"
#include "common/test_suites.h"
#include "core/SpeakerTurns.h"
#include "recording/VoiceCheckedTracker.h"

#include <QSignalSpy>

#include <array>

using namespace speecher;
using namespace speecher::test;

namespace {

constexpr int kAda = 1;
constexpr int kBen = 2;
constexpr int kCleo = 3;
constexpr std::nullopt_t kNobody = std::nullopt;

} // namespace

class SpeakerTurnsTests : public QObject {
    Q_OBJECT

private slots:
    // Each utterance runs from 10 s to 20 s unless its row says otherwise.
    void partsFollowWhoSpoke_data()
    {
        QTest::addColumn<qint64>("startMs");
        QTest::addColumn<qint64>("endMs");
        QTest::addColumn<QList<SpeakerTurn>>("turns");
        QTest::addColumn<QList<SpokenPart>>("parts");
        const auto row = [](const char *name, qint64 startMs, qint64 endMs, const QList<SpeakerTurn> &turns,
                            const QList<SpokenPart> &parts) {
            QTest::newRow(name) << startMs << endMs << turns << parts;
        };

        row("no turns", 10000, 20000, {}, {{10000, 20000, kNobody}});
        row("only turns before and after", 10000, 20000, {{5000, 10000, kAda}, {20000, 25000, kBen}},
            {{10000, 20000, kNobody}});
        row("one speaker", 10000, 20000, {{10200, 19000, kAda}}, {{10000, 20000, kAda}});
        row("a turn longer than the utterance", 10000, 20000, {{0, 60000, kBen}}, {{10000, 20000, kBen}});
        row("a turn still open", 10000, 20000, {{12000, 20000, kBen, true}}, {{10000, 20000, kBen}});
        row("the same speaker after a pause", 10000, 20000, {{10000, 12000, kAda}, {17000, 19000, kAda}},
            {{10000, 20000, kAda}});

        row("a lone yes and its pause", 10000, 11100, {{10000, 10300, kBen}}, {{10000, 11100, kBen}});
        row("the end of a yes", 10000, 10400, {{10300, 10360, kBen}}, {{10000, 10400, kBen}});
        row("one word in a long noise", 10000, 20000, {{12000, 12900, kAda}}, {{10000, 20000, kAda}});

        row("a change is cut mid-quiet", 10000, 20000, {{10000, 14000, kAda}, {14600, 19000, kBen}},
            {{10000, 14300, kAda}, {14300, 20000, kBen}});
        row("a change with no quiet", 10000, 20000, {{10000, 14000, kAda}, {14000, 20000, kBen}},
            {{10000, 14000, kAda}, {14000, 20000, kBen}});
        // As the engine lists them: by speaker, then by time.
        row("turns grouped by speaker", 10000, 20000,
            {{10000, 12000, kAda}, {16000, 20000, kAda}, {12000, 16000, kBen}},
            {{10000, 12000, kAda}, {12000, 16000, kBen}, {16000, 20000, kAda}});
        row("three speakers", 10000, 20000, {{10000, 12000, kCleo}, {12200, 15000, kAda}, {15200, 20000, kBen}},
            {{10000, 12100, kCleo}, {12100, 15100, kAda}, {15100, 20000, kBen}});

        row("overlap goes to the one who spoke most", 10000, 20000, {{10000, 14000, kAda}, {13000, 20000, kBen}},
            {{10000, 13000, kAda}, {13000, 20000, kBen}});
        row("overlap goes to the one who spoke most, first", 10000, 20000,
            {{10000, 17000, kAda}, {16000, 20000, kBen}}, {{10000, 17000, kAda}, {17000, 20000, kBen}});
        // What was said before the utterance doesn't count.
        row("most of this utterance, not of the call", 10000, 20000, {{0, 14000, kAda}, {13000, 20000, kBen}},
            {{10000, 13000, kAda}, {13000, 20000, kBen}});
        row("talked over throughout", 10000, 20000, {{10000, 20000, kAda}, {12000, 18000, kBen}},
            {{10000, 20000, kAda}});
        row("equal throughout goes to the first heard", 10000, 20000, {{10000, 20000, kBen}, {10000, 20000, kAda}},
            {{10000, 20000, kAda}});

        row("a mhm in a pause", 10000, 20000, {{10000, 14000, kAda}, {14100, 14500, kBen}, {14600, 20000, kAda}},
            {{10000, 20000, kAda}});
        row("a short answer that is a turn", 10000, 20000,
            {{10000, 14000, kAda}, {14000, 14500, kBen}, {14500, 20000, kAda}},
            {{10000, 14000, kAda}, {14000, 14500, kBen}, {14500, 20000, kAda}});
        row("a word at the start", 10000, 20000, {{10000, 10400, kBen}, {10500, 20000, kAda}},
            {{10000, 20000, kAda}});
        row("a word at the end", 10000, 20000, {{10000, 19000, kAda}, {19200, 19600, kBen}},
            {{10000, 20000, kAda}});
        // The word stays whole, with the speaker it is nearer to.
        row("a word between two speakers", 10000, 20000,
            {{10000, 14000, kAda}, {14500, 14800, kBen}, {14900, 20000, kCleo}},
            {{10000, 14250, kAda}, {14250, 20000, kCleo}});
        // Nobody's runs are long enough to cut out, so it is one part, whose
        // speaker had the most in all.
        row("a quick exchange", 10000, 12000,
            {{10000, 10300, kAda}, {10300, 10700, kBen}, {10700, 11000, kAda}, {11000, 11300, kCleo},
             {11300, 11600, kAda}},
            {{10000, 12000, kAda}});
    }

    void partsFollowWhoSpoke()
    {
        QFETCH(qint64, startMs);
        QFETCH(qint64, endMs);
        QFETCH(QList<SpeakerTurn>, turns);
        QFETCH(QList<SpokenPart>, parts);
        const auto text = [](const QList<SpokenPart> &list) {
            QStringList lines;
            for (const SpokenPart &part : list) {
                lines << QStringLiteral("%1-%2:%3").arg(part.startMs).arg(part.endMs).arg(part.speaker.value_or(0));
            }
            return lines.join(QLatin1Char(' '));
        };

        QCOMPARE(text(speakerParts(startMs, endMs, turns)), text(parts));
        std::reverse(turns.begin(), turns.end());
        QCOMPARE(text(speakerParts(startMs, endMs, turns)), text(parts));
    }

    // What the tracker leans to is a turn only as a short word on its own.
    void aFaintWordIsATurn_data()
    {
        // { how long in ms, how likely Ada, how likely Ben }
        using Stretch = std::array<float, 3>;
        QTest::addColumn<QList<Stretch>>("heard");
        QTest::addColumn<QStringList>("turns");
        QTest::newRow("silence") << QList<Stretch>{{5000, .02f, .01f}} << QStringList();
        QTest::newRow("a word of Ben's") << QList<Stretch>{{1000, 0, 0}, {200, .05f, .3f}, {1000, 0, 0}} << QStringList{"1000-1200:2"};
        QTest::newRow("a word in two halves")
            << QList<Stretch>{{1000, 0, 0}, {100, 0, .3f}, {200, 0, 0}, {100, 0, .2f}, {1000, 0, 0}} << QStringList{"1000-1400:2"};
        QTest::newRow("either's") << QList<Stretch>{{1000, 0, 0}, {200, .2f, .3f}, {1000, 0, 0}} << QStringList();
        QTest::newRow("someone starting") << QList<Stretch>{{1000, 0, 0}, {200, 0, .3f}, {1000, 0, .9f}} << QStringList();
        QTest::newRow("someone trailing off") << QList<Stretch>{{1000, .9f, 0}, {600, .3f, 0}, {1000, 0, 0}} << QStringList();
        QTest::newRow("a hum") << QList<Stretch>{{1000, 0, 0}, {4000, 0, .3f}, {1000, 0, 0}} << QStringList();
        QTest::newRow("the last word") << QList<Stretch>{{1000, 0, 0}, {200, .3f, 0}} << QStringList{"1000-1200:1"};
    }

    void aFaintWordIsATurn()
    {
        using Stretch = std::array<float, 3>;
        QFETCH(QList<Stretch>, heard);
        QFETCH(QStringList, turns);
        FaintTurns faint;
        qint64 heardMs = 0;
        qint64 settledMs = 0;
        for (const auto &[ms, ada, ben] : heard) {
            for (int frame = 0; frame < int(ms) / 10; ++frame) {
                const std::array likely{ada, ben};
                faint.add(likely.data(), 1, 2, 10);
                heardMs += 10;
                // What is settled stays so, and is never far behind.
                QVERIFY(faint.settledMs() >= settledMs);
                settledMs = faint.settledMs();
                QVERIFY(heardMs - settledMs <= 2300);
            }
        }
        faint.finish();
        QStringList found;
        for (const SpeakerTurn &turn : faint.turns()) {
            found << QStringLiteral("%1-%2:%3").arg(turn.startMs).arg(turn.endMs).arg(turn.speaker);
        }
        QCOMPARE(found, turns);
        QCOMPARE(faint.settledMs(), heardMs);
    }

    // The tracker gives everyone here one label or the wrong one, which it does
    // once it has a label left at most. Voices are 1 degree apart for each 100
    // of loudness.
    void voicesCorrectTheTracker_data()
    {
        struct Said {
            int label;
            qint16 voice;
            int ms;
        };
        QTest::addColumn<QByteArray>("pcm");
        QTest::addColumn<QList<SpeakerTurn>>("turns");
        QTest::addColumn<QList<int>>("speakers");
        QTest::addColumn<int>("labels");
        const auto row = [](const char *name, const QList<Said> &call, const QList<int> &speakers, int labels = 2) {
            QByteArray pcm;
            QList<SpeakerTurn> turns;
            for (const Said &said : call) {
                const qint64 startMs = pcm.size() / 32;
                for (int sample = 0; sample < said.ms * 16; ++sample) {
                    pcm.append(reinterpret_cast<const char *>(&said.voice), 2);
                }
                if (said.label) {
                    turns.append({startMs, startMs + said.ms, said.label});
                }
                pcm.append(500 * 32, 0);
            }
            QTest::newRow(name) << pcm << turns << speakers << labels;
        };
        constexpr qint16 ada = 1000;
        constexpr qint16 ben = 9000;
        constexpr qint16 cleo = 17000;
        row("two people under one label", {{1, ada, 4000}, {1, ben, 4000}, {1, ada, 4000}, {1, ben, 4000}}, {1, 2, 1, 2});
        row("a short answer goes to the closest voice", {{1, ada, 4000}, {1, ben, 4000}, {1, ada, 2000}}, {1, 2, 1});
        row("a yes goes to whoever its label last was", {{1, ada, 4000}, {1, ben, 4000}, {1, ben, 600}}, {1, 2, 2});
        row("under two seconds make nobody new", {{1, ada, 4000}, {1, ben, 1800}}, {1, 1});
        row("someone the tracker lost and found", {{1, ada, 4000}, {2, ben, 4000}, {3, ada, 4000}}, {1, 2, 1});
        row("a voice a little off is still theirs", {{1, ada, 4000}, {1, ada + 4500, 4000}}, {1, 1});
        row("someone without a turn once the labels are taken", {{1, ada, 4000}, {7, ben, 4000}, {0, cleo, 4000}, {0, ada, 2000}},
            {1, 2, 3, 1}, 8);
        row("a noise without a turn before that", {{1, ada, 4000}, {0, cleo, 4000}, {2, ben, 4000}}, {1, 2}, 8);
        row("a voice that changes while labels are left", {{1, ada, 4000}, {1, ben, 4000}, {2, ada, 4000}}, {1, 1, 2}, 8);
        row("a label that begins with a short piece", {{1, ada, 1600}, {2, ada, 4000}, {1, ben, 4000}}, {1, 1, 3});
        row("a label taken over by a third", {{1, ada, 4000}, {2, ben, 4000}, {2, cleo, 4000}, {1, cleo, 4000}}, {1, 2, 3, 3});
    }
    void voicesCorrectTheTracker()
    {
        QFETCH(QByteArray, pcm);
        QFETCH(QList<SpeakerTurn>, turns);
        QFETCH(QList<int>, speakers);
        QFETCH(int, labels);
        auto *tracker = new FakeSpeakerTracker;
        VoiceCheckedTracker checked(tracker, labels, new FakeVoicePrinter);
        QList<int> heard;
        connect(&checked, &SpeakerTracker::turnsChanged, this, [&heard](const QList<SpeakerTurn> &changed) {
            heard.clear();
            std::ranges::transform(changed, std::back_inserter(heard), &SpeakerTurn::speaker);
        });
        QSignalSpy finished(&checked, &SpeakerTracker::finished);
        // As it comes: a second at a time, the last turn still open.
        for (qint64 atMs = 0; atMs < pcm.size() / 32; atMs += 1000) {
            checked.sendAudio(pcm.mid(atMs * 32, 1000 * 32));
            QList<SpeakerTurn> sofar;
            for (SpeakerTurn turn : std::as_const(turns)) {
                if (turn.startMs < tracker->heardMs) {
                    turn.open = turn.endMs > tracker->heardMs;
                    turn.endMs = std::min(turn.endMs, tracker->heardMs);
                    sofar.append(turn);
                }
            }
            tracker->settle(sofar);
            QCoreApplication::processEvents();
        }
        tracker->turns = turns;
        checked.finishInput();
        QTRY_COMPARE(finished.count(), 1);
        QCOMPARE(heard, speakers);
    }
};

SPEECHER_TEST_SUITE(speaker_turns, SpeakerTurnsTests)

#include "test_speaker_turns.moc"
