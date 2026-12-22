#include "common/test_suites.h"
#include "core/SpeakerTurns.h"

using namespace speecher;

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
        row("a click", 10000, 11000, {{10000, 10190, kAda}}, {{10000, 11000, kNobody}});
        row("under a tenth of a long utterance", 10000, 20000, {{12000, 12900, kAda}}, {{10000, 20000, kNobody}});
        row("a tenth of a long utterance", 10000, 20000, {{12000, 13000, kAda}}, {{10000, 20000, kAda}});
        // Two voices at once are still only 150 ms of speech.
        row("overlap is counted once", 10000, 11000, {{10000, 10150, kAda}, {10000, 10150, kBen}},
            {{10000, 11000, kNobody}});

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
};

SPEECHER_TEST_SUITE(speaker_turns, SpeakerTurnsTests)

#include "test_speaker_turns.moc"
