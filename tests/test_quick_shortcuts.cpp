#include "common/test_suites.h"
#include "common/fake_platform.h"
#include "common/test_system_singletons.h"

#include "app/ApplicationController.h"
#include "app/GlobalShortcuts.h"
#include "core/SettingsStore.h"
#include "frontend/quick/host/QuickAccounts.h"
#include "frontend/quick/host/QuickAudio.h"
#include "frontend/quick/host/QuickLibrary.h"
#include "frontend/quick/host/QuickModels.h"
#include "frontend/quick/host/QuickNavigation.h"
#include "frontend/quick/host/QuickSettings.h"

#include <QKeyEvent>
#include <QQmlComponent>
#include <QQmlEngine>
#include <QQuickItem>
#include <QQuickWindow>
#include <QSignalSpy>

using namespace speecher;
using namespace speecher::test;

namespace {

// A shown window holding the SchemaRow for rowId, or null with the reason in
// the log.
std::unique_ptr<QQuickWindow> schemaRowWindow(QQmlEngine &engine, const QString &rowId)
{
    QQmlComponent component(&engine);
    component.setData(QStringLiteral(R"(
        import QtQuick
        import Speecher.App
        Window {
            width: 640; height: 160; visible: true
            SchemaRow { rowId: "%1"; width: parent.width }
        }
    )").arg(rowId).toUtf8(), QUrl());
    std::unique_ptr<QQuickWindow> window(qobject_cast<QQuickWindow *>(component.create()));
    if (!window || !QTest::qWaitForWindowExposed(window.get())) {
        qWarning().noquote() << "no SchemaRow window:" << component.errorString();
        return nullptr;
    }
    return window;
}

// The item in window whose QML type is typeName or built on it, or null.
QQuickItem *findItem(QQuickWindow *window, const char *typeName)
{
    for (QQuickItem *item : window->findChildren<QQuickItem *>()) {
        for (const QMetaObject *type = item->metaObject(); type; type = type->superClass()) {
            if (QByteArray(type->className()).startsWith(typeName)) {
                return item;
            }
        }
    }
    return nullptr;
}

// Sends a key to window as X11 and Wayland report it: by XKB keycode, which
// is the evdev code + 8.
void sendKey(QQuickWindow *window, QEvent::Type type, Qt::Key key, int evdev)
{
    QKeyEvent event(type, key, Qt::NoModifier, quint32(evdev + 8), 0, 0);
    QGuiApplication::sendEvent(window, &event);
}

// Clicks the ShortcutField in window so it listens, as a person starts recording.
void startListening(QQuickWindow *window, QQuickItem *field)
{
    QTest::mouseClick(window, Qt::LeftButton, {}, field->mapToScene(field->boundingRect().center()).toPoint());
    QTRY_VERIFY(field->property("listening").toBool());
}

} // namespace

class QuickShortcutTests : public QObject {
    Q_OBJECT

private slots:
    void init()
    {
        SettingsStore().raw().clear();
    }

    // Recording on the Shortcuts page's row hands the keys to the controller,
    // and setup's shortcut step then counts the shortcut as set.
    void aShortcutRecordedInTheUiIsBound()
    {
        const auto platform = std::make_shared<FakePlatformComposition>(platformComposition());
        ApplicationController controller(true, platform);
        // Setup's choices read Library.
        const QuickLibrary::ControllerScope library(&controller);
        QuickSettings settings(&controller);
        // The step's check is System's.
        test::SystemSingletons system(&controller);
        // Setup's choices read Models, as the host always has one.
        QuickModels models(&controller, &system.settings);
        QuickAccounts accounts(&controller);
        QuickAudio audio(&controller, nullptr, [] { return QList<AudioInputDeviceInfo>{}; });
        QuickNavigation navigation(nullptr);
        QQmlEngine engine;
        const std::unique_ptr<QQuickWindow> window = schemaRowWindow(engine, QStringLiteral("globalShortcut"));
        QVERIFY(window);
        QQmlComponent choicesComponent(&engine, QUrl(QStringLiteral("qrc:/qt/qml/Speecher/App/setup/SetupChoices.qml")));
        std::unique_ptr<QObject> choices(choicesComponent.create());
        QVERIFY2(choices, qPrintable(choicesComponent.errorString()));

        QQuickItem *field = findItem(window.get(), "ShortcutField");
        QVERIFY(field);
        const auto record = [&] {
            startListening(window.get(), field);
            QTest::keyClick(window.get(), Qt::Key_D, Qt::ControlModifier | Qt::AltModifier);
        };
        const auto shortcutStep = [&] {
            for (const QVariant &step : choices->property("steps").toList()) {
                if (step.toMap().value(QStringLiteral("id")) == QStringLiteral("shortcut")) {
                    return step.toMap();
                }
            }
            return QVariantMap();
        };
        QVERIFY(!shortcutStep().value(QStringLiteral("done")).toBool());

        record();
        QCOMPARE(controller.shortcuts()->binder()->shortcut(), ShortcutBinding(QKeySequence(Qt::CTRL | Qt::ALT | Qt::Key_D)));
        QCOMPARE(settings.values().value(QStringLiteral("globalShortcut")).toStringList(),
                 (QStringList{QStringLiteral("Ctrl"), QStringLiteral("Alt"), QStringLiteral("D")}));
        QTRY_VERIFY(shortcutStep().value(QStringLiteral("done")).toBool());
    }

    // Where the desktop picks the keys itself (the portal), clicking the row
    // opens its chooser. The row never listens, so no shortcut lets go of its
    // keys and pressing them records nothing.
    void aDesktopThatPicksTheKeysOpensItsChooserFromTheRow()
    {
        const auto platform = std::make_shared<FakePlatformComposition>(platformComposition());
        ApplicationController controller(true, platform);
        platform->binder->desktopChooser = true;
        QuickSettings settings(&controller);
        // The shortcut row reads System for whether the desktop gives shortcuts.
        test::SystemSingletons system(&controller);
        QVERIFY(controller.shortcuts()->setShortcut(GlobalShortcutRole::Dictation, QKeySequence(Qt::CTRL | Qt::Key_K)));
        QuickNavigation navigation(nullptr);
        QQmlEngine engine;
        const std::unique_ptr<QQuickWindow> window = schemaRowWindow(engine, QStringLiteral("globalShortcut"));
        QVERIFY(window);
        QQuickItem *field = findItem(window.get(), "ShortcutField");
        QVERIFY(field);

        QTest::mouseClick(window.get(), Qt::LeftButton, {}, field->mapToScene(field->boundingRect().center()).toPoint());
        QCOMPARE(platform->binder->registerCount, 1);
        QVERIFY(!field->property("listening").toBool());
        QTest::keyClick(window.get(), Qt::Key_D, Qt::ControlModifier | Qt::AltModifier);
        QCOMPARE(platform->binder->suspendCount, 0);
        QCOMPARE(controller.shortcuts()->binder()->shortcut(), ShortcutBinding(QKeySequence(Qt::CTRL | Qt::Key_K)));
    }

    // While a row records, every Global Shortcut lets go of its keys, so the
    // bound ones record rather than start dictation. They come back however
    // recording ends: a recorded shortcut, Escape, focus moving away, the
    // window hiding (as closing it does), or the page closing.
    void recordingInTheUiSuspendsTheShortcuts()
    {
        const auto platform = std::make_shared<FakePlatformComposition>(platformComposition());
        ApplicationController controller(true, platform);
        QuickSettings settings(&controller);
        // The shortcut row reads System for whether the desktop gives shortcuts.
        test::SystemSingletons system(&controller);
        QuickNavigation navigation(nullptr);
        QQmlEngine engine;
        std::unique_ptr<QQuickWindow> window = schemaRowWindow(engine, QStringLiteral("globalShortcut"));
        QVERIFY(window);
        QQuickItem *field = findItem(window.get(), "ShortcutField");
        QVERIFY(field);
        FakeGlobalShortcutBinder *binder = platform->binder;

        startListening(window.get(), field);
        QCOMPARE(binder->suspendCount, 1);
        QCOMPARE(platform->cancelBinder->suspendCount, 1);
        QCOMPARE(platform->pauseBinder->suspendCount, 1);
        QCOMPARE(binder->resumeCount, 0);
        QTest::keyClick(window.get(), Qt::Key_D, Qt::ControlModifier | Qt::AltModifier);
        QCOMPARE(binder->resumeCount, 1);
        QCOMPARE(platform->cancelBinder->resumeCount, 1);

        startListening(window.get(), field);
        QTest::keyClick(window.get(), Qt::Key_Escape);
        QVERIFY(!field->property("listening").toBool());
        QCOMPARE(binder->resumeCount, 2);

        startListening(window.get(), field);
        field->setFocus(false);
        QVERIFY(!field->property("listening").toBool());
        QCOMPARE(binder->resumeCount, 3);

        startListening(window.get(), field);
        window->hide();
        QVERIFY(!field->property("listening").toBool());
        QCOMPARE(binder->resumeCount, 4);
        window->show();
        QVERIFY(QTest::qWaitForWindowExposed(window.get()));

        startListening(window.get(), field);
        window.reset();
        QCOMPARE(binder->suspendCount, 5);
        QCOMPARE(binder->resumeCount, 5);
    }

    // A shortcut the controller or the desktop's chooser refuses says why in
    // its row. The next recording starts without the old reason, as do keys
    // changed elsewhere, such as from the CLI.
    void aRefusedShortcutSaysWhyInItsRow()
    {
        const auto platform = std::make_shared<FakePlatformComposition>(platformComposition());
        ApplicationController controller(true, platform);
        QuickSettings settings(&controller);
        // The shortcut row reads System for whether the desktop gives shortcuts.
        test::SystemSingletons system(&controller);
        QuickNavigation navigation(nullptr);
        QQmlEngine engine;
        const std::unique_ptr<QQuickWindow> window = schemaRowWindow(engine, QStringLiteral("globalShortcut"));
        QVERIFY(window);
        QQuickItem *row = findItem(window.get(), "SchemaRow");
        QQuickItem *field = findItem(window.get(), "ShortcutField");
        QVERIFY(row && field);
        const QString help = row->property("help").toString();
        const QString owned = QStringLiteral("Another application already owns Ctrl+Alt+D");
        platform->binder->setShortcutError = owned;

        startListening(window.get(), field);
        QTest::keyClick(window.get(), Qt::Key_D, Qt::ControlModifier | Qt::AltModifier);
        QCOMPARE(row->property("help").toString(), owned);

        startListening(window.get(), field);
        QCOMPARE(row->property("help").toString(), help);

        const QString refused = QStringLiteral("The desktop refused the shortcut");
        platform->binder->publishRegistrationResult(false, refused);
        QCOMPARE(row->property("help").toString(), refused);
        platform->binder->setShortcutError.clear();
        QVERIFY(controller.shortcuts()->setShortcut(GlobalShortcutRole::Dictation, QKeySequence(Qt::CTRL | Qt::Key_K)));
        QCOMPARE(row->property("help").toString(), help);
    }

    // A modifier pressed and let go on its own records its physical key,
    // Right Alt rather than Alt, as one key on its own. Only that physical
    // key's release records it: Left Ctrl let go while Right Ctrl, pressed
    // last, is held records nothing.
    void aModifierLetGoAloneRecordsItsPhysicalKey()
    {
        const auto platform = std::make_shared<FakePlatformComposition>(platformComposition());
        ApplicationController controller(true, platform);
        QuickSettings settings(&controller);
        // The shortcut row reads System for whether the desktop gives shortcuts.
        test::SystemSingletons system(&controller);
        QuickNavigation navigation(nullptr);
        QQmlEngine engine;
        const std::unique_ptr<QQuickWindow> window = schemaRowWindow(engine, QStringLiteral("globalShortcut"));
        QVERIFY(window);
        QQuickItem *field = findItem(window.get(), "ShortcutField");
        QVERIFY(field);
        // Most layouts make Right Alt AltGr.
        constexpr int rightAlt = 100, leftCtrl = 29, rightCtrl = 97;

        startListening(window.get(), field);
        sendKey(window.get(), QEvent::KeyPress, Qt::Key_AltGr, rightAlt);
        QVERIFY(field->property("listening").toBool());
        sendKey(window.get(), QEvent::KeyRelease, Qt::Key_AltGr, rightAlt);
        QVERIFY(!field->property("listening").toBool());
        QCOMPARE(controller.shortcuts()->binder()->shortcut(), ShortcutBinding::singleKey(QStringLiteral("AltRight")));

        startListening(window.get(), field);
        sendKey(window.get(), QEvent::KeyPress, Qt::Key_Control, leftCtrl);
        sendKey(window.get(), QEvent::KeyPress, Qt::Key_Control, rightCtrl);
        sendKey(window.get(), QEvent::KeyRelease, Qt::Key_Control, leftCtrl);
        QVERIFY(field->property("listening").toBool());
        QCOMPARE(controller.shortcuts()->binder()->shortcut(), ShortcutBinding::singleKey(QStringLiteral("AltRight")));
        sendKey(window.get(), QEvent::KeyRelease, Qt::Key_Control, rightCtrl);
        QVERIFY(!field->property("listening").toBool());
        QCOMPARE(controller.shortcuts()->binder()->shortcut(), ShortcutBinding::singleKey(QStringLiteral("ControlRight")));
    }

    // Shift and Left Ctrl, which typing presses all the time, are refused on
    // their own: the row says why, keeps listening and the saved shortcut
    // stays. Right Ctrl records.
    void aLoneKeyTypingPressesIsRefused_data()
    {
        QTest::addColumn<int>("key");
        QTest::addColumn<int>("evdev");
        QTest::addColumn<QString>("code");
        QTest::addColumn<bool>("refused");
        QTest::newRow("Left Shift") << int(Qt::Key_Shift) << 42 << QStringLiteral("ShiftLeft") << true;
        QTest::newRow("Right Shift") << int(Qt::Key_Shift) << 54 << QStringLiteral("ShiftRight") << true;
        QTest::newRow("Left Ctrl") << int(Qt::Key_Control) << 29 << QStringLiteral("ControlLeft") << true;
        QTest::newRow("Right Ctrl") << int(Qt::Key_Control) << 97 << QStringLiteral("ControlRight") << false;
    }

    void aLoneKeyTypingPressesIsRefused()
    {
        QFETCH(int, key);
        QFETCH(int, evdev);
        QFETCH(QString, code);
        QFETCH(bool, refused);
        const auto platform = std::make_shared<FakePlatformComposition>(platformComposition());
        ApplicationController controller(true, platform);
        QuickSettings settings(&controller);
        // The shortcut row reads System for whether the desktop gives shortcuts.
        test::SystemSingletons system(&controller);
        const ShortcutBinding saved(QKeySequence(Qt::CTRL | Qt::Key_K));
        QVERIFY(controller.shortcuts()->setShortcut(GlobalShortcutRole::Dictation, saved));
        QuickNavigation navigation(nullptr);
        QQmlEngine engine;
        const std::unique_ptr<QQuickWindow> window = schemaRowWindow(engine, QStringLiteral("globalShortcut"));
        QVERIFY(window);
        QQuickItem *row = findItem(window.get(), "SchemaRow");
        QQuickItem *field = findItem(window.get(), "ShortcutField");
        QVERIFY(row && field);
        const ShortcutBinding alone = ShortcutBinding::singleKey(code);

        startListening(window.get(), field);
        sendKey(window.get(), QEvent::KeyPress, Qt::Key(key), evdev);
        sendKey(window.get(), QEvent::KeyRelease, Qt::Key(key), evdev);

        QCOMPARE(field->property("listening").toBool(), refused);
        QCOMPARE(controller.shortcuts()->binder()->shortcut(), refused ? saved : alone);
        if (refused) {
            QCOMPARE(row->property("help").toString(), singleKeyRecordingRefusal(alone));
        }
    }

    // Where the desktop picks the keys itself (the portal), the binding is a
    // stand-in: the rows show the keys the desktop says it
    // assigned, and follow when it assigns others.
    void theUiShowsTheKeysTheDesktopAssigned()
    {
        const auto platform = std::make_shared<FakePlatformComposition>(platformComposition());
        ApplicationController controller(true, platform);
        QuickSettings settings(&controller);
        QVERIFY(controller.shortcuts()->setShortcut(GlobalShortcutRole::Dictation, GlobalShortcutBinder::defaultShortcut()));
        const auto shown = [&] {
            return settings.values().value(QStringLiteral("globalShortcut")).toStringList();
        };

        platform->binder->publishAssignedKeys(QStringLiteral("Ctrl+Space"));
        QCOMPARE(shown(), (QStringList{QStringLiteral("Ctrl"), QStringLiteral("Space")}));

        QSignalSpy changed(&settings, &QuickSettings::valuesChanged);
        platform->binder->publishAssignedKeys(QStringLiteral("Ctrl+Alt+K"));
        QCOMPARE(changed.count(), 1);
        QCOMPARE(shown(), (QStringList{QStringLiteral("Ctrl"), QStringLiteral("Alt"), QStringLiteral("K")}));
    }
};

SPEECHER_TEST_SUITE(quick_shortcuts, QuickShortcutTests)

#include "test_quick_shortcuts.moc"
