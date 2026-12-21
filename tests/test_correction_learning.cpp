#include "common/test_suites.h"

#include "app/FocusedFrames.h"
#include "app/LearningFrames.h"
#include "core/LearnedCorrection.h"
#include "dictation/DictationPorts.h"
#include "platform/CorrectionDiff.h"

#include <QImage>
#include <QPainter>
#include <QSignalSpy>

#include <functional>
#include <utility>

using namespace speecher;

class CorrectionLearningTests : public QObject {
    Q_OBJECT

private slots:
    void screenLearningChecksThePasteInTheSharedWindow()
    {
        const QString text = QStringLiteral("The quick brown fox jumps over the lazy dog and keeps going.");
        QVERIFY(LearningFrames::showsPaste(QStringLiteral("Editor\nThe quick brown fox\njumps over the lazy dog and keeps going"), text));
        QVERIFY(LearningFrames::showsPaste(QStringLiteral("jumps over the lazy dog and keeps going."), text));
        QVERIFY(LearningFrames::showsPaste(QStringLiteral("Open Speecher."), QStringLiteral("speecher")));
        QVERIFY(!LearningFrames::showsPaste(QStringLiteral("Speecher"), QStringLiteral("speech")));
        QVERIFY(!LearningFrames::showsPaste(QStringLiteral("The quick brown fox"), text));
        QVERIFY(!LearningFrames::showsPaste(QStringLiteral("Other app"), QStringLiteral("...")));
    }

    void screenLearningRetainsOnlyChangedWindowFrames()
    {
        LearningFrames frames;
        QImage image(400, 200, QImage::Format_RGB32);
        image.fill(Qt::white);
        const QRect monitor(-200, 0, 200, 100);
        const QRect window(-150, 0, 100, 100);
        QVERIFY(!frames.confirmWindow({}));
        frames.sampleMonitor(image, monitor);
        QVERIFY(frames.confirmWindow(window));
        QVERIFY(!frames.confirmWindow(window.translated(5, 0)));
        QVERIFY(!frames.confirmWindow(window.adjusted(0, 0, 10, 0)));
        QVERIFY(!frames.confirmWindow({}));
        image.fill(Qt::black);
        frames.sampleMonitor(image, {});
        frames.sampleMonitor(image, QRect(200, 0, 100, 100));
        frames.sampleMonitor(image, monitor);
        QVERIFY(frames.take().isEmpty());

        QVERIFY(frames.confirmWindow(window));
        image.fill(Qt::white);
        frames.sampleMonitor(image, monitor);
        QPainter paint(&image);
        paint.fillRect(0, 0, 50, 50, Qt::red);
        paint.fillRect(120, 10, 2, 20, Qt::black);
        paint.end();
        frames.sampleMonitor(image, monitor);
        QVERIFY(frames.take().isEmpty());

        for (int i = 0; i <= 10; ++i) {
            image.fill(i == 0 || i % 2 == 1 ? Qt::black : Qt::white);
            QVERIFY(frames.confirmWindow(window));
            frames.sampleMonitor(image, monitor);
            frames.sampleMonitor(image, monitor);
        }
        const auto images = frames.take();
        QCOMPARE(images.size(), 8);
        const auto first = QImage::fromData(images.first());
        QCOMPARE(first.size(), QSize(200, 200));
        QCOMPARE(first.pixelColor(0, 0), QColor(Qt::black));
        QVERIFY(QImage::fromData(images.last()).pixelColor(0, 0).red() > 230);
        QVERIFY(frames.take().isEmpty());
    }

    void screenLearningStreamsTheMonitorOnlyWhileTheGuardHolds()
    {
        class GuardedFocus final : public TargetProvider {
        public:
            void capture(QObject *, std::function<void(const Target &)> done) override { done({}); }
            void observationFocus(const Target &, QObject *, std::function<void(bool, QRect)> done) override
            {
                checks << std::move(done);
            }
            void guardObservation(const Target &target, QObject *context,
                                  std::function<void(QRect)> onArmed, std::function<void()> onInvalidated) override
            {
                if (!supported) {
                    TargetProvider::guardObservation(target, context, std::move(onArmed), std::move(onInvalidated));
                    return;
                }
                armed = std::move(onArmed);
                invalidated = std::move(onInvalidated);
            }
            void stopObservationGuard() override { ++stops; }
            bool supported = true;
            std::function<void(QRect)> armed;
            std::function<void()> invalidated;
            QList<std::function<void(bool, QRect)>> checks;
            int stops = 0;
        };
        GuardedFocus targets;
        FocusedFrames observation(targets);
        QSignalSpy streaming(&observation, &FocusedFrames::streamWanted);
        QSignalSpy lost(&observation, &FocusedFrames::lost);
        const QRect monitor(0, 0, 200, 100);
        const QRect window(50, 0, 100, 100);
        QImage black(200, 100, QImage::Format_RGB32);
        black.fill(Qt::black);
        QImage white(200, 100, QImage::Format_RGB32);
        white.fill(Qt::white);

        // Nothing is checked or kept before the guard arms and focus passes.
        observation.start({}, true);
        observation.check();
        observation.add(white, monitor);
        QVERIFY(targets.checks.isEmpty());
        targets.armed(window);
        QCOMPARE(targets.checks.size(), 1);
        QCOMPARE(streaming.count(), 0);
        targets.checks.takeFirst()(true, window);
        QCOMPARE(streaming.count(), 1);

        // Invalidation keeps the checked frames and drops the rest.
        observation.add(black, monitor);
        targets.checks.takeFirst()(true, window);
        observation.add(white, monitor);
        targets.checks.takeFirst()(true, window);
        observation.add(black, monitor);
        observation.add(white, monitor);
        QCOMPARE(targets.checks.size(), 1);
        targets.invalidated();
        QCOMPARE(lost.count(), 1);
        QCOMPARE(observation.stop().size(), 2);
        QCOMPARE(targets.stops, 1);
        targets.checks.takeFirst()(true, window);
        observation.check();
        QVERIFY(targets.checks.isEmpty());
        QCOMPARE(lost.count(), 1);

        // Bounds the guard should never report end the watch.
        observation.start({}, true);
        targets.armed({});
        QCOMPARE(lost.count(), 2);
        QVERIFY(targets.checks.isEmpty());
        observation.stop();

        // A desktop that cannot guard the window never streams the monitor.
        targets.supported = false;
        observation.start({}, true);
        QCOMPARE(lost.count(), 3);
        observation.check();
        observation.add(white, monitor);
        QVERIFY(targets.checks.isEmpty());
        QCOMPARE(streaming.count(), 1);
        QVERIFY(observation.stop().isEmpty());
    }

    void correctionTrackerSettlesSamplesWithoutRealTimeWaits()
    {
        CorrectionTracker tracker;
        CorrectionWindow window;
        window.target.applicationId = QStringLiteral("org.kde.kate");
        window.original = QStringLiteral("I use cute every day");
        window.prefix = QStringLiteral("before text ");
        window.suffix = QStringLiteral(" after text");

        QList<CorrectionEvidence> observed;
        tracker.begin(window, [&observed](const QString &original,
                                          const QString &corrected,
                                          const QString &,
                                          double confidence) {
            observed.append({original, corrected, confidence});
        });
        tracker.sample(QStringLiteral("before text I use cute every day after text"));
        tracker.sample(QStringLiteral("before text I use Qt every day after text"));
        QCOMPARE(observed.size(), 0);
        tracker.sample(QStringLiteral("before text I use Qt every day after text"));

        QCOMPARE(observed.size(), 1);
        QCOMPARE(observed.first().original, QStringLiteral("cute"));
        QCOMPARE(observed.first().corrected, QStringLiteral("Qt"));
        QVERIFY(!tracker.active());
    }

    void correctionTrackerCancelsUnsettledOrUnreadableSamples()
    {
        CorrectionTracker tracker;
        CorrectionWindow window;
        window.target.applicationId = QStringLiteral("org.kde.kate");
        window.original = QStringLiteral("cute");
        window.prefix = QStringLiteral("before text ");
        window.suffix = QStringLiteral(" after text");
        int observations = 0;
        tracker.begin(window, [&observations](const QString &, const QString &,
                                              const QString &, double) {
            ++observations;
        });
        tracker.sample(QStringLiteral("before text Qt after text"));
        tracker.cancel();
        tracker.sample(QStringLiteral("before text Qt after text"));
        QCOMPARE(observations, 0);

        tracker.begin(window, [&observations](const QString &, const QString &,
                                              const QString &, double) {
            ++observations;
        });
        tracker.sample(QStringLiteral(
            "before text Qt after text before text duplicate after text"));
        tracker.sample(QStringLiteral("before text Qt after text"));
        QCOMPARE(observations, 0);

        window.target.selectionStart = 0;
        window.target.selectionEnd = 4;
        window.target.selectedText = QStringLiteral("cute");
        tracker.begin(window, [&observations](const QString &, const QString &,
                                              const QString &, double) {
            ++observations;
        });
        tracker.sample(QStringLiteral("before text Qt after text"));
        tracker.sample(QStringLiteral("before text Qt after text"));
        QCOMPARE(observations, 0);
    }

    void correctionTrackerIgnoresEditsThatAreNotCorrections()
    {
        CorrectionWindow window;
        window.target.applicationId = QStringLiteral("org.kde.kate");
        window.original = QStringLiteral("cute");
        window.prefix = QStringLiteral("before text ");
        window.suffix = QStringLiteral(" after text");
        int observations = 0;
        const auto observed = [&observations](const QString &, const QString &,
                                              const QString &, double) {
            ++observations;
        };

        CorrectionTracker untouched;
        untouched.begin(window, observed);
        untouched.sample(QStringLiteral("before text cute after text"));
        untouched.sample(QStringLiteral("before text cute after text"));
        QCOMPARE(observations, 0);
        QVERIFY(untouched.active());

        CorrectionTracker punctuated;
        punctuated.begin(window, observed);
        punctuated.sample(QStringLiteral("before text cute! after text"));
        punctuated.sample(QStringLiteral("before text cute! after text"));
        QCOMPARE(observations, 0);

        CorrectionTracker rewritten;
        rewritten.begin(window, observed);
        rewritten.sample(QStringLiteral("before text an entirely different phrase after text"));
        rewritten.sample(QStringLiteral("before text an entirely different phrase after text"));
        QCOMPARE(observations, 0);

        // A reading caught mid-edit is no correction, but the watch goes on.
        CorrectionTracker midEdit;
        midEdit.begin(window, observed);
        midEdit.sample(QStringLiteral("before text c after text"));
        midEdit.sample(QStringLiteral("before text Qt after text"));
        midEdit.sample(QStringLiteral("before text Qt after text"));
        QCOMPARE(observations, 1);
    }

    void correctionTrackerDisablePreventsAndCancelsObservation()
    {
        CorrectionTracker tracker;
        CorrectionWindow window;
        window.target.applicationId = QStringLiteral("org.kde.kate");
        window.original = QStringLiteral("cute");
        window.prefix = QStringLiteral("before text ");
        window.suffix = QStringLiteral(" after text");
        int observations = 0;
        const auto observed = [&observations](const QString &, const QString &,
                                              const QString &, double) {
            ++observations;
        };

        tracker.setEnabled(false);
        tracker.begin(window, observed);
        tracker.sample(QStringLiteral("before text Qt after text"));
        tracker.sample(QStringLiteral("before text Qt after text"));
        QCOMPARE(observations, 0);

        tracker.setEnabled(true);
        tracker.begin(window, observed);
        tracker.sample(QStringLiteral("before text Qt after text"));
        tracker.setEnabled(false);
        tracker.sample(QStringLiteral("before text Qt after text"));
        QCOMPARE(observations, 0);

        tracker.setEnabled(true);
        tracker.begin(window, observed);
        tracker.sample(QStringLiteral("before text Qt after text"));
        tracker.sample(QStringLiteral("before text Qt after text"));
        QCOMPARE(observations, 1);
    }
};

SPEECHER_TEST_SUITE(correction_learning, CorrectionLearningTests)

#include "test_correction_learning.moc"
