#include "common/test_suites.h"

#include "platform/mac/MacMediaController.h"

#include <utility>

using namespace speecher;

class MacMediaControllerTests : public QObject {
    Q_OBJECT

private slots:
    void failedMediaResumeRetainsOwnershipForRetry()
    {
        using Action = MacMediaController::Action;
        QList<Action> actions;
        QList<QStringList> requestedPlayers;
        MacMediaController::Completion complete;
        MacMediaController media(
            [] { return QStringList{QStringLiteral("player")}; },
            [&](Action action, const QStringList &players, MacMediaController::Completion completion) {
                actions << action;
                requestedPlayers << players;
                complete = std::move(completion);
            });
        media.pausePlaying();
        complete({QStringLiteral("player")});
        media.resumePaused();
        complete({QStringLiteral("player")});
        QCOMPARE(actions.size(), 2); // Failed resume does not spin.
        media.resumePaused();
        QCOMPARE(actions.size(), 3);
        QCOMPARE(actions.last(), Action::Resume);
        QCOMPARE(requestedPlayers.last(), QStringList{QStringLiteral("player")});
        complete({});
        media.resumePaused();
        QCOMPARE(actions.size(), 3); // Successful resume relinquishes ownership.
    }

    void mediaOperationsStayOrderedAcrossSessions_data()
    {
        QTest::addColumn<bool>("pauseStillRunning");
        QTest::newRow("late pause") << true;
        QTest::newRow("late resume") << false;
    }

    void mediaOperationsStayOrderedAcrossSessions()
    {
        QFETCH(bool, pauseStillRunning);
        using Action = MacMediaController::Action;
        QList<std::pair<Action, MacMediaController::Completion>> pending;
        bool playing = true;
        MacMediaController media(
            [] { return QStringList{QStringLiteral("player")}; },
            [&](Action action, const QStringList &, MacMediaController::Completion completion) {
                pending.append({action, std::move(completion)});
            });
        const auto complete = [&] {
            auto [action, completion] = pending.takeFirst();
            const bool wasPlaying = playing;
            playing = action == Action::Resume;
            completion(action == Action::Pause && wasPlaying
                           ? QStringList{QStringLiteral("player")} : QStringList{});
        };

        media.pausePlaying();
        if (!pauseStillRunning) complete();
        media.resumePaused();
        media.pausePlaying();
        QCOMPARE(pending.size(), 1);
        complete();
        if (!pending.isEmpty()) complete();
        QVERIFY(!playing);
        QVERIFY(pending.isEmpty());

        media.resumePaused();
        QCOMPARE(pending.size(), 1);
        complete();
        QVERIFY(playing);
        QVERIFY(pending.isEmpty());
    }
};

SPEECHER_TEST_SUITE(mac_media_controller, MacMediaControllerTests)

#include "test_mac_media_controller.moc"
