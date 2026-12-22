#include "common/test_suites.h"

#include "platform/ScreenshotImage.h"

#include <QFile>
#include <QImage>
#include <QTemporaryDir>

#include <optional>

using namespace speecher;

class ScreenshotImageTests : public QObject {
    Q_OBJECT

private slots:
    // A native capture (Windows hands over a bitmap) gets the same 2560 px
    // ceiling as a capture file, keeping its aspect ratio.
    void capturedImageIsNormalizedToTheSharedCeiling()
    {
        QImage source(5120, 1440, QImage::Format_RGB32);
        source.fill(Qt::darkCyan);
        QCOMPARE(QImage::fromData(normalizedScreenshot(source)).size(), QSize(2560, 720));
    }

    // The microphone is read on the main thread, so a whole-desktop capture
    // is decoded off it: the call returns before the result comes.
    void screenshotFileIsNormalizedOffTheMainThread()
    {
        QTemporaryDir directory;
        const QString path = directory.filePath(QStringLiteral("capture.png"));
        QImage source(3840, 216, QImage::Format_RGB32);
        source.fill(Qt::darkCyan);
        QVERIFY(source.save(path, "PNG"));

        std::optional<ScreenshotResult> result;
        // Destroyed before result, so a late callback after a failed wait
        // cannot write to this stack frame.
        QObject receiver;
        normalizeScreenshotFile(path, &receiver, [&](const ScreenshotResult &normalized) { result = normalized; });
        QVERIFY(!result.has_value());

        QTRY_VERIFY_WITH_TIMEOUT(result.has_value(), 15000);
        QVERIFY2(result->error.isEmpty(), qPrintable(result->error));
        QCOMPARE(QImage::fromData(result->png).width(), 2560);
        QVERIFY(!QFile::exists(path));
    }
};

SPEECHER_TEST_SUITE(screenshot_image, ScreenshotImageTests)

#include "test_screenshot_image.moc"
