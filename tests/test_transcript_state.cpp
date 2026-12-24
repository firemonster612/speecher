#include "common/test_suites.h"
#include "core/TranscriptState.h"

using namespace speecher;


class TranscriptStateTests : public QObject {
    Q_OBJECT

private slots:
    void transcriptStateMerges()
    {
        TranscriptState state;
        state.setPartial(QStringLiteral("hello"));
        QCOMPARE(state.text(), QStringLiteral("hello"));
        state.commitFinal(QStringLiteral("hello"));
        QCOMPARE(state.text(), QStringLiteral("hello"));
        state.setPartial(QStringLiteral("world"));
        QCOMPARE(state.text(), QStringLiteral("hello world"));
    }

    void transcriptStateReplacesFinalsWithAuthoritativeText()
    {
        TranscriptState state;
        state.commitFinal(QStringLiteral("hello"));
        state.commitFinal(QStringLiteral("wrold"));
        state.setPartial(QStringLiteral("stale"));

        state.replaceAttemptFinals(QStringLiteral("hello world"));
        QCOMPARE(state.text(), QStringLiteral("hello world"));

        state.replaceAttemptFinals(QStringLiteral("   "));
        QCOMPARE(state.text(), QStringLiteral("hello world"));
    }

    void transcriptStatePreservesRepeatedFinalSegments()
    {
        TranscriptState state;
        state.commitFinal(QStringLiteral("yes"));
        state.commitFinal(QStringLiteral("yes"));

        QCOMPARE(state.text(), QStringLiteral("yes yes"));
    }

    // A piece laid out in lines, such as a list, stands on lines of its own;
    // the pieces around it still join as running text.
    void aPieceInLinesKeepsToItsOwnLines()
    {
        TranscriptState state;
        state.replaceAttemptFinals(QStringLiteral("To buy:"), true);
        state.startAttempt(QStringLiteral("en"));
        state.replaceAttemptFinals(QStringLiteral("1. Milk\n2. Eggs"), true);
        state.startAttempt(QStringLiteral("en"));
        state.replaceAttemptFinals(QStringLiteral("3. Jam"), true);
        state.startAttempt(QStringLiteral("en"));
        state.commitFinal(QStringLiteral("and call"));
        state.startAttempt(QStringLiteral("en"));
        state.replaceAttemptFinals(QStringLiteral("me later"), true);

        QCOMPARE(state.text(), QStringLiteral("To buy:\n1. Milk\n2. Eggs\n3. Jam\nand call me later"));
    }

    // The language the kept words were heard in: a partial counts while it
    // shows, and one taken back leaves the earlier attempt's.
    void heardLanguageFollowsTheWordsKept()
    {
        TranscriptState state;
        state.startAttempt(QStringLiteral("de"));
        state.commitFinal(QStringLiteral("hallo"));
        state.startAttempt(QStringLiteral("fr"));
        state.setPartial(QStringLiteral("euh"));
        QCOMPARE(state.heardLanguage(), QStringLiteral("fr"));
        state.setPartial(QString());
        QCOMPARE(state.heardLanguage(), QStringLiteral("de"));
    }

    // Words taken back come back only where nothing better came: not in place
    // of an attempt that has since heard the same audio and ended well.
    void takenBackWordsGiveWayToTheAttemptThatHeardThemAgain()
    {
        TranscriptState transcript;
        transcript.startAttempt(QStringLiteral("en"));
        transcript.commitFinal(QStringLiteral("one two three four"));
        transcript.takeBackAttempt();
        QVERIFY(transcript.isEmpty());
        transcript.restoreTakenBack();
        QCOMPARE(transcript.text(), QStringLiteral("one two three four"));

        transcript.clear();
        transcript.startAttempt(QStringLiteral("en"));
        transcript.commitFinal(QStringLiteral("one two three four"));
        transcript.takeBackAttempt();
        transcript.startAttempt(QStringLiteral("en"));
        transcript.commitFinal(QStringLiteral("1 2 3 4"));
        transcript.keepAttempt();
        transcript.startAttempt(QStringLiteral("en"));
        transcript.commitFinal(QStringLiteral("and"));
        transcript.takeBackAttempt();
        transcript.restoreTakenBack();
        QCOMPARE(transcript.text(), QStringLiteral("1 2 3 4 and"));
    }

    // An attempt that heard nothing leaves nothing to bring back, whatever was
    // kept before it: no words are missing from the silence after them.
    void anAttemptWithoutWordsTakesNothingBack()
    {
        TranscriptState transcript;
        transcript.startAttempt(QStringLiteral("en"));
        transcript.commitFinal(QStringLiteral("one two"));
        transcript.keepAttempt();
        transcript.startAttempt(QStringLiteral("en"));
        transcript.takeBackAttempt();
        transcript.startAttempt(QStringLiteral("en"));
        QVERIFY(!transcript.keepAttempt());
        QCOMPARE(transcript.text(), QStringLiteral("one two"));
    }
};

SPEECHER_TEST_SUITE(transcript_state, TranscriptStateTests)

#include "test_transcript_state.moc"
