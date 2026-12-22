// Paste Again's wait for Speecher's own windows to give up focus.

#include "app/PasteAgain.h"
#include "common/test_doubles.h"
#include "common/test_suites.h"
#include "core/SettingsStore.h"

#include <QWindow>

// The offscreen platform gives up focus only when told to.
#include <qpa/qwindowsysteminterface.h>

using namespace speecher;

class PasteAgainTests : public QObject {
    Q_OBJECT

private slots:
    // Asked again just as focus leaves, before the first paste's wait has
    // noticed, it pastes the second text and only that, once.
    void aSecondPasteReplacesOneStillWaitingForFocus()
    {
        SettingsStore settings;
        test::FakeTargetProvider targets;
        targets.target.applicationId = QStringLiteral("org.kde.kate");
        test::FakeDelivery delivery;
        PasteAgain pasteAgain(settings, &targets, &delivery);
        QWindow window;
        window.show();
        window.requestActivate();
        QTRY_COMPARE(QGuiApplication::applicationState(), Qt::ApplicationActive);

        pasteAgain.paste(QStringLiteral("first"));
        QWindowSystemInterface::handleFocusWindowChanged(nullptr);
        QTRY_VERIFY(QGuiApplication::applicationState() != Qt::ApplicationActive);
        pasteAgain.paste(QStringLiteral("second"));
        QTest::qWait(600);

        QCOMPARE(delivery.lastText, QStringLiteral("second"));
        QCOMPARE(delivery.calls, 1);
    }
};

SPEECHER_TEST_SUITE(paste_again, PasteAgainTests)

#include "test_paste_again.moc"
