#include "common/test_suites.h"

#include "lips/LipCrops.h"
#include "lips/LipNetwork.h"
#include "lips/LipReaderEngine.h"

#include <QTest>

#include <algorithm>
#include <stdexcept>
#include <utility>

using namespace speecher;

namespace {

// Reads a phrase as the numbers of its first and last frames, which frames()
// puts in their first two pixels.
class NumberingNetwork final : public LipNetwork {
public:
    std::vector<float> look(const uint8_t *frames, int count, const std::function<bool()> &shouldAbort) override
    {
        if (std::exchange(fails, false)) {
            throw std::runtime_error("the device stopped working");
        }
        cancelled = cancels;
        if (shouldAbort()) {
            return {};
        }
        std::vector<float> features(size_t(count) * kFeatures);
        for (size_t frame = 0; frame < size_t(count); ++frame) {
            const uint8_t *pixels = frames + frame * 2 * kCropBytes;
            features[frame * kFeatures] = float(pixels[0] * 256 + pixels[1]);
        }
        return features;
    }
    std::string read(const float *features, int count, int, const std::function<bool()> &) override
    {
        ++reads;
        // Every frame is there once, in order.
        for (int frame = 1; frame < count; ++frame) {
            if (features[frame * kFeatures] != features[(frame - 1) * kFeatures] + 1) {
                return "a gap";
            }
        }
        return std::to_string(int(features[0])) + "-" + std::to_string(int(features[(count - 1) * kFeatures]));
    }

    // Once.
    bool fails = false;
    // The person cancels while a phrase is looked at.
    bool cancels = false;
    bool cancelled = false;
    int reads = 0;
};

// count frames from number first on, with the mouth moving or at rest.
QByteArray frames(int first, int count, uint8_t motion)
{
    QByteArray bytes;
    for (int frame = first; frame < first + count; ++frame) {
        QByteArray one(kLipFrameBytes, 0);
        one[0] = char(frame / 256);
        one[1] = char(frame % 256);
        one[kLipFrameBytes - 1] = char(motion);
        bytes += one;
    }
    return bytes;
}

constexpr uint8_t kMoving = 200;
constexpr uint8_t kResting = 0;

// A face looking ahead, its mesh's points where the crops look for them.
std::vector<Point> face(float mouthOpen)
{
    std::vector<Point> points(478, Point{320, 300});
    for (const int eye : {33, 133, 144, 145, 153, 154, 155, 157, 158, 159, 160, 161, 163, 173, 246, 7}) {
        points[size_t(eye)] = {280, 200};
    }
    for (const int eye : {263, 362, 373, 374, 380, 381, 382, 384, 385, 386, 387, 388, 390, 398, 466, 249}) {
        points[size_t(eye)] = {360, 200};
    }
    for (const int nose : {97, 98, 2, 326, 327}) {
        points[size_t(nose)] = {320, 262};
    }
    points[14].y += mouthOpen;
    return points;
}

} // namespace

class LipReadingTests : public QObject {
    Q_OBJECT

private slots:
    // A phrase begins half a second before the mouth moves and is read once
    // the mouth has rested for a second; the rest before, between and after
    // goes unread.
    void aRestingMouthEndsAPhrase()
    {
        NumberingNetwork network;
        const auto session = openLipSession(network, [] { return false; });
        QString error;
        LocalSpeechEngine::StreamText text;
        QVERIFY(session->beginStream({}, &error));
        QVERIFY(session->feed(frames(0, 100, kResting) + frames(100, 50, kMoving), &text, &error));
        QCOMPARE(text.committed, QString());
        QCOMPARE(text.tentative, QStringLiteral("88-149"));
        QVERIFY(session->feed(frames(150, 40, kResting), &text, &error));
        QCOMPARE(text.committed, QStringLiteral("88-157"));
        QCOMPARE(text.tentative, QString());
        QVERIFY(session->feed(frames(190, 60, kMoving), &text, &error));
        QCOMPARE(session->finalize(&error), std::optional(QStringLiteral("88-157 178-249")));
    }

    // However short the rest, the next phrase has all of what came before it
    // that the last one left.
    void aPhraseSoonAfterTheLastKeepsItsStart()
    {
        NumberingNetwork network;
        const auto session = openLipSession(network, [] { return false; });
        QString error;
        QCOMPARE(session->transcribe(frames(0, 50, kMoving) + frames(50, 26, kResting) + frames(76, 50, kMoving), {}, &error),
                 std::optional(QStringLiteral("0-57 64-125")));
    }

    // Someone who looks away has said what they said.
    void aLostFaceEndsAPhrase()
    {
        NumberingNetwork network;
        const auto session = openLipSession(network, [] { return false; });
        QString error;
        QCOMPARE(session->transcribe(frames(0, 50, kMoving) + frames(50, 1, kFaceLost) + frames(51, 50, kMoving), {}, &error),
                 std::optional(QStringLiteral("0-49 51-100")));
    }

    // A mouth that never moved, or only twitched, said nothing.
    void aMouthThatHardlyMovesSaysNothing()
    {
        NumberingNetwork network;
        const auto session = openLipSession(network, [] { return false; });
        QString error;
        QCOMPARE(session->transcribe(frames(0, 200, kResting), {}, &error), std::optional(QString()));
        QCOMPARE(session->transcribe(frames(0, 50, kResting) + frames(50, 3, kMoving) + frames(53, 80, kResting), {}, &error),
                 std::optional(QString()));
    }

    // Someone who doesn't pause for a minute is read in pieces the network can
    // take, cut where the mouth moves least, with nothing left out or repeated.
    void aLongPhraseIsCutWhereTheMouthMovesLeast()
    {
        NumberingNetwork network;
        const auto session = openLipSession(network, [] { return false; });
        QString error;
        QCOMPARE(session->transcribe(frames(0, 380, kMoving) + frames(380, 5, kSpeakingMotion) + frames(385, 200, kMoving), {}, &error),
                 std::optional(QStringLiteral("0-381 382-584")));
    }

    // A cancel is heeded while a phrase is looked at.
    void aCancelledReadSaysNothing()
    {
        NumberingNetwork network;
        network.cancels = true;
        const auto session = openLipSession(network, [&network] { return network.cancelled; });
        QString error;
        QCOMPARE(session->transcribe(frames(0, 50, kMoving), {}, &error), std::nullopt);
        QCOMPARE(error, QString());
        QCOMPARE(network.reads, 0);
    }

    // An NPU that fails leaves the phrase to the CPU.
    void aFailedDeviceIsTriedAgain()
    {
        NumberingNetwork network;
        network.fails = true;
        const auto session = openLipSession(network, [] { return false; });
        QString error;
        QCOMPARE(session->transcribe(frames(0, 50, kMoving), {}, &error), std::optional(QStringLiteral("0-49")));
    }

    // However often the camera sends a picture, the network gets 25 frames a
    // second, for as long as there is a face.
    void theCropsComeAtTheNetworksRate_data()
    {
        QTest::addColumn<int>("cameraRate");
        QTest::newRow("10") << 10;
        QTest::newRow("15") << 15;
        QTest::newRow("20") << 20;
        QTest::newRow("30") << 30;
        QTest::newRow("60") << 60;
    }
    void theCropsComeAtTheNetworksRate()
    {
        QFETCH(int, cameraRate);
        constexpr int kWidth = 640;
        constexpr int kHeight = 480;
        const std::vector<uint8_t> pixels(size_t(3 * kWidth * kHeight), 128);
        const Picture picture{pixels.data(), kWidth, kHeight, 3 * kWidth};
        std::vector<std::vector<uint8_t>> sent;
        LipCrops crops([&sent](const std::vector<uint8_t> &frame) { sent.push_back(frame); });
        // As CameraInput does, tracking only the frames that are asked for.
        const auto show = [&](int milliseconds, const std::vector<Point> &points) {
            crops.add(picture, crops.wantsPoints(milliseconds) ? std::optional(points) : std::nullopt, milliseconds);
        };
        for (int frame = 0; frame <= 4 * cameraRate; ++frame) {
            show(frame * 1000 / cameraRate, face(frame % 4 < 2 ? 0.0f : 20.0f));
        }
        crops.finish();
        QVERIFY2(sent.size() >= 99 && sent.size() <= 101, qPrintable(QString::number(sent.size())));
        // The mouth's crop is all inside the picture, and it was seen to move.
        QCOMPARE(int(sent[50][LipNetwork::kCropBytes / 2]), 128);
        QVERIFY(sent[50].back() >= kSpeakingMotion);

        // A face that goes is said once, and nothing after it.
        const auto losses = [&sent] {
            return std::ranges::count(sent, kFaceLost, [](const std::vector<uint8_t> &frame) { return frame.back(); });
        };
        for (int frame = 0; frame <= cameraRate; ++frame) {
            show(5000 + frame * 1000 / cameraRate, frame == 0 ? face(0) : std::vector<Point>{});
        }
        QCOMPARE(sent.back().back(), kFaceLost);
        QCOMPARE(losses(), 1);

        // One gone for a moment isn't lost.
        for (int frame = 0; frame <= cameraRate; ++frame) {
            const int milliseconds = frame * 1000 / cameraRate;
            show(7000 + milliseconds, milliseconds >= 300 && milliseconds < 600 ? std::vector<Point>{} : face(0));
        }
        QCOMPARE(losses(), 1);
        // A camera that stands still loses it, rather than show it frozen, and
        // a picture it sends twice counts once.
        sent.clear();
        show(68000, face(0));
        show(68000, face(0));
        crops.finish();
        QCOMPARE(losses(), 1);
        QVERIFY2(sent.size() < 10, qPrintable(QString::number(sent.size())));
    }

    // A face in poor light reaches the network with the contrast of one in good
    // light, which goes through as it is.
    void aDimFaceIsRelit()
    {
        constexpr int kSide = 480;
        const auto spreadOf = [](int brightness, int contrast) {
            std::vector<uint8_t> pixels;
            for (int pixel = 0; pixel < kSide * kSide; ++pixel) {
                pixels.insert(pixels.end(), 3, uint8_t(brightness + (pixel % kSide / 20 % 2 != 0 ? contrast : -contrast)));
            }
            std::vector<uint8_t> crop;
            LipCrops crops([&crop](const std::vector<uint8_t> &frame) { crop = frame; });
            crops.add({pixels.data(), kSide, kSide, 3 * kSide}, face(0), 0);
            crops.finish();
            const auto [least, most] = std::minmax_element(crop.begin(), crop.begin() + LipNetwork::kCropBytes);
            return *most - *least;
        };
        QVERIFY2(spreadOf(40, 10) > 70, qPrintable(QString::number(spreadOf(40, 10))));
        QCOMPARE(spreadOf(120, 40), 80);
    }
};

SPEECHER_TEST_SUITE(lip_reading, LipReadingTests)
#include "test_lip_reading.moc"
