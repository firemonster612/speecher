#include "common/test_suites.h"

#include "providers/PreparationRunner.h"

#include <QElapsedTimer>
#include <QSemaphore>
#include <QSignalSpy>

#include <memory>
#include <optional>

using namespace speecher;

class PreparationRunnerTests : public QObject {
    Q_OBJECT

private slots:
    void preparationRunnerAppliesJobsInOrder()
    {
        PreparationRunner runner;
        QStringList events;
        PreparationJob speechJob;
        speechJob.run = [&events] {
            events.append(QStringLiteral("speech run"));
            return std::optional<ProviderFailure>();
        };
        speechJob.apply = [&events](const std::optional<ProviderFailure> &) {
            events.append(QStringLiteral("speech apply"));
        };
        PreparationJob refinerJob;
        refinerJob.run = [&events] {
            events.append(QStringLiteral("refiner run"));
            return std::optional<ProviderFailure>();
        };
        refinerJob.apply = [&events](const std::optional<ProviderFailure> &) {
            events.append(QStringLiteral("refiner apply"));
        };
        QSignalSpy prepared(&runner, &PreparationRunner::speechPrepared);

        runner.prepareSpeech(std::move(speechJob), std::move(refinerJob));

        QTRY_COMPARE_WITH_TIMEOUT(prepared.count(), 1, 1000);
        QCOMPARE(events, QStringList({QStringLiteral("speech run"),
                                      QStringLiteral("refiner run"),
                                      QStringLiteral("speech apply"),
                                      QStringLiteral("refiner apply")}));
        QVERIFY(!prepared.first().first().value<std::optional<ProviderFailure>>());
    }

    void preparationRunnerSkipsRefinerAfterSpeechFailure()
    {
        PreparationRunner runner;
        bool speechApplied = false;
        bool refinerRan = false;
        PreparationJob speechJob;
        speechJob.run = [] {
            return std::optional(ProviderFailure{ProviderFailureKind::Unavailable, QStringLiteral("speech failed")});
        };
        speechJob.apply = [&speechApplied](const std::optional<ProviderFailure> &) {
            speechApplied = true;
        };
        PreparationJob refinerJob;
        refinerJob.run = [&refinerRan] {
            refinerRan = true;
            return std::optional<ProviderFailure>();
        };
        QSignalSpy prepared(&runner, &PreparationRunner::speechPrepared);

        runner.prepareSpeech(std::move(speechJob), std::move(refinerJob));

        QTRY_COMPARE_WITH_TIMEOUT(prepared.count(), 1, 1000);
        QVERIFY(speechApplied);
        QVERIFY(!refinerRan);
        const auto failure = prepared.first().first().value<std::optional<ProviderFailure>>();
        QVERIFY(failure);
        QCOMPARE(failure->message, QStringLiteral("speech failed"));
    }

    void preparationRunnerCancellationSuppressesCompletion()
    {
        PreparationRunner runner;
        QSemaphore started;
        QSemaphore release;
        bool applied = false;
        PreparationJob speechJob;
        speechJob.run = [&started, &release] {
            started.release();
            release.acquire();
            return std::optional<ProviderFailure>();
        };
        speechJob.apply = [&applied](const std::optional<ProviderFailure> &) {
            applied = true;
        };
        QSignalSpy prepared(&runner, &PreparationRunner::speechPrepared);

        runner.prepareSpeech(std::move(speechJob), std::nullopt);
        QVERIFY(started.tryAcquire(1, 1000));
        runner.cancel();
        release.release();

        QTest::qWait(50);
        QCOMPARE(prepared.count(), 0);
        QVERIFY(!applied);
    }

    void preparationRunnerDestructionDoesNotWaitForBlockedJob()
    {
        const auto started = std::make_shared<QSemaphore>();
        const auto release = std::make_shared<QSemaphore>();
        auto runner = std::make_unique<PreparationRunner>();
        PreparationJob speechJob;
        speechJob.run = [started, release] {
            started->release();
            release->acquire();
            return std::optional<ProviderFailure>();
        };
        runner->prepareSpeech(std::move(speechJob), std::nullopt);
        QVERIFY(started->tryAcquire(1, 1000));

        QElapsedTimer elapsed;
        elapsed.start();
        runner.reset();

        QVERIFY(elapsed.elapsed() < 500);
        release->release();
    }

    // Each start replaces the one before, whatever kind of job either is.
    void preparationRunnerIgnoresReplacedPreparation()
    {
        PreparationRunner runner;
        QSemaphore started;
        QSemaphore release;
        bool staleApplied = false;
        PreparationJob staleJob;
        staleJob.run = [&started, &release] {
            started.release();
            release.acquire();
            return std::optional<ProviderFailure>();
        };
        staleJob.apply = [&staleApplied](const std::optional<ProviderFailure> &) {
            staleApplied = true;
        };
        QSignalSpy speechPrepared(&runner, &PreparationRunner::speechPrepared);
        QSignalSpy refinerPrepared(&runner, &PreparationRunner::refinerPrepared);

        runner.prepareSpeech(std::move(staleJob), std::nullopt);
        QVERIFY(started.tryAcquire(1, 1000));
        PreparationJob refinerJob;
        refinerJob.run = [] { return std::optional<ProviderFailure>(); };
        runner.prepareRefiner(std::move(refinerJob));
        release.release();

        QTRY_COMPARE_WITH_TIMEOUT(refinerPrepared.count(), 1, 1000);
        QVERIFY(!staleApplied);
        QTest::qWait(50);
        QCOMPARE(speechPrepared.count(), 0);
        QCOMPARE(refinerPrepared.count(), 1);
    }
};

SPEECHER_TEST_SUITE(preparation_runner, PreparationRunnerTests)

#include "test_preparation_runner.moc"
