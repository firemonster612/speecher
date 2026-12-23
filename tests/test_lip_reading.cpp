#include "common/test_suites.h"

#include "lips/LipCrops.h"
#include "lips/LipNetwork.h"
#include "lips/LipReaderEngine.h"

#include <QTest>

using namespace speecher;

namespace {

// Reads a phrase as the numbers of its first and last frames, which frames()
// puts in their first two pixels.
class NumberingNetwork final : public LipNetwork {
public:
    std::vector<float> look(const uint8_t *frames, int count) override
    {
        std::vector<float> features(size_t(count) * kFeatures);
        for (size_t frame = 0; frame < size_t(count); ++frame) {
            const uint8_t *pixels = frames + frame * 2 * kCropBytes;
            features[frame * kFeatures] = float(pixels[0] * 256 + pixels[1]);
        }
        return features;
    }
    std::string read(const float *features, int count, int, const std::function<bool()> &) override
    {
        // Every frame is there once, in order.
        for (int frame = 1; frame < count; ++frame) {
            if (features[frame * kFeatures] != features[(frame - 1) * kFeatures] + 1) {
                return "a gap";
            }
        }
        return std::to_string(int(features[0])) + "-" + std::to_string(int(features[(count - 1) * kFeatures]));
    }
    ggml_backend_device *device() const override { return nullptr; }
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

    // However often the camera sends a picture, the network gets 25 frames a
    // second, for as long as there is a face.
    void theCropsComeAtTheNetworksRate_data()
    {
        QTest::addColumn<int>("cameraRate");
        QTest::newRow("15") << 15;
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
        for (int frame = 0; frame <= 4 * cameraRate; ++frame) {
            const std::optional<std::vector<Point>> points =
                crops.wantsPoints() ? std::optional(face(frame % 4 < 2 ? 0.0f : 20.0f)) : std::nullopt;
            crops.add(picture, points, frame * 1000 / cameraRate);
        }
        crops.finish();
        QVERIFY2(sent.size() >= 99 && sent.size() <= 101, qPrintable(QString::number(sent.size())));
        // The mouth's crop is all inside the picture, and it was seen to move.
        QCOMPARE(int(sent[50][LipNetwork::kCropBytes / 2]), 128);
        QVERIFY(sent[50].back() >= kSpeakingMotion);

        sent.clear();
        for (int frame = 0; frame < cameraRate; ++frame) {
            crops.add(picture, std::vector<Point>{}, 5000 + frame * 1000 / cameraRate);
        }
        crops.finish();
        QVERIFY(sent.empty());
    }
};

SPEECHER_TEST_SUITE(lip_reading, LipReadingTests)
#include "test_lip_reading.moc"
