// Noticing calls, with a microphone, a clock, notifications and a recorder
// the tests drive.
#include "common/test_suites.h"

#include "common/fake_platform.h"

#include "app/AppFrontEnd.h"
#include "app/ApplicationController.h"
#include "core/CallApps.h"
#include "core/SettingsStore.h"
#include "frontend/quick/host/QuickRecording.h"
#include "platform/MicrophoneUsers.h"
#include "platform/Notifier.h"
#include "recording/CallDetector.h"

#include <QScopeGuard>
#include <QSignalSpy>

using namespace speecher;

namespace {

class FakeMicrophone final : public MicrophoneUsers {
public:
    using MicrophoneUsers::MicrophoneUsers;

    void setWatching(bool on) override { watching = on; }
    QList<MicrophoneUser> users() const override { return holders; }
    QStringList windowTitles(const MicrophoneUser &) const override { return titles; }

    void hold(const QStringList &programs)
    {
        holders.clear();
        for (const QString &program : programs) {
            holders.append({program});
        }
        emit changed();
    }

    bool watching = false;
    QList<MicrophoneUser> holders;
    QStringList titles;
};

class FakeNotifier final : public Notifier {
public:
    using Notifier::Notifier;

    void show(const Notification &notification) override { shown.append(notification); }
    void withdraw(int id) override
    {
        shown.removeIf([id](const Notification &notification) { return notification.id == id; });
    }

    QStringList titles() const
    {
        QStringList titles;
        for (const Notification &notification : shown) {
            titles.append(notification.title);
        }
        return titles;
    }
    // A press by the button's words, or on the newest notification itself. It
    // stays up, as some desktops leave it.
    void press(const QString &text = {})
    {
        QVERIFY(!shown.isEmpty());
        const Notification last = shown.last();
        for (const NotificationButton &button : last.buttons) {
            if (button.text == text) {
                emit pressed(last.id, button.id);
                return;
            }
        }
        QVERIFY2(text.isEmpty(), qPrintable(text));
        emit pressed(last.id, {});
    }

    QList<Notification> shown;
};

// Records what the controller asks the user interface for.
class WindowRequests final : public AppFrontEnd {
public:
    QStringList requests;

    void showMainWindow() override {}
    void hideMainWindow() override {}
    void showSettingsWindow() override {}
    void showPage(const QString &pageId) override { requests.append(QStringLiteral("page ") + pageId); }
    void showSetupAssistant(SetupAssistantPage) override {}
    void showTranscribeFiles(const QStringList &) override {}
    void showDictationError(const QString &, const PopupErrorAction &) override
    {
        requests.append(QStringLiteral("error"));
    }
    void alert() override {}
    void notify(const QString &title, const QString &, const QString &pageId) override
    {
        requests.append(QStringLiteral("notify %1, %2").arg(title, pageId));
    }
    void notifyIfNoWindowShown(const QString &, const QString &, const QString &) override {}
};

struct Fixture {
    FakeMicrophone microphone;
    FakeNotifier notifier;
    bool recording = false;
    int starts = 0;
    qint64 now = 0;
    RecordingSettings settings;
    CallDetector detector{&microphone, &notifier,
                          {.active = [this] { return recording; },
                           .start = [this](auto started) { ++starts; setRecording(true); started(true); },
                           .stop = [this] { setRecording(false); }},
                          [this] { return now; }};

    Fixture() { detector.applySettings(settings); }

    void setRecording(bool on)
    {
        recording = on;
        detector.recorderChanged();
    }
    // In small steps, as the detector's own timer would come by.
    void pass(qint64 ms)
    {
        for (const qint64 until = now + ms; now < until;) {
            now = qMin(now + 500, until);
            detector.update();
        }
    }
    void choose(const QString &app, CallAppChoice choice)
    {
        settings.callApps.insert(app, choice);
        detector.applySettings(settings);
    }
    void joinCall(const QString &program = QStringLiteral("slack"))
    {
        microphone.hold({program});
        pass(3000);
    }
    // Lets go of the microphone until the call is over.
    void leaveCall()
    {
        microphone.hold({});
        pass(10000);
    }
};

const QStringList slackStarted{QStringLiteral("Slack huddle started")};
const QStringList slackEnded{QStringLiteral("Slack huddle ended")};
const QString startRecording = QStringLiteral("Start meeting recording");

} // namespace

class CallDetectorTests : public QObject {
    Q_OBJECT

private slots:
    void programsAreKnownByEachSystemsIds_data()
    {
        QTest::addColumn<QString>("program");
        QTest::addColumn<QString>("app");
        const auto row = [](const char *program, const char *app) {
            QTest::newRow(program) << QString::fromLatin1(program) << QString::fromLatin1(app);
        };
        row("slack", "slack");
        row("com.tinyspeck.slackmacgap", "slack");
        row("teams-for-linux", "teams");
        row("com.microsoft.teams2", "teams");
        row("ms-teams.exe", "teams");
        row("zoom", "zoom");
        row("us.zoom.xos", "zoom");
        row("Zoom.exe", "zoom");
        row("DiscordCanary", "discord");
        row("com.hnc.Discord", "discord");
        row("ZoomText.exe", "");
        row("speecher", "");
        row("chrome", "");
    }
    void programsAreKnownByEachSystemsIds()
    {
        QFETCH(QString, program);
        const CallApp *app = callAppFor(program);
        QTEST(app ? app->id : QString(), "app");
    }

    void browsersAndMeetTitles()
    {
        for (const char *browser : {"chrome", "com.google.Chrome", "firefox", "msedge.exe", "brave", "vivaldi-bin",
                                    "com.apple.Safari", "com.microsoft.edgemac", "app.zen_browser.zen"}) {
            QVERIFY2(isBrowserProgram(QString::fromLatin1(browser)), browser);
        }
        QVERIFY(!isBrowserProgram(QStringLiteral("obs")));
        QVERIFY(showsMeetCall({QStringLiteral("Inbox - Google Chrome"), QStringLiteral("Meet - abc-defg-hij - Google Chrome")}));
        QVERIFY(showsMeetCall({QStringLiteral("Meet – Weekly sync — Mozilla Firefox")}));
        QVERIFY(showsMeetCall({QStringLiteral("Google Meet - Meet – abc-defg-hij")}));
        QVERIFY(!showsMeetCall({QStringLiteral("Google Meet - Google Chrome"), QStringLiteral("Meet the team"), QString()}));
    }

    void asksOnceAnAppHasHeldTheMicrophone()
    {
        Fixture f;
        QSignalSpy changes(&f.detector, &CallDetector::callChanged);
        f.microphone.hold({QStringLiteral("slack")});
        f.pass(2900);
        QVERIFY(f.notifier.shown.isEmpty());
        QVERIFY(!f.detector.call());

        f.pass(100);
        QCOMPARE(f.notifier.titles(), slackStarted);
        QCOMPARE(f.notifier.shown.last().message, QStringLiteral("Record it and see who says what."));
        QCOMPARE(f.detector.call()->app, QStringLiteral("slack"));
        QCOMPARE(f.detector.call()->name, QStringLiteral("Slack huddle"));
        // Since it took the microphone, not since Speecher was sure.
        QVERIFY(qAbs(f.detector.call()->startedAt.msecsTo(QDateTime::currentDateTime()) - 3000) < 1000);
        QCOMPARE(changes.count(), 1);

        f.notifier.press(startRecording);
        QCOMPARE(f.starts, 1);
        QVERIFY(f.notifier.shown.isEmpty());
    }

    // A sound check, or an app that only looks at the microphone.
    void aShortHoldIsNoCall()
    {
        Fixture f;
        f.microphone.hold({QStringLiteral("slack")});
        f.pass(2000);
        f.microphone.hold({});
        f.pass(1000);
        f.microphone.hold({QStringLiteral("slack")});
        f.pass(2000);
        QVERIFY(f.notifier.shown.isEmpty());
    }

    void otherProgramsAndSpeecherAreNoCall()
    {
        Fixture f;
        f.microphone.hold({QStringLiteral("obs"), QStringLiteral("speecher")});
        f.pass(60000);
        QVERIFY(f.notifier.shown.isEmpty());
        QVERIFY(!f.detector.call());
    }

    void notNowIsForThatCallAlone()
    {
        Fixture f;
        f.joinCall();
        f.notifier.press(QStringLiteral("Not now"));
        // Muted, then on another microphone.
        f.microphone.hold({});
        f.pass(9000);
        f.microphone.hold({QStringLiteral("slack")});
        f.pass(60000);
        QVERIFY(f.notifier.shown.isEmpty());
        QCOMPARE(f.starts, 0);
        QVERIFY(f.detector.call());

        f.leaveCall();
        QVERIFY(!f.detector.call());
        f.joinCall();
        QCOMPARE(f.notifier.titles(), slackStarted);
    }

    void aQuestionGoesWithItsCall()
    {
        Fixture f;
        f.joinCall();
        f.leaveCall();
        QVERIFY(f.notifier.shown.isEmpty());
    }

    void pressingTheNotificationOpensMeetings()
    {
        Fixture f;
        QSignalSpy opened(&f.detector, &CallDetector::meetingsRequested);
        f.joinCall();
        f.notifier.press();
        QCOMPARE(opened.count(), 1);
        QCOMPARE(f.starts, 0);
    }

    void recordsByItself()
    {
        Fixture f;
        QSignalSpy opened(&f.detector, &CallDetector::meetingsRequested);
        f.choose(QStringLiteral("slack"), CallAppChoice::Record);
        f.joinCall();
        QCOMPARE(f.starts, 1);
        QCOMPARE(f.notifier.titles(), QStringList{QStringLiteral("Recording your Slack huddle")});
        f.notifier.press(QStringLiteral("Open"));
        QCOMPARE(opened.count(), 1);
        QVERIFY(f.recording);

        f.leaveCall();
        f.pass(15000);
        f.joinCall();
        f.notifier.press(QStringLiteral("Stop"));
        QVERIFY(!f.recording);
        // Stopped by the person, so not started or asked about again.
        f.pass(60000);
        QCOMPARE(f.starts, 2);
        QVERIFY(f.notifier.shown.isEmpty());
    }

    void ignoredAppsAndTheSwitchOff()
    {
        Fixture f;
        QVERIFY(f.microphone.watching);
        f.choose(QStringLiteral("slack"), CallAppChoice::Ignore);
        f.joinCall();
        QVERIFY(f.notifier.shown.isEmpty());
        QVERIFY(!f.detector.call());

        // Chosen during the call.
        f.joinCall(QStringLiteral("discord"));
        QCOMPARE(f.notifier.titles(), QStringList{QStringLiteral("Discord call started")});
        f.choose(QStringLiteral("discord"), CallAppChoice::Ignore);
        QVERIFY(f.notifier.shown.isEmpty());
        QVERIFY(!f.detector.call());

        f.joinCall(QStringLiteral("zoom"));
        QCOMPARE(f.notifier.titles(), QStringList{QStringLiteral("Zoom call started")});
        f.settings.detectCalls = false;
        f.detector.applySettings(f.settings);
        QVERIFY(!f.microphone.watching);
        QVERIFY(f.notifier.shown.isEmpty());
        QVERIFY(!f.detector.call());
    }

    void nothingIsAskedWhileRecording()
    {
        Fixture f;
        f.setRecording(true);
        f.joinCall();
        QVERIFY(f.notifier.shown.isEmpty());
        // That recording began before the call, so the call's end leaves it.
        f.leaveCall();
        f.pass(60000);
        QVERIFY(f.recording);
        QVERIFY(f.notifier.shown.isEmpty());
    }

    void aRecordingStartedElsewhereAnswersTheQuestion()
    {
        Fixture f;
        f.joinCall();
        f.setRecording(true);
        QVERIFY(f.notifier.shown.isEmpty());
        // Started while the call was on, so its end stops it.
        f.leaveCall();
        QCOMPARE(f.notifier.titles(), slackEnded);
        f.pass(15000);
        QVERIFY(!f.recording);
    }

    void stopsFifteenSecondsAfterTheCall()
    {
        Fixture f;
        f.joinCall();
        f.notifier.press(startRecording);
        f.leaveCall();
        QCOMPARE(f.notifier.titles(), slackEnded);
        QCOMPARE(f.notifier.shown.last().message, QStringLiteral("Stopping the recording in 15 seconds."));
        QVERIFY(!f.detector.call());
        f.pass(14900);
        QVERIFY(f.recording);
        f.pass(100);
        QVERIFY(!f.recording);
        QVERIFY(f.notifier.shown.isEmpty());
    }

    void theEndsButtons()
    {
        Fixture f;
        f.joinCall();
        f.notifier.press(startRecording);
        f.leaveCall();
        f.notifier.press(QStringLiteral("Stop now"));
        QVERIFY(!f.recording);

        f.joinCall();
        f.notifier.press(startRecording);
        f.leaveCall();
        f.notifier.press(QStringLiteral("Keep recording"));
        f.pass(60000);
        QVERIFY(f.recording);
    }

    void takingTheMicrophoneAgainStopsNothing()
    {
        Fixture f;
        f.joinCall();
        f.notifier.press(startRecording);
        const QDateTime startedAt = f.detector.call()->startedAt;
        f.leaveCall();
        f.pass(14000);
        f.microphone.hold({QStringLiteral("slack")});
        f.pass(60000);
        QVERIFY(f.recording);
        QVERIFY(f.notifier.shown.isEmpty());
        QCOMPARE(f.detector.call()->startedAt, startedAt);
        // And it still ends.
        f.leaveCall();
        f.pass(15000);
        QVERIFY(!f.recording);
    }

    void theEndAsksOrKeeps()
    {
        Fixture f;
        f.settings.callEnd = CallEndChoice::Ask;
        f.detector.applySettings(f.settings);
        f.joinCall();
        f.notifier.press(startRecording);
        f.leaveCall();
        f.pass(60000);
        QVERIFY(f.recording);
        QCOMPARE(f.notifier.titles(), slackEnded);
        f.notifier.press(QStringLiteral("Stop recording"));
        QVERIFY(!f.recording);

        f.settings.callEnd = CallEndChoice::Keep;
        f.detector.applySettings(f.settings);
        f.joinCall();
        f.notifier.press(startRecording);
        f.leaveCall();
        f.pass(60000);
        QVERIFY(f.recording);
        QVERIFY(f.notifier.shown.isEmpty());
    }

    // The next call can begin before the last one's recording has stopped.
    void theNextCallIsAskedAboutOnceTheLastRecordingStops()
    {
        Fixture f;
        f.joinCall();
        f.notifier.press(startRecording);
        f.leaveCall();
        f.joinCall(QStringLiteral("zoom"));
        QCOMPARE(f.notifier.titles(), slackEnded);
        f.pass(12000);
        QVERIFY(!f.recording);
        QCOMPARE(f.notifier.titles(), QStringList{QStringLiteral("Zoom call started")});
    }

    void aRecordingOfTwoCallsStopsAfterTheLast()
    {
        Fixture f;
        f.microphone.hold({QStringLiteral("slack"), QStringLiteral("zoom")});
        f.pass(3000);
        f.setRecording(true);
        f.microphone.hold({QStringLiteral("zoom")});
        f.pass(60000);
        QVERIFY(f.recording);
        QVERIFY(f.notifier.shown.isEmpty());
        f.leaveCall();
        QCOMPARE(f.notifier.titles(), QStringList{QStringLiteral("Zoom call ended")});
    }

    void aBrowserIsACallByItsTitle()
    {
        Fixture f;
        f.joinCall(QStringLiteral("chrome"));
        f.pass(60000);
        QVERIFY(!f.detector.call());

        f.microphone.titles = {QStringLiteral("Meet - abc-defg-hij - Google Chrome")};
        f.pass(3500);
        QCOMPARE(f.notifier.titles(), QStringList{QStringLiteral("Google Meet call started")});
        // Another tab in front, for the rest of the call.
        f.microphone.titles = {QStringLiteral("Inbox - Google Chrome")};
        f.pass(60000);
        QVERIFY(f.detector.call());
        f.leaveCall();
        QVERIFY(!f.detector.call());
    }

    // The whole way through the running app, at its own pace: update() is
    // only the other tests' way to hurry it.
    void theAppAsksAndAnswers()
    {
        SettingsStore().raw().clear();
        FakeMicrophone *microphone = nullptr;
        FakeNotifier *notifier = nullptr;
        const auto platform = std::make_shared<test::FakePlatformComposition>(platformComposition());
        platform->microphoneUsers = [&](QObject *parent) { return microphone = new FakeMicrophone(parent); };
        platform->notifiers = [&](QObject *parent) { return notifier = new FakeNotifier(parent); };
        ApplicationController controller(true, platform);
        QuickRecording recording(&controller);
        WindowRequests windows;
        controller.setFrontEnd(&windows);
        const auto detach = qScopeGuard([&controller] { controller.setFrontEnd(nullptr); });
        controller.frontEndReady();
        QTest::qWait(50);
        // Nothing before setup is done.
        QVERIFY(!microphone->watching);
        controller.completeSetup();
        QVERIFY(microphone->watching);

        microphone->hold({QStringLiteral("zoom")});
        QTRY_COMPARE_WITH_TIMEOUT(notifier->titles(), QStringList{QStringLiteral("Zoom call started")}, 10000);
        QCOMPARE(recording.call().value(QStringLiteral("app")).toString(), QStringLiteral("zoom"));
        QCOMPARE(recording.call().value(QStringLiteral("name")).toString(), QStringLiteral("Zoom call"));
        QVERIFY(recording.call().value(QStringLiteral("startedAt")).toDateTime().isValid());

        // A desktop that can't show it as it is.
        emit notifier->failed(notifier->shown.last());
        QCOMPARE(windows.requests, QStringList{QStringLiteral("notify Zoom call started, meetings")});
        emit notifier->pressed(notifier->shown.last().id, {});
        QCOMPARE(windows.requests.last(), QStringLiteral("page meetings"));
        // The start waits for the microphone's grant; refused, it says so.
        notifier->press(startRecording);
        QCOMPARE(recording.state(), QStringLiteral("starting"));
        platform->microphoneAnswer(false);
        QCOMPARE(windows.requests.last(), QStringLiteral("error"));
        QCOMPARE(recording.state(), QStringLiteral("off"));
    }
};

SPEECHER_TEST_SUITE(call_detector, CallDetectorTests)
#include "test_call_detector.moc"
