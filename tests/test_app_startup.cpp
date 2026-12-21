#include "common/test_suites.h"
#include "common/fake_platform.h"

#include "app/AccessibilityMonitor.h"
#include "app/ApplicationController.h"
#include "app/CompositionSockets.h"
#include "core/SettingsStore.h"
#include "core/settings/SettingsKeys.h"

#include <QScopeGuard>
#include <QSignalSpy>

using namespace speecher;
using namespace speecher::test;

class AppStartupTests : public QObject {
    Q_OBJECT

private slots:
    void init()
    {
        SettingsStore().raw().clear();
    }

    void deferredStartupBindsTheShortcutAndPublishesAccessibility()
    {
        const auto platform = std::make_shared<FakePlatformComposition>(platformComposition());
        ApplicationController controller(true, platform);
        QSignalSpy accessibilityChanged(controller.accessibility(), &AccessibilityMonitor::stateChanged);
        QVERIFY(platform->binder);
        QCOMPARE(platform->binder->bindCount, 0);

        controller.frontEndReady();
        QTRY_COMPARE_WITH_TIMEOUT(accessibilityChanged.count(), 1, 250);

        QCOMPARE(platform->binder->bindCount, 1);
        QVERIFY(controller.accessibility()->supported());
        QVERIFY(controller.accessibility()->enabled());
        QVERIFY(!controller.accessibility()->persistent());

        // A front end that is ready again must not run the startup again.
        controller.frontEndReady();
        QCoreApplication::processEvents();
        QCOMPARE(platform->binder->bindCount, 1);
    }

    void accessibilityChangesRefreshTheControllersCachedState()
    {
        const auto platform = std::make_shared<FakePlatformComposition>(platformComposition());
        platform->accessibility = {true, false, false};
        ApplicationController controller(true, platform);
        QSignalSpy accessibilityChanged(controller.accessibility(), &AccessibilityMonitor::stateChanged);

        controller.frontEndReady();
        QTRY_COMPARE_WITH_TIMEOUT(accessibilityChanged.count(), 1, 250);
        QVERIFY(!controller.accessibility()->enabled());
        QVERIFY(platform->accessibilityRefresh);

        platform->accessibility = {true, true, true};
        platform->accessibilityRefresh();

        QVERIFY(controller.accessibility()->enabled());
        QVERIFY(controller.accessibility()->persistent());
        QCOMPARE(accessibilityChanged.count(), 2);
        QCOMPARE(accessibilityChanged.last().at(1).toBool(), true);
    }

    // An isolated instance has settings and a socket of its own, and leaves
    // the person's login item alone.
    void anIsolatedInstanceKeepsApartFromThePersonsOwn()
    {
        const QString personsSocket = appSocketName();
        qputenv("SPEECHER_INSTANCE", "verify");
        const auto restore = qScopeGuard([] { qunsetenv("SPEECHER_INSTANCE"); });
        QCOMPARE(SettingsKeys::application(), QStringLiteral("speecher-verify"));
        QCOMPARE(appSocketName(), QStringLiteral("speecher-verify") + personsSocket.mid(QStringLiteral("speecher").size()));

        const auto platform = std::make_shared<FakePlatformComposition>(platformComposition());
        ApplicationController controller(true, platform);
        controller.settings()->edit([](AppSettings &draft) { draft.launchAtLogin = true; return true; });
        QCOMPARE(platform->launchAtLoginRequests, 0);
    }
};

SPEECHER_TEST_SUITE(app_startup, AppStartupTests)

#include "test_app_startup.moc"
