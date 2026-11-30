#include "common/test_suites.h"
#include "platform/audio/AudioPcmConverter.h"
#include "platform/audio/SilenceGate.h"

using namespace speecher;

namespace {

// One 20 ms window at 16 kHz.
constexpr int kWindowBytes = 640;

QByteArray pcm(int samples, qint16 level)
{
    const QByteArray sample(reinterpret_cast<const char *>(&level), sizeof(level));
    return sample.repeated(samples);
}

QByteArray pcmWindow(qint16 level)
{
    return pcm(kWindowBytes / int(sizeof(level)), level);
}

class SilenceGateTests : public QObject {
    Q_OBJECT

private slots:
    void leadsSpeechWithThePreRoll()
    {
        // Sizes in bytes: an 8-byte pre-roll and a 4-byte post-roll.
        SilenceGate gate;
        gate.setSizes(8, 4);
        QVERIFY(gate.pass("aaaaaa", false).isEmpty());
        QVERIFY(gate.pass("bbbbbb", false).isEmpty());

        // The newest quiet leads in, then the whole voiced chunk, though it
        // is longer than the pre-roll.
        const QByteArray speech(20, 's');
        QCOMPARE(gate.pass(speech, true), (QList<QByteArray>{"aabbbbbb", speech}));
    }

    void trailsSpeechWithThePostRoll()
    {
        SilenceGate gate;
        gate.setSizes(8, 6);
        gate.pass("ss", true);

        // A pause shorter than the post-roll is sent once speech resumes.
        QVERIFY(gate.pass("qq", false).isEmpty());
        QCOMPARE(gate.pass("ss", true), (QList<QByteArray>{"qq", "ss"}));

        // Quiet that fills the post-roll sends that much, then the gate
        // holds quiet back again.
        QVERIFY(gate.pass("abcd", false).isEmpty());
        QCOMPARE(gate.pass("efgh", false), (QList<QByteArray>{"abcdef"}));
        QVERIFY(gate.pass("ijkl", false).isEmpty());

        // Resumed speech is led in only by quiet the post-roll didn't send.
        QCOMPARE(gate.pass("ss", true), (QList<QByteArray>{"ghijkl", "ss"}));
    }

    // A chunk a stalled GUI thread let build up: a little speech in a lot of
    // silence, quieter than the threshold on average, still comes through.
    void judgesSpeechInWindows()
    {
        const QByteArray silence = pcm(3200, 0);
        const QByteArray speech = pcm(640, 3000);
        // Shorter than a window, so it is judged with the speech before it.
        const QByteArray tail = pcm(100, 0);
        const QByteArray chunk = silence + speech + tail;
        QVERIFY(!isVoiced(rmsForPcm16(chunk), 5));

        SilenceGate gate;
        QCOMPARE(gate.passWindows(chunk, 640, 5).join(), speech + tail);
    }

    // Soft speech is quiet until a louder voice is learned. Only audio above
    // the slider teaches the level, and the bar is an eighth of it: 1600
    // teaches a bar of exactly 200, which outlives the capture.
    void learnsTheLevelOnlyFromAudioAboveTheSlider()
    {
        SilenceGate gate;
        QVERIFY(gate.passWindows(pcmWindow(400), kWindowBytes, 2).isEmpty());
        QCOMPARE(gate.passWindows(pcmWindow(1600), kWindowBytes, 2).join(), pcmWindow(1600));
        QCOMPARE(gate.passWindows(pcmWindow(400), kWindowBytes, 2).join(), pcmWindow(400));
        QVERIFY(gate.passWindows(pcmWindow(199), kWindowBytes, 2).isEmpty());
        gate.reset(false);
        QCOMPARE(gate.passWindows(pcmWindow(200), kWindowBytes, 2).join(), pcmWindow(200));
    }

    // Gating that stops midway hands over what it held, even before speech,
    // yet a later stop still sends the quiet ending of a capture that heard
    // speech.
    void handsOverHeldAudioButKeepsTheHeardSpeech()
    {
        SilenceGate gate;
        gate.setSizes(8, 6);
        gate.holdQuiet("qq");
        QCOMPARE(gate.takeHeld(), QByteArray("qq"));

        gate.pass("ss", true);
        QVERIFY(gate.pass("abcd", false).isEmpty());
        // Settings that shrink the post-roll don't cut what it held.
        gate.setSizes(8, 2);
        QCOMPARE(gate.takeHeld(), QByteArray("abcd"));
        QVERIFY(gate.pass("ef", false).isEmpty());
        QCOMPARE(gate.flushTail(), QByteArray("ef"));
    }

    void capsTheLearnedThresholdAtTheSlider()
    {
        SilenceGate gate;
        const QByteArray loud = pcmWindow(29491);
        const QByteArray speech = pcmWindow(819);

        QCOMPARE(gate.passWindows(loud, kWindowBytes, 2).join(), loud);
        QCOMPARE(gate.passWindows(speech, kWindowBytes, 2).join(), speech);
    }

    void flushesQuietAtStopAfterSpeech()
    {
        SilenceGate gate;
        gate.setSizes(8, 6);
        gate.pass("ss", true);
        QVERIFY(gate.pass("abcd", false).isEmpty());
        gate.holdQuiet("ef");
        QCOMPARE(gate.flushTail(), QByteArray("abcdef"));

        gate.reset(false);
        gate.pass("ss", true);
        QCOMPARE(gate.pass("efghijkl", false).join(), QByteArray("efghij"));
        QVERIFY(gate.pass("mnop", false).isEmpty());
        QCOMPARE(gate.flushTail(), QByteArray("klmnop"));
        QVERIFY(gate.flushTail().isEmpty());

        gate.reset(false);
        gate.setSizes(8, 0);
        gate.pass("ss", true);
        QVERIFY(gate.pass("pq", false).isEmpty());
        QCOMPARE(gate.flushTail(), QByteArray("pq"));

        gate.reset(false);
        QVERIFY(gate.pass("qrst", false).isEmpty());
        QVERIFY(gate.flushTail().isEmpty());
    }
};

} // namespace

int runSilenceGateTests(int argc, char **argv)
{
    SilenceGateTests tests;
    return runTestSuite(&tests, argc, argv);
}

#include "test_silence_gate.moc"
