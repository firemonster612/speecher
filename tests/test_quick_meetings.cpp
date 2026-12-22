#include "common/test_quick_steps.h"
#include "common/test_suites.h"

#include "app/ApplicationController.h"
#include "app/TrayIcon.h"
#include "core/history/HistoryStore.h"
#include "core/SettingsStore.h"
#include "frontend/quick/host/QuickFrontEnd.h"
#include "frontend/quick/host/QuickSettings.h"

#include <QClipboard>
#include <QGuiApplication>
#include <QScopeGuard>
#include <QSGRendererInterface>

using namespace speecher;
using speecher::test::findItem;
using speecher::test::openWindow;
using speecher::test::runSteps;

class QuickMeetingsTests : public QObject {
    Q_OBJECT

private slots:
    void initTestCase() { QQuickWindow::setGraphicsApi(QSGRendererInterface::Software); }

    void init()
    {
        SettingsStore settings;
        settings.raw().clear();
        QTest::failOnWarning(QRegularExpression(QStringLiteral("^QML:")));
    }

    void meetingsAreFoundReadAndNamed_data()
    {
        QTest::addColumn<QString>("theme");
        QTest::newRow("light") << QStringLiteral("light");
        QTest::newRow("dark") << QStringLiteral("dark");
    }
    void meetingsAreFoundReadAndNamed()
    {
        QFETCH(QString, theme);
        qputenv("SPEECHER_HISTORY_SEED", QFINDTESTDATA("data/history/seed.json").toUtf8());
        qputenv("SPEECHER_INSIGHTS_TODAY", "2026-11-08");
        const auto unseed = qScopeGuard([] {
            qunsetenv("SPEECHER_HISTORY_SEED");
            qunsetenv("SPEECHER_INSIGHTS_TODAY");
        });
        ApplicationController controller(true);
        QuickSettings(&controller).set(QStringLiteral("themeControl"), theme);
        TrayIcon tray(&controller);
        QuickFrontEnd ui(&controller, &tray);
        ui.showMainWindow();
        QQuickWindow *main = openWindow("Main");
        QVERIFY(main);
        QVERIFY(QTest::qWaitForWindowExposed(main));
        auto *navigation = qmlEngine(main)->singletonInstance<QuickNavigation *>(QStringLiteral("Speecher.Backend"),
                                                                                 QStringLiteral("Navigation"));
        const auto newest = [&controller](HistoryKind kind) {
            HistoryQuery query;
            query.kinds = {kind};
            query.limit = 1;
            return controller.history()->search(query).first().entry.id;
        };
        QList<std::pair<QString, std::function<void()>>> steps;
        // Meetings lists them; a search finds what was said; one opens to its
        // transcript, where it is renamed and its path copied; its settings
        // open in the list's place, from the button and from a link.
        steps.append({QStringLiteral("meetings searched"), [navigation, main, &controller, &newest] {
                          const qint64 meeting = newest(HistoryKind::Recording);
                          const QString said = controller.history()->lines(meeting).first().text.section(QLatin1Char(' '), 0, 1);
                          const QString row = QStringLiteral("historyRow_%1").arg(meeting);
                          // The page's name before, which old links still carry.
                          navigation->goToRow(QStringLiteral("recordings"), QStringLiteral("meetingList"));
                          QCOMPARE(navigation->current(), QStringLiteral("meetings"));
                          QQuickItem *page = nullptr;
                          QTRY_VERIFY((page = findItem(main->contentItem(), QStringLiteral("meetingsPage"))));
                          QTRY_VERIFY(findItem(page, row));
                          QQuickItem *search = findItem(page, QStringLiteral("meetingSearch"));
                          search->setProperty("text", QStringLiteral("nobody said this"));
                          QTRY_VERIFY(!findItem(page, row));
                          search->setProperty("text", said);
                          QTRY_VERIFY(findItem(page, row));
                      }});
        steps.append({QStringLiteral("meeting open"), [main, &controller, &newest] {
                          const qint64 meeting = newest(HistoryKind::Recording);
                          QQuickItem *page = findItem(main->contentItem(), QStringLiteral("meetingsPage"));
                          QMetaObject::invokeMethod(findItem(page, QStringLiteral("historyRow_%1").arg(meeting)), "clicked");
                          QQuickItem *reader = findItem(page, QStringLiteral("meetingReader"));
                          QTRY_COMPARE(reader->property("entryId").toLongLong(), meeting);
                          const QString path = controller.history()->entry(meeting)->transcriptPath;
                          QQuickItem *name = findItem(reader, QStringLiteral("meetingName"));
                          name->setProperty("text", QStringLiteral("Renamed sync"));
                          QMetaObject::invokeMethod(name, "editingFinished");
                          QTRY_COMPARE(controller.history()->entry(meeting)->title, QStringLiteral("Renamed sync"));
                          QCOMPARE(controller.history()->entry(meeting)->transcriptPath, path);
                          // Its path goes to whoever reads the file, an agent say.
                          QMetaObject::invokeMethod(qmlEngine(main)->singletonInstance<QObject *>(
                                                        QStringLiteral("Speecher.Backend"), QStringLiteral("History")),
                                                    "copyPath", Q_ARG(qint64, meeting));
                          QCOMPARE(QGuiApplication::clipboard()->text(), QDir::toNativeSeparators(path));
                      }});
        steps.append({QStringLiteral("meeting settings"), [navigation, main] {
                          QQuickItem *page = findItem(main->contentItem(), QStringLiteral("meetingsPage"));
                          QMetaObject::invokeMethod(findItem(page, QStringLiteral("meetingSettings")), "clicked");
                          QVERIFY(page->property("inSettings").toBool());
                          QMetaObject::invokeMethod(findItem(page, QStringLiteral("settingsBack")), "activated");
                          QVERIFY(!page->property("inSettings").toBool());
                          navigation->goToRow(QStringLiteral("meetings"), QStringLiteral("recordingAutoStop"));
                          QTRY_VERIFY(page->property("inSettings").toBool());
                          QTRY_COMPARE(navigation->pendingRow(), QString());
                      }});
        runSteps(steps, main);
    }
};

SPEECHER_TEST_SUITE(quick_meetings, QuickMeetingsTests)

#include "test_quick_meetings.moc"
