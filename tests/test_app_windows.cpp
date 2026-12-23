#include "common/test_suites.h"
#include "common/fake_platform.h"

#include "app/AppFrontEnd.h"
#include "app/ApplicationController.h"
#include "app/IpcCommandHandler.h"
#include "core/SettingsStore.h"
#include "core/settings/SettingsKeys.h"
#include "dictation/DictationSession.h"
#include "providers/LocalModelStore.h"

#include <QDateTime>

using namespace speecher;
using namespace speecher::test;

namespace {

// Records what the controller asks of a user interface, so the seam can be
// checked without a window on screen.
class FakeAppFrontEnd final : public AppFrontEnd {
public:
    void showMainWindow() override
    {
        calls << QStringLiteral("showMainWindow");
    }

    void hideMainWindow() override
    {
        calls << QStringLiteral("hideMainWindow");
    }

    void showSettingsWindow() override
    {
        calls << QStringLiteral("showSettingsWindow");
    }

    void showSetupAssistant(SetupAssistantPage page) override
    {
        calls << (page == SetupAssistantPage::All
                      ? QStringLiteral("showSetupAssistant")
                      : QStringLiteral("showSetupAssistant GlobalShortcut"));
    }

    void showTranscribeFiles(const QStringList &paths) override
    {
        calls << QStringLiteral("showTranscribeFiles ") + paths.join(QLatin1Char(' '));
    }

    void showDictationError(const QString &message, const PopupErrorAction &) override
    {
        calls << QStringLiteral("showDictationError ") + message;
    }

    void alert() override
    {
        calls << QStringLiteral("alert");
    }

    void showPage(const QString &) override {}
    void notify(const QString &, const QString &, const QString &) override {}
    void notifyIfNoWindowShown(const QString &title, const QString &message, const QString &) override
    {
        calls << QStringLiteral("notify %1: %2").arg(title, message);
    }

    QStringList calls;
};

} // namespace

class AppWindowTests : public QObject {
    Q_OBJECT

private slots:
    void init()
    {
        SettingsStore().raw().clear();
    }

    void windowRequestsGoToTheFrontEnd()
    {
        const auto platform = std::make_shared<FakePlatformComposition>(platformComposition());
        ApplicationController controller(true, platform);
        FakeAppFrontEnd frontEnd;
        controller.setFrontEnd(&frontEnd);
        controller.settings()->edit([](AppSettings &draft) { draft.setupCompleted = true; return true; });

        controller.showMain();
        controller.showSettings();
        controller.showSetup();

        QCOMPARE(frontEnd.calls,
                 QStringList({QStringLiteral("showMainWindow"),
                              QStringLiteral("showSettingsWindow"),
                              QStringLiteral("showSetupAssistant")}));
    }

    void unfinishedSetupSendsTheUserToTheAssistantInstead()
    {
        const auto platform = std::make_shared<FakePlatformComposition>(platformComposition());
        ApplicationController controller(true, platform);
        FakeAppFrontEnd frontEnd;
        controller.setFrontEnd(&frontEnd);
        controller.settings()->edit([](AppSettings &draft) { draft.setupCompleted = false; return true; });

        controller.showMain();
        controller.showSettings();

        QCOMPARE(frontEnd.calls,
                 QStringList({QStringLiteral("showSetupAssistant"),
                              QStringLiteral("showSetupAssistant")}));
    }

    // A silent start that can't be, for want of its model, leaves the dictation
    // under way and its popup alone.
    void aStartDuringADictationSaysNothing()
    {
        const auto platform = std::make_shared<FakePlatformComposition>(platformComposition());
        ApplicationController controller(true, platform);
        FakeAppFrontEnd frontEnd;
        controller.setFrontEnd(&frontEnd);
        controller.settings()->edit([](AppSettings &draft) { draft.setupCompleted = true; return true; });
        controller.session()->startListening();
        QCOMPARE(controller.session()->state(), DictationState::Starting);

        controller.startListeningWith({.silent = true});

        QCOMPARE(frontEnd.calls, QStringList());
        QCOMPARE(controller.session()->state(), DictationState::Starting);
    }

    // Without its model it can't start; it never turns to the microphone.
    void theSilentShortcutNeverAsksForTheMicrophone()
    {
        const auto platform = std::make_shared<FakePlatformComposition>(platformComposition());
        ApplicationController controller(true, platform);
        FakeAppFrontEnd frontEnd;
        controller.setFrontEnd(&frontEnd);
        controller.settings()->edit([](AppSettings &draft) { draft.setupCompleted = true; return true; });

        emit platform->silentBinder->activated();

        QCOMPARE(frontEnd.calls.size(), 1);
        QVERIFY(frontEnd.calls.first().startsWith(QStringLiteral("showDictationError")));
        QVERIFY(!platform->microphoneAnswer);
    }

    void transcribeCommandOpensTheFilesOnTheFrontEnd()
    {
        const auto platform = std::make_shared<FakePlatformComposition>(platformComposition());
        ApplicationController controller(true, platform);
        FakeAppFrontEnd frontEnd;
        controller.setFrontEnd(&frontEnd);
        controller.settings()->edit([](AppSettings &draft) { draft.setupCompleted = true; return true; });

        controller.ipcCommands()->handle(
            {IpcCommand::Transcribe, {}, {QStringLiteral("/a.wav"), QStringLiteral("/b.mp3")}}, nullptr);

        QCOMPARE(frontEnd.calls, QStringList({QStringLiteral("showTranscribeFiles /a.wav /b.mp3")}));
    }

    void filesOpenedBeforeSetupOpenOnceItCompletes()
    {
        const auto platform = std::make_shared<FakePlatformComposition>(platformComposition());
        ApplicationController controller(true, platform);
        FakeAppFrontEnd frontEnd;
        controller.setFrontEnd(&frontEnd);
        controller.settings()->edit([](AppSettings &draft) { draft.setupCompleted = false; return true; });

        controller.showTranscribeFiles({QStringLiteral("/a.wav")});
        controller.ipcCommands()->handle({IpcCommand::Transcribe, {}, {QStringLiteral("/b.wav")}}, nullptr);
        QCOMPARE(frontEnd.calls,
                 QStringList({QStringLiteral("showSetupAssistant"), QStringLiteral("showSetupAssistant")}));

        controller.completeSetup();
        QTRY_COMPARE(frontEnd.calls.size(), 3);
        QCOMPARE(frontEnd.calls.last(), QStringLiteral("showTranscribeFiles /a.wav /b.wav"));
    }

    void aFinishedModelDownloadIsAnnouncedThroughTheFrontEnd()
    {
        const auto platform = std::make_shared<FakePlatformComposition>(platformComposition());
        ApplicationController controller(true, platform);
        FakeAppFrontEnd frontEnd;
        controller.setFrontEnd(&frontEnd);
        controller.settings()->edit([&](AppSettings &draft) {
            localModelId(draft.speech) = QStringLiteral("moonshine-small");
            draft.speech.services.order = {QStringLiteral("local")};
            return true;
        });

        emit controller.localModelStore()->downloadFinished(QStringLiteral("moonshine-small"));

        QCOMPARE(frontEnd.calls,
                 QStringList({QStringLiteral("notify Moonshine Small is ready: You can start "
                                             "dictating. Speech stays on this computer.")}));
    }

    // The token an earlier release wrote before restarting into this one
    // reopens the main window, once.
    void anUpdateRelaunchReopensTheMainWindowOnce()
    {
        const auto platform = std::make_shared<FakePlatformComposition>(platformComposition());
        ApplicationController controller(true, platform);
        FakeAppFrontEnd frontEnd;
        controller.setFrontEnd(&frontEnd);
        controller.settings()->edit([](AppSettings &draft) { draft.setupCompleted = true; return true; });
        controller.settings()->raw().setValue(SettingsKeys::UpdatesRestoreState, QStringLiteral("listening,settings"));
        controller.settings()->raw().setValue(SettingsKeys::UpdatesRestoreStateTime,
                                              QDateTime::currentMSecsSinceEpoch());

        controller.reopenMainWindowAfterUpdate();
        controller.reopenMainWindowAfterUpdate();
        QTRY_COMPARE(frontEnd.calls, QStringList({QStringLiteral("showMainWindow")}));
        QCoreApplication::processEvents();
        QCOMPARE(frontEnd.calls.size(), 1);
    }
};

SPEECHER_TEST_SUITE(app_windows, AppWindowTests)

#include "test_app_windows.moc"
