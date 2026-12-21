#include "common/test_suites.h"

#include "transcribe/FileTranscriptionSession.h"
#include "transcribe/Subtitles.h"
#include "transcribe/TranscribePresentation.h"

using namespace speecher;

class SubtitleTests : public QObject {
    Q_OBJECT

private slots:
    // Every segment starts a cue; a long one splits at its sentence end, or
    // at commas packed back up to the limit, its time shared by length.
    void writesSrtCuesSplitWithinSegments()
    {
        const QList<TranscriptSegment> segments{
            {0, 1500, QStringLiteral("Hello there.")},
            {2000, 11000, QStringLiteral("The first sentence here runs for a little while, as sentences do. "
                                         "The second one is shorter.")},
            {12000, 22400, QStringLiteral("One clause that keeps going on and on, another clause that also "
                                          "keeps going, and a third clause to end it")},
        };
        QCOMPARE(subtitleFile(segments, TranscriptFormat::Srt),
                 QStringLiteral("1\n00:00:00,000 --> 00:00:01,500\nHello there.\n\n"
                                "2\n00:00:02,000 --> 00:00:08,428\n"
                                "The first sentence here runs for a little while, as sentences do.\n\n"
                                "3\n00:00:08,428 --> 00:00:11,000\nThe second one is shorter.\n\n"
                                "4\n00:00:12,000 --> 00:00:19,600\n"
                                "One clause that keeps going on and on, another clause that also keeps going,\n\n"
                                "5\n00:00:19,600 --> 00:00:22,400\nand a third clause to end it"));
    }

    // 10 nine-letter words: 8 fit in 84 characters, and the cue's share of
    // the 9.8 s is 79 of the 98 characters.
    void splitsUnpunctuatedTextBetweenWords()
    {
        const QString words = QStringList(10, QStringLiteral("abcdefghi")).join(QLatin1Char(' '));
        QCOMPARE(subtitleFile({{0, 9800, words}}, TranscriptFormat::Srt),
                 QStringLiteral("1\n00:00:00,000 --> 00:00:07,900\n"
                                "abcdefghi abcdefghi abcdefghi abcdefghi abcdefghi abcdefghi abcdefghi abcdefghi\n\n"
                                "2\n00:00:07,900 --> 00:00:09,800\nabcdefghi abcdefghi"));
    }

    // A blink-length cue is held for half a second, and a blank line inside
    // a segment would end its cue early.
    void keepsCuesReadable()
    {
        QCOMPARE(subtitleFile({{1000, 1200, QStringLiteral("Yes.")},
                               {2000, 4000, QStringLiteral("first line\n\nsecond line")}},
                              TranscriptFormat::Srt),
                 QStringLiteral("1\n00:00:01,000 --> 00:00:01,500\nYes.\n\n"
                                "2\n00:00:02,000 --> 00:00:04,000\nfirst line second line"));
    }

    void writesWebVttWithItsHeaderAndEscapes()
    {
        QCOMPARE(subtitleFile({{3723456, 3724000, QStringLiteral("a < b & c")}}, TranscriptFormat::WebVtt),
                 QStringLiteral("WEBVTT\n\n01:02:03.456 --> 01:02:04.000\na &lt; b &amp; c"));
    }

    // Refinement rewrites the words, so subtitles keep to the timed Raw
    // Transcript whichever version is shown.
    void subtitlesComeFromTheRawTranscriptAndNeedTimings()
    {
        TranscribeFileResult result;
        result.raw = QStringLiteral("heard words");
        result.refined = QStringLiteral("Refined words.");
        QVERIFY(canExportAs(result, TranscriptFormat::Text));
        QVERIFY(!canExportAs(result, TranscriptFormat::Srt));

        result.segments = {{0, 1000, QStringLiteral("heard words")}};
        QVERIFY(canExportAs(result, TranscriptFormat::WebVtt));
        QCOMPARE(exportedTranscript(result, TranscriptFormat::Srt, false),
                 QStringLiteral("1\n00:00:00,000 --> 00:00:01,000\nheard words"));
        QCOMPARE(exportedTranscript(result, TranscriptFormat::Text, false), QStringLiteral("Refined words."));

        result.refined.clear();
        QVERIFY(!canExportAs(result, TranscriptFormat::Text));
        QVERIFY(!canExportAs(result, TranscriptFormat::Srt));
    }
};

SPEECHER_TEST_SUITE(subtitles, SubtitleTests)

#include "test_subtitles.moc"
