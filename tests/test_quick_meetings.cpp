#include "common/fake_platform.h"
#include "common/test_quick_steps.h"
#include "common/test_suites.h"
#include "common/transcription_fixtures.h"

#include "app/ApplicationController.h"
#include "app/HistoryKeeper.h"
#include "app/MeetingVoices.h"
#include "app/TrayIcon.h"
#include "core/history/HistoryStore.h"
#include "core/SettingsStore.h"
#include "dictation/DictationSession.h"
#include "frontend/quick/host/QuickFrontEnd.h"
#include "frontend/quick/host/QuickSettings.h"
#include "providers/ProviderRegistry.h"
#include "recording/RecordingSession.h"

#include <QClipboard>
#include <QGuiApplication>
#include <QScopeGuard>
#include <QSGRendererInterface>

#include <algorithm>

using namespace speecher;
using speecher::test::findItem;
using speecher::test::openWindow;
using speecher::test::runSteps;

namespace {

// A call Speecher can record: fake microphone and call audio, a service that
// writes what endUtterance says, and a tracker the test settles.
struct FakeCall {
    explicit FakeCall(bool keepAudio)
        : platform(std::make_shared<test::FakePlatformComposition>(platformComposition()))
        , controller(true, withAudio(platform, &audio))
    {
        controller.settings()->edit([&](AppSettings &draft) {
            draft.recording.first = ServiceChoice{QStringLiteral("codex")};
            draft.recording.folder = folder.path();
            draft.recording.keepAudio = keepAudio;
            return true;
        });
        controller.providerRegistry()->registerSpeechProvider(
            {QStringLiteral("codex"), QStringLiteral("Codex")}, [this](QObject *parent) {
                auto *codex = new test::FakeSpeechTranscriber(parent);
                codex->providerId = QStringLiteral("codex");
                codex->streamsFinals = true;
                codex->onStartAttempt = [codex] { codex->emitConnected(); };
                heard << codex;
                return codex;
            });
        controller.providerRegistry()->registerSpeakerTracker([this](const LocalRunsOn &, SpeakerTracker::Mode, QObject *parent) {
            return tracker = new test::FakeSpeakerTracker(parent);
        });
    }

    static std::shared_ptr<test::FakePlatformComposition> withAudio(std::shared_ptr<test::FakePlatformComposition> platform,
                                                                    QPointer<test::FakeAudioInput> *audio)
    {
        platform->audioInputs = [](QObject *parent) { return new test::FakeAudioInput(parent); };
        platform->systemAudioInputs = [audio](QObject *parent) { return *audio = new test::FakeAudioInput(parent); };
        return platform;
    }

    // Someone on the call says words for a second, then stops.
    void say(const QString &words)
    {
        test::FakeSpeechTranscriber *them = heard.last();
        them->onEndUtterance = [them, words] { them->emitFinalText(words); };
        for (int chunk = 0; chunk < 30; ++chunk) {
            audio->pushAudio(QByteArray(3200, chunk < 10 ? '\x20' : '\0'));
        }
    }

    QTemporaryDir folder;
    QPointer<test::FakeAudioInput> audio;
    QPointer<test::FakeSpeakerTracker> tracker;
    QList<QPointer<test::FakeSpeechTranscriber>> heard;
    std::shared_ptr<test::FakePlatformComposition> platform;
    ApplicationController controller;
};

} // namespace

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
                          // The reader and the list behind it follow History.
                          const auto title = [](const QVariant &entry) { return entry.toMap().value(QStringLiteral("title")).toString(); };
                          QTRY_COMPARE(title(reader->property("entry")), QStringLiteral("Renamed sync"));
                          const QVariantMap day = page->property("days").toList().first().toMap();
                          QCOMPARE(title(day.value(QStringLiteral("entries")).toList().first()), QStringLiteral("Renamed sync"));
                          // Its path goes to whoever reads the file, an agent say.
                          QMetaObject::invokeMethod(qmlEngine(main)->singletonInstance<QObject *>(
                                                        QStringLiteral("Speecher.Backend"), QStringLiteral("History")),
                                                    "copyPath", Q_ARG(qint64, meeting));
                          QCOMPARE(QGuiApplication::clipboard()->text(), QDir::toNativeSeparators(path));
                      }});
        steps.append({QStringLiteral("a second pass that failed"), [&controller, main, &newest] {
                          const qint64 meeting = newest(HistoryKind::Recording);
                          controller.history()->setSecondPass(
                              meeting, {.state = HistorySecondPass::State::Failed, .problem = QStringLiteral("it is offline.")});
                          QQuickItem *page = findItem(main->contentItem(), QStringLiteral("meetingsPage"));
                          QQuickItem *card = nullptr;
                          QTRY_VERIFY((card = findItem(findItem(page, QStringLiteral("meetingReader")), QStringLiteral("secondPass"))));
                          QTRY_VERIFY(card->property("open").toBool());
                          if (!speecher::test::captureDir().isEmpty()) {
                              return;
                          }
                          QMetaObject::invokeMethod(findItem(card, QStringLiteral("keepWords")), "clicked");
                          QTRY_VERIFY(!card->property("open").toBool());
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

    // Delete on the meeting being recorded, listed in History, goes to it on
    // Meetings, before History has opened anything in its reader.
    void deletingTheRunningMeetingGoesToIt()
    {
        FakeCall call(false);
        ApplicationController &controller = call.controller;
        TrayIcon tray(&controller);
        QuickFrontEnd ui(&controller, &tray);
        ui.showMainWindow();
        QQuickWindow *main = openWindow("Main");
        QVERIFY(main);
        QVERIFY(QTest::qWaitForWindowExposed(main));
        std::optional<QString> outcome;
        controller.recording()->start({}, [&outcome](const QString &error) { outcome = error; });
        QTRY_VERIFY(outcome.has_value());
        QCOMPARE(*outcome, QString());
        auto *navigation = qmlEngine(main)->singletonInstance<QuickNavigation *>(QStringLiteral("Speecher.Backend"),
                                                                                 QStringLiteral("Navigation"));
        navigation->go(QStringLiteral("history"));
        const qint64 meeting = controller.recordingHistoryId();
        QQuickItem *row = nullptr;
        QTRY_VERIFY((row = findItem(main->contentItem(), QStringLiteral("historyRow_%1").arg(meeting))));
        // As Delete in the row's menu and the Delete key do.
        QVERIFY(QMetaObject::invokeMethod(row->parentItem(), "deleteRequested"));
        QTRY_COMPARE(navigation->current(), QStringLiteral("meetings"));
        QVERIFY(controller.history()->entry(meeting));
        QVERIFY(controller.recording()->isRecording());
    }

    // Deleting a meeting's files is asked for each time: the box starts
    // unticked for the first meeting a page opens, the next one, and one a
    // link goes to from there. The first opens at the line it is asked for at.
    void deletingTheFilesIsAskedForEachTime_data()
    {
        QTest::addColumn<QString>("page");
        QTest::addColumn<QString>("link");
        QTest::addColumn<QString>("readerName");
        QTest::newRow("history") << QStringLiteral("history") << QStringLiteral("recording:%1") << QStringLiteral("entryReader");
        QTest::newRow("meetings") << QStringLiteral("meetings") << QStringLiteral("meeting:%1") << QStringLiteral("meetingReader");
    }
    void deletingTheFilesIsAskedForEachTime()
    {
        QFETCH(QString, page);
        QFETCH(QString, link);
        QFETCH(QString, readerName);
        FakeCall call(false);
        HistoryStore &history = *call.controller.history();
        const auto meeting = [&](const QString &name) {
            QFile transcript(QDir(call.folder.path()).filePath(name));
            [&transcript] { QVERIFY(transcript.open(QIODevice::WriteOnly)); }();
            HistoryEntry entry;
            entry.kind = HistoryKind::Recording;
            entry.outcome = HistoryOutcome::Complete;
            entry.startedAt = QDateTime::currentDateTime();
            entry.transcriptPath = transcript.fileName();
            entry.kept = HistoryKeep::Text;
            const qint64 id = history.add(entry);
            for (int line = 0; line < 60; ++line) {
                history.appendLine(id, {line * 1000, QStringLiteral("me"), QStringLiteral("Line %1").arg(line), line * 1000, line * 1000 + 900});
            }
            history.finishRecording(id, QDateTime::currentDateTime(), 60000, {}, {});
            return id;
        };
        const qint64 first = meeting(QStringLiteral("first.md"));
        const qint64 second = meeting(QStringLiteral("second.md"));
        TrayIcon tray(&call.controller);
        QuickFrontEnd ui(&call.controller, &tray);
        ui.showMainWindow();
        QQuickWindow *main = openWindow("Main");
        QVERIFY(main);
        QVERIFY(QTest::qWaitForWindowExposed(main));
        auto *navigation = qmlEngine(main)->singletonInstance<QuickNavigation *>(QStringLiteral("Speecher.Backend"),
                                                                                 QStringLiteral("Navigation"));
        navigation->go(page);
        QQuickItem *reader = nullptr;
        const auto asksUnticked = [&](qint64 id) {
            QTRY_VERIFY((reader = findItem(main->contentItem(), readerName)));
            QTRY_COMPARE(reader->property("entryId").toLongLong(), id);
            reader->setProperty("askDelete", true);
            QQuickItem *box = nullptr;
            QTRY_VERIFY((box = findItem(reader, QStringLiteral("alsoDeleteFiles"))));
            QVERIFY(!box->property("checked").toBool());
        };
        const auto openAt = [&](qint64 id, double atMs) {
            QQuickItem *row = nullptr;
            QTRY_VERIFY((row = findItem(main->contentItem(), QStringLiteral("historyRow_%1").arg(id))));
            QVERIFY(QMetaObject::invokeMethod(row->parentItem(), "readRequested", Q_ARG(double, atMs)));
        };
        openAt(first, 50000);
        asksUnticked(first);
        QTRY_VERIFY(findItem(reader, QStringLiteral("transcriptLines"))->property("contentY").toReal() > 0);
        QMetaObject::invokeMethod(reader, "closed");
        openAt(second, -1);
        asksUnticked(second);
        navigation->goToRow(page, link.arg(first));
        asksUnticked(first);
        history.remove(first);
        history.remove(second);
    }

    // While a call is recorded, everyone who has spoken has a lane under their
    // name, the one talking now in stronger ink, the microphone first.
    void everyoneOnTheCallHasALane()
    {
        FakeCall call(false);
        ApplicationController &controller = call.controller;
        TrayIcon tray(&controller);
        QuickFrontEnd ui(&controller, &tray);
        ui.showMainWindow();
        QQuickWindow *main = openWindow("Main");
        QVERIFY(main);
        QVERIFY(QTest::qWaitForWindowExposed(main));
        qmlEngine(main)->singletonInstance<QuickNavigation *>(QStringLiteral("Speecher.Backend"), QStringLiteral("Navigation"))
            ->go(QStringLiteral("meetings"));
        std::optional<QString> outcome;
        controller.recording()->start({}, [&outcome](const QString &error) { outcome = error; });
        QTRY_VERIFY(outcome.has_value());
        QCOMPARE(*outcome, QString());

        QQuickItem *lanes = nullptr;
        QTRY_VERIFY((lanes = findItem(main->contentItem(), QStringLiteral("speakerLanes"))));
        const auto names = [lanes] {
            QStringList found;
            for (QQuickItem *lane : lanes->childItems()) {
                if (QQuickItem *name = findItem(lane, QStringLiteral("laneName"))) {
                    found << name->property("text").toString() + (name->property("strong").toBool() ? QStringLiteral(" talks") : QString());
                }
            }
            return found;
        };
        QTRY_COMPARE(names(), QStringList({QStringLiteral("Me"), QStringLiteral("Them")}));
        QVERIFY(call.tracker && call.audio);
        call.audio->pushAudio(QByteArray(2000 * 32, '\0'));
        call.tracker->settle({{0, 1000, 1}, {1000, 2000, 2, true}});
        QTRY_COMPARE(names(), QStringList({QStringLiteral("Me"), QStringLiteral("Speaker 1"), QStringLiteral("Speaker 2 talks")}));

        // A press on a name asks who it is, and a name already here makes the
        // two one.
        const auto name = [&](const QString &speaker, const QString &given) {
            QQuickItem *asked = nullptr;
            for (QQuickItem *lane : lanes->childItems()) {
                QQuickItem *label = findItem(lane, QStringLiteral("laneName"));
                asked = label && label->property("speaker") == speaker ? label : asked;
            }
            QVERIFY2(asked, qPrintable(speaker));
            QMetaObject::invokeMethod(asked, "activated");
            QObject *popover = lanes->findChild<QObject *>(QStringLiteral("speakerPopover"));
            QVERIFY(popover);
            QTRY_VERIFY(popover->property("opened").toBool());
            QQuickItem *content = popover->property("contentItem").value<QQuickItem *>();
            findItem(content, QStringLiteral("speakerField"))->setProperty("text", given);
            QMetaObject::invokeMethod(findItem(content, QStringLiteral("speakerSave")), "clicked");
            QTRY_VERIFY(!popover->property("visible").toBool());
        };
        name(QStringLiteral("Speaker 1"), QStringLiteral(" Priya: "));
        QTRY_COMPARE(names(), QStringList({QStringLiteral("Me"), QStringLiteral("Priya"), QStringLiteral("Speaker 2 talks")}));
        name(QStringLiteral("Speaker 2"), QStringLiteral("Priya"));
        QTRY_COMPARE(names(), QStringList({QStringLiteral("Me"), QStringLiteral("Priya talks")}));
        QMetaObject::invokeMethod(findItem(main->contentItem(), QStringLiteral("pauseRecording")), "clicked");
        QVERIFY(controller.recording()->isPaused());
        controller.recording()->stop();
        QTRY_VERIFY(!controller.recording()->isRecording());
        QVERIFY(!controller.recording()->isPaused());
    }

    // A wheel over the transcript being written scrolls it, not the page, and
    // back at its end it follows new lines again.
    void theWheelScrollsTheTranscriptUnderIt()
    {
        FakeCall call(false);
        TrayIcon tray(&call.controller);
        QuickFrontEnd ui(&call.controller, &tray);
        ui.showMainWindow();
        QQuickWindow *main = openWindow("Main");
        QVERIFY(main);
        QVERIFY(QTest::qWaitForWindowExposed(main));
        qmlEngine(main)->singletonInstance<QuickNavigation *>(QStringLiteral("Speecher.Backend"), QStringLiteral("Navigation"))
            ->go(QStringLiteral("meetings"));
        std::optional<QString> outcome;
        call.controller.recording()->start({}, [&outcome](const QString &error) { outcome = error; });
        QTRY_COMPARE(outcome, std::optional(QString()));
        for (int line = 0; line < 30; ++line) {
            emit call.controller.recording()->lineWritten({line * 1000, QStringLiteral("me"), QStringLiteral("Words."), -1, -1});
        }
        QQuickItem *lines = nullptr;
        QTRY_VERIFY((lines = findItem(main->contentItem(), QStringLiteral("transcriptLines"))));
        QTRY_VERIFY(lines->property("atYEnd").toBool() && lines->property("contentHeight").toReal() > lines->height() + 100);
        // The newest line is in view without scrolling the page.
        QTRY_VERIFY(lines->height() >= 160 && lines->mapToScene({0, lines->height()}).y() <= main->height());
        QQuickItem *page = lines->parentItem();
        while (page && !page->inherits("QQuickFlickable")) {
            page = page->parentItem();
        }
        QVERIFY(page);
        // It has slid open, and lies still.
        QTRY_VERIFY(page->property("contentHeight").toReal() > lines->mapToScene({0, lines->height()}).y());
        const auto place = [lines] { return QRectF(lines->mapToScene({0, 0}), lines->size()); };
        QTRY_VERIFY([&] {
            const QRectF before = place();
            QTest::qWait(100);
            return place() == before;
        }());
        const auto wheel = [&](int notches) {
            QTest::wheelEvent(main, lines->mapToScene({lines->width() / 2, 40}), {0, 120 * notches});
        };
        const qreal pageAt = page->property("contentY").toReal();
        const qreal end = lines->property("contentY").toReal();
        wheel(1);
        QTRY_VERIFY(lines->property("contentY").toReal() < end - 50);
        QCOMPARE(page->property("contentY").toReal(), pageAt);
        QObject *reader = lines->parentItem();
        QTRY_VERIFY(!reader->property("following").toBool());
        wheel(-3);
        QTRY_VERIFY(reader->property("following").toBool());
        // Whoever watched it sees what became of it once it ends.
        QQuickItem *meetings = findItem(main->contentItem(), QStringLiteral("meetingsPage"));
        QCOMPARE(meetings->property("readingId").toLongLong(), 0);
        call.controller.recording()->stop();
        QTRY_VERIFY(!call.controller.recording()->isRecording());
        QTRY_COMPARE(meetings->property("readingId").toLongLong(), call.controller.recordingHistoryId());
    }

    // A second pass the person had go on this computer stays here when it is
    // tried again: its audio went to no service on purpose.
    void tryingAgainStaysOnThisComputer()
    {
        ApplicationController controller(true);
        controller.settings()->edit([](AppSettings &draft) {
            draft.recording.second = ServiceChoice{QStringLiteral("codex")};
            return true;
        });
        HistoryStore &history = *controller.history();
        HistoryEntry meeting;
        meeting.kind = HistoryKind::Recording;
        meeting.kept = HistoryKeep::Text;
        meeting.startedAt = QDateTime::currentDateTime();
        const qint64 id = history.add(meeting);
        history.appendLine(id, {5000, QStringLiteral("me"), QStringLiteral("Hello."), 1000, 4600});
        QVERIFY(history.finishRecording(id, QDateTime::currentDateTime(), 5000, {}, {}));
        QVERIFY(history.setSecondPass(id, {.state = HistorySecondPass::State::Failed, .problem = QStringLiteral("It broke."), .onThisComputer = true}));
        TrayIcon tray(&controller);
        QuickFrontEnd ui(&controller, &tray);
        ui.showMainWindow();
        QQuickWindow *main = openWindow("Main");
        QVERIFY(main);
        qmlEngine(main)->singletonInstance<QuickNavigation *>(QStringLiteral("Speecher.Backend"), QStringLiteral("Navigation"))
            ->goToRow(QStringLiteral("meetings"), QStringLiteral("meeting:%1").arg(id));
        QQuickItem *again = nullptr;
        QTRY_VERIFY((again = findItem(main->contentItem(), QStringLiteral("tryAgain"))));
        QMetaObject::invokeMethod(again, "clicked");
        QCOMPARE(history.entry(id)->secondPass.state, HistorySecondPass::State::Waiting);
        QVERIFY(history.entry(id)->secondPass.onThisComputer);
    }

    // A meeting in a room is kept as one from its start, as Speecher may close
    // during it, and gives a line to someone as a line can hold their name.
    void aMeetingInARoomIsKeptAsOne()
    {
        FakeCall call(false);
        TrayIcon tray(&call.controller);
        QuickFrontEnd ui(&call.controller, &tray);
        ui.showMainWindow();
        QQuickWindow *main = openWindow("Main");
        QVERIFY(main);
        std::optional<QString> outcome;
        call.controller.recording()->start({.room = true}, [&outcome](const QString &error) { outcome = error; });
        QTRY_COMPARE(outcome, std::optional(QString()));
        const qint64 id = call.controller.recordingHistoryId();
        HistoryStore &history = *call.controller.history();
        QVERIFY(history.entry(id)->room);
        emit call.controller.recording()->lineWritten({1000, QStringLiteral("Someone"), QStringLiteral("Yes."), 500, 900});
        call.controller.recording()->stop();
        QTRY_VERIFY(!call.controller.recording()->isRecording());
        QVERIFY(history.entry(id)->room);
        auto *names = qmlEngine(main)->singletonInstance<QuickHistory *>(QStringLiteral("Speecher.Backend"), QStringLiteral("History"));
        QVERIFY(names->giveLine(id, {{QStringLiteral("atMs"), 1000}, {QStringLiteral("speaker"), QStringLiteral("Someone")},
                                     {QStringLiteral("text"), QStringLiteral("Yes.")}}, QStringLiteral(" Ada: PM ")));
        QCOMPARE(history.lines(id).last().speaker, QStringLiteral("Ada PM"));
        // A name of nothing changes nothing.
        QVERIFY(names->giveLine(id, {{QStringLiteral("atMs"), 1000}, {QStringLiteral("speaker"), QStringLiteral("Ada PM")},
                                     {QStringLiteral("text"), QStringLiteral("Yes.")}}, QStringLiteral(":")));
        QCOMPARE(history.lines(id).last().speaker, QStringLiteral("Ada PM"));
        history.remove(id);
    }

    // A finished meeting has everyone's lane, and a line can go to someone
    // else or a speaker take a name said in it.
    void aFinishedMeetingShowsWhoSpokeWhen()
    {
        ApplicationController controller(true);
        HistoryStore &history = *controller.history();
        HistoryEntry meeting;
        meeting.kind = HistoryKind::Recording;
        meeting.kept = HistoryKeep::Text;
        meeting.startedAt = QDateTime::currentDateTime();
        meeting.title = QStringLiteral("Checkout redesign");
        const qint64 id = history.add(meeting);
        history.appendLine(id, {5000, QStringLiteral("Speaker 1"), QStringLiteral("The first thing is the checkout."), 1000, 4600});
        history.appendLine(id, {9000, QStringLiteral("me"), QStringLiteral("Thanks for that, Tomas."), 5000, 8600});
        history.appendLine(id, {30000, QStringLiteral("Speaker 1"), QStringLiteral("It drops people on phones."), 12000, 29000});
        history.appendLine(id, {42000, QStringLiteral("Speaker 2"), QStringLiteral("Yes, half of them."), 31000, 41000});
        QVERIFY(history.finishRecording(id, QDateTime::currentDateTime(), 45000, {}, {}));

        TrayIcon tray(&controller);
        QuickFrontEnd ui(&controller, &tray);
        ui.showMainWindow();
        QQuickWindow *main = openWindow("Main");
        QVERIFY(main);
        QVERIFY(QTest::qWaitForWindowExposed(main));
        qmlEngine(main)->singletonInstance<QuickNavigation *>(QStringLiteral("Speecher.Backend"), QStringLiteral("Navigation"))
            ->goToRow(QStringLiteral("meetings"), QStringLiteral("meeting:%1").arg(id));
        QQuickItem *reader = nullptr;
        QTRY_VERIFY((reader = findItem(main->contentItem(), QStringLiteral("meetingReader"))));
        QQuickItem *lanes = findItem(reader, QStringLiteral("meetingLanes"));
        QTRY_VERIFY(lanes->property("open").toBool());
        // Who the items named label are of, in order, and the one of speaker.
        const auto named = [](QQuickItem *root, const char *label) {
            QList<QQuickItem *> found;
            const auto walk = [&](auto &&self, QQuickItem *item) -> void {
                if (item->objectName() == QLatin1String(label)) {
                    found << item;
                }
                for (QQuickItem *child : item->childItems()) {
                    self(self, child);
                }
            };
            walk(walk, root);
            return found;
        };
        const auto speakers = [&] {
            QStringList found;
            for (const QQuickItem *lane : named(lanes, "laneName")) {
                found << lane->property("speaker").toString();
            }
            return found;
        };
        QTRY_COMPARE(speakers(), QStringList({QStringLiteral("me"), QStringLiteral("Speaker 1"), QStringLiteral("Speaker 2")}));

        // The popover asked at a line, and the choice picked in it.
        const auto pick = [&](QQuickItem *asked, const char *choice, const QString &name) {
            QMetaObject::invokeMethod(asked, asked->objectName() == QStringLiteral("nameSpeaker") ? "clicked" : "activated");
            QObject *popover = nullptr;
            for (QObject *one : reader->findChildren<QObject *>(QStringLiteral("speakerPopover"))) {
                popover = one->property("opened").toBool() || one->property("visible").toBool() ? one : popover;
            }
            QVERIFY(popover);
            QTRY_VERIFY(popover->property("opened").toBool());
            QQuickItem *names = findItem(popover->property("contentItem").value<QQuickItem *>(), QString::fromLatin1(choice));
            QVERIFY(names && names->isVisible());
            QMetaObject::invokeMethod(names, "picked", Q_ARG(QString, name));
            QTRY_VERIFY(!popover->property("visible").toBool());
        };
        const auto said = [&] {
            QStringList found;
            for (const HistoryLine &line : history.lines(id)) {
                found << line.speaker;
            }
            return found;
        };
        const QString me = QStringLiteral("me");
        const QString tomas = QStringLiteral("Tomas");
        const QString second = QStringLiteral("Speaker 2");
        // A button for everyone without a name.
        const auto asks = [&] {
            QStringList found;
            for (const QQuickItem *ask : named(lanes, "nameSpeaker")) {
                found << ask->property("text").toString();
            }
            return found;
        };
        QTRY_COMPARE(asks(), QStringList({QStringLiteral("Name Speaker 1"), QStringLiteral("Name Speaker 2")}));
        pick(named(lanes, "nameSpeaker").first(), "namesSaid", tomas);
        QTRY_COMPARE(asks(), QStringList{QStringLiteral("Name Speaker 2")});
        QTRY_COMPARE(speakers(), QStringList({me, tomas, second}));
        QCOMPARE(said(), QStringList({tomas, me, tomas, second}));
        pick(named(reader, "lineSpeaker").at(2), "lineSaidBy", second);
        QCOMPARE(said(), QStringList({tomas, me, second, second}));
    }

    // Someone who sounds like a person Speecher knows is a question, in the
    // lanes and at their name, until it is answered; whoever is known is listed
    // in the settings, to be forgotten.
    void someoneWhoSoundsKnownIsAskedAbout()
    {
        FakeCall call(true);
        ApplicationController &controller = call.controller;
        controller.providerRegistry()->registerVoicePrinter([](QObject *parent) { return new test::FakeVoicePrinter(parent); });
        const QTemporaryDir folder;
        HistoryStore &history = *controller.history();
        HistoryEntry earlier;
        earlier.kind = HistoryKind::Recording;
        earlier.kept = HistoryKeep::Text;
        earlier.startedAt = QDateTime::currentDateTime();
        earlier.title = QStringLiteral("Weekly sync");
        const qint64 before = history.add(earlier);
        history.appendLine(before, {7000, QStringLiteral("Speaker 1"), QStringLiteral("Hello."), 0, 6500});
        test::writeCall(folder.filePath(QStringLiteral("call.wav")), 7000, {{1, 0, 7000, 2800}});
        QVERIFY(history.finishRecording(before, QDateTime::currentDateTime(), 7000, {}, folder.filePath(QStringLiteral("call.wav"))));

        TrayIcon tray(&controller);
        QuickFrontEnd ui(&controller, &tray);
        ui.showMainWindow();
        QQuickWindow *main = openWindow("Main");
        QVERIFY(main);
        QVERIFY(QTest::qWaitForWindowExposed(main));
        qmlEngine(main)->singletonInstance<QuickNavigation *>(QStringLiteral("Speecher.Backend"), QStringLiteral("Navigation"))
            ->go(QStringLiteral("meetings"));
        auto *names = qmlEngine(main)->singletonInstance<QuickHistory *>(QStringLiteral("Speecher.Backend"), QStringLiteral("History"));
        auto *voices = qmlEngine(main)->singletonInstance<QuickVoices *>(QStringLiteral("Speecher.Backend"), QStringLiteral("Voices"));
        QVERIFY(names->renameSpeaker(before, QStringLiteral("Speaker 1"), QStringLiteral("Tomas"), true));
        QTRY_VERIFY(voices->people().value(0).toMap().value(QStringLiteral("learned")).toBool());

        // 82 degrees, 54 from Tomas.
        std::optional<QString> outcome;
        controller.recording()->start({}, [&outcome](const QString &error) { outcome = error; });
        QTRY_COMPARE(outcome, std::optional(QString()));
        QTRY_VERIFY(call.tracker && call.audio);
        for (int chunk = 0; chunk < 55; ++chunk) {
            call.audio->pushAudio(QByteArray(3200, '\x20'));
        }
        call.tracker->settle({{0, 5500, 1, true}});
        call.audio->pushAudio(QByteArray(32000, '\0'));
        call.tracker->settle({{0, 5500, 1}});
        QQuickItem *lanes = nullptr;
        QTRY_VERIFY((lanes = findItem(main->contentItem(), QStringLiteral("speakerLanes"))));
        const auto asked = [lanes]() -> QQuickItem * {
            for (QQuickItem *lane : lanes->childItems()) {
                QQuickItem *name = findItem(lane, QStringLiteral("laneName"));
                if (name && name->property("speaker") == QStringLiteral("Speaker 1")) {
                    return name;
                }
            }
            return nullptr;
        };
        QTRY_VERIFY(asked() && asked()->property("text") == QStringLiteral("Tomas?"));

        QMetaObject::invokeMethod(asked(), "activated");
        QObject *popover = lanes->findChild<QObject *>(QStringLiteral("speakerPopover"));
        QTRY_VERIFY(popover->property("opened").toBool());
        QQuickItem *content = popover->property("contentItem").value<QQuickItem *>();
        QQuickItem *yes = findItem(content, QStringLiteral("guessYes"));
        QVERIFY(yes->isVisible());
        QMetaObject::invokeMethod(findItem(content, QStringLiteral("guessNo")), "clicked");
        QVERIFY(!yes->isVisible());
        QCOMPARE(asked()->property("text"), QStringLiteral("Speaker 1"));
        findItem(content, QStringLiteral("speakerField"))->setProperty("text", QStringLiteral("Dana"));
        QVERIFY(findItem(content, QStringLiteral("rememberVoice"))->property("checked").toBool());
        QMetaObject::invokeMethod(findItem(content, QStringLiteral("speakerSave")), "clicked");
        QTRY_VERIFY(!popover->property("visible").toBool());
        QCOMPARE(voices->people().size(), 2);
        controller.recording()->stop();
        QTRY_VERIFY(!controller.recording()->isRecording());

        // Whoever it named by itself is no question, but their name still asks.
        const qint64 later = history.add(earlier);
        history.appendLine(later, {7000, QStringLiteral("Speaker 1"), QStringLiteral("Hello again."), 0, 6500});
        test::writeCall(folder.filePath(QStringLiteral("later.wav")), 7000, {{1, 0, 7000, 2800}});
        QVERIFY(history.finishRecording(later, QDateTime::currentDateTime(), 7000, {}, folder.filePath(QStringLiteral("later.wav"))));
        controller.voices()->listen(later, &controller, [] {});
        QTRY_COMPARE(history.lines(later).first().speaker, QStringLiteral("Tomas"));
        qmlEngine(main)->singletonInstance<QuickNavigation *>(QStringLiteral("Speecher.Backend"), QStringLiteral("Navigation"))
            ->goToRow(QStringLiteral("meetings"), QStringLiteral("meeting:%1").arg(later));
        QQuickItem *finished = findItem(main->contentItem(), QStringLiteral("meetingLanes"));
        QQuickItem *named = nullptr;
        QTRY_VERIFY((named = findItem(finished, QStringLiteral("laneName"))) && named->property("text") == QStringLiteral("Tomas"));
        QVERIFY(!findItem(finished, QStringLiteral("nameSpeaker")));
        QMetaObject::invokeMethod(named, "activated");
        popover = finished->findChild<QObject *>(QStringLiteral("speakerPopover"));
        QTRY_VERIFY(popover->property("opened").toBool());
        QMetaObject::invokeMethod(findItem(popover->property("contentItem").value<QQuickItem *>(), QStringLiteral("guessYes")), "clicked");
        QTRY_VERIFY(!popover->property("visible").toBool());
        QVERIFY(controller.voices()->memory().people.value(QStringLiteral("Tomas")).last().learned);

        QMetaObject::invokeMethod(findItem(main->contentItem(), QStringLiteral("meetingSettings")), "clicked");
        QQuickItem *tomas = nullptr;
        QTRY_VERIFY((tomas = findItem(main->contentItem(), QStringLiteral("voiceOf_Tomas"))) && tomas->isVisible());
        QCOMPARE(tomas->property("help"), QStringLiteral("Last heard in Weekly sync, today"));
        QMetaObject::invokeMethod(findItem(tomas, QStringLiteral("forgetVoice")), "clicked");
        QCOMPARE(voices->people().size(), 1);
        voices->forget(QStringLiteral("Dana"));
        history.remove(before);
        history.remove(later);
    }

    // Speecher closed during a meeting: the page asks, and going on writes into
    // the same file, later on the clock, with new numbers for who speaks now.
    // The next meeting ends one nobody answered for.
    void aMeetingSpeecherClosedDuringGoesOn()
    {
        FakeCall call(true);
        ApplicationController &controller = call.controller;
        QFile transcript(call.folder.filePath(QStringLiteral("sync.md")));
        QVERIFY(transcript.open(QIODevice::WriteOnly));
        const QByteArray before = "[00:01:10] Speaker 3: Before it closed.\n";
        transcript.write(before);
        transcript.close();
        HistoryStore &history = *controller.history();
        HistoryEntry closed;
        closed.kind = HistoryKind::Recording;
        closed.kept = HistoryKeep::Text;
        closed.startedAt = QDateTime::currentDateTime().addSecs(-75);
        closed.title = QStringLiteral("Checkout redesign");
        closed.transcriptPath = transcript.fileName();
        const qint64 id = history.add(closed);
        history.appendLine(id, {70000, QStringLiteral("Speaker 3"), QStringLiteral("Before it closed.")});
        history.setSecondPass(id, {.state = HistorySecondPass::State::Waiting});
        history.finishUnfinishedRecordings();
        const auto passOf = [&history](qint64 entry) { return history.entry(entry)->secondPass.state; };
        QCOMPARE(passOf(id), HistorySecondPass::State::Interrupted);
        const auto kept = history.count({});

        TrayIcon tray(&controller);
        QuickFrontEnd ui(&controller, &tray);
        ui.showMainWindow();
        QQuickWindow *main = openWindow("Main");
        QVERIFY(main);
        QVERIFY(QTest::qWaitForWindowExposed(main));
        qmlEngine(main)->singletonInstance<QuickNavigation *>(QStringLiteral("Speecher.Backend"), QStringLiteral("Navigation"))
            ->go(QStringLiteral("meetings"));
        QQuickItem *card = nullptr;
        QTRY_VERIFY((card = findItem(main->contentItem(), QStringLiteral("interruptedMeeting"))));
        QTRY_VERIFY(card->property("open").toBool());
        QMetaObject::invokeMethod(findItem(card, QStringLiteral("goOnMeeting")), "clicked");
        QTRY_VERIFY(call.platform->microphoneAnswer);
        call.platform->microphoneAnswer(true);
        QTRY_COMPARE(controller.recording()->phase(), RecordingSession::Phase::Recording);
        QVERIFY(!card->property("open").toBool());
        QCOMPARE(controller.recordingHistoryId(), id);
        QCOMPARE(controller.recording()->status().path, transcript.fileName());
        QCOMPARE(controller.recording()->status().title, QStringLiteral("Checkout redesign"));
        QVERIFY(controller.recording()->status().durationMs >= 70000);

        QTRY_VERIFY(call.tracker && call.audio);
        call.say(QStringLiteral("And after."));
        call.tracker->settle({{0, 1000, 1}});
        QTRY_COMPARE(history.lines(id).size(), 2);
        QCOMPARE(history.lines(id).last().speaker, QStringLiteral("Speaker 4"));
        QVERIFY(history.lines(id).last().startMs >= 70000);
        controller.recording()->stop();
        QTRY_VERIFY(!controller.recording()->isRecording());
        QVERIFY(transcript.open(QIODevice::ReadOnly));
        const QByteArray after = transcript.readAll();
        QVERIFY2(after.startsWith(before) && after.count('\n') == 2 && after.endsWith("Speaker 4: And after.\n"), after.constData());
        QCOMPARE(history.count({}), kept);

        history.setSecondPass(id, {.state = HistorySecondPass::State::Interrupted});
        QTRY_VERIFY(card->property("open").toBool());
        std::optional<QString> outcome;
        controller.recording()->start({.path = call.folder.filePath(QStringLiteral("next.md"))},
                                      [&outcome](const QString &error) { outcome = error; });
        QTRY_COMPARE(outcome, std::optional(QString()));
        QCOMPARE(passOf(id), HistorySecondPass::State::Waiting);
    }

    // One started for the microphone alone (meetings start --mic-only) hears
    // no more than that when it goes on.
    void aMeetingOfTheMicrophoneGoesOnWithoutTheCall()
    {
        FakeCall call(true);
        ApplicationController &controller = call.controller;
        const auto start = [&](const RecordingRequest &request) {
            std::optional<QString> outcome;
            controller.recording()->start(request, [&outcome](const QString &error) { outcome = error; });
            QTRY_COMPARE(outcome, std::optional(QString()));
        };
        start({.path = call.folder.filePath(QStringLiteral("mine.md")), .microphoneOnly = true});
        QVERIFY(!call.audio);
        const qint64 id = controller.recordingHistoryId();
        controller.recording()->stop();
        QTRY_VERIFY(!controller.recording()->isRecording());
        controller.history()->setSecondPass(id, {.state = HistorySecondPass::State::Interrupted});
        const std::optional<RecordingRequest> request = goOnRequest(*controller.history(), id);
        QVERIFY(request);
        start(*request);
        QCOMPARE(controller.recordingHistoryId(), id);
        QVERIFY(!call.audio);
    }

    // Audio the person no longer keeps goes, even where they turned it off
    // before the meeting went on.
    void aMeetingsAudioGoesWhereItGoesOnWithoutAny()
    {
        FakeCall call(true);
        ApplicationController &controller = call.controller;
        HistoryStore &history = *controller.history();
        const auto start = [&](const RecordingRequest &request) {
            std::optional<QString> outcome;
            controller.recording()->start(request, [&outcome](const QString &error) { outcome = error; });
            QTRY_COMPARE(outcome, std::optional(QString()));
        };
        const auto stop = [&] {
            controller.recording()->stop();
            QTRY_VERIFY(!controller.recording()->isRecording());
        };
        start({.path = call.folder.filePath(QStringLiteral("sync.md"))});
        const qint64 id = controller.recordingHistoryId();
        call.say(QStringLiteral("Before it closed."));
        stop();
        const QString audio = history.audioFile(*history.entry(id));
        QVERIFY(QFile::exists(audio));
        history.setSecondPass(id, {.state = HistorySecondPass::State::Interrupted});
        controller.settings()->edit([](AppSettings &draft) {
            draft.recording.keepAudio = false;
            draft.recording.secondPass = false;
            return true;
        });
        start(*goOnRequest(history, id));
        stop();
        QTRY_COMPARE(history.entry(id)->secondPass.state, HistorySecondPass::State::None);
        QCOMPARE(history.entry(id)->audioPath, QString());
        QVERIFY(!QFile::exists(audio));
    }

    // The pill says who talks and the end of what was last written, opens to the
    // last three lines with the file's path and Pause, and once the meeting
    // stops leads to it.
    void thePillSaysWhoTalks()
    {
        FakeCall call(false);
        ApplicationController &controller = call.controller;
        controller.settings()->edit([](AppSettings &draft) { draft.recording.secondPass = false; return true; });
        TrayIcon tray(&controller);
        QuickFrontEnd ui(&controller, &tray);
        std::optional<QString> outcome;
        controller.recording()->start({.title = QStringLiteral("Checkout redesign")}, [&outcome](const QString &error) { outcome = error; });
        QTRY_COMPARE(outcome, std::optional(QString()));
        QQuickWindow *window = openWindow("PopupWindow");
        QVERIFY(window);
        QVERIFY(QTest::qWaitForWindowExposed(window));
        QQuickItem *pill = findItem(window->contentItem(), QStringLiteral("recordingPill"));
        const auto part = [pill](const char *name) { return findItem(pill, QString::fromLatin1(name)); };
        const auto text = [&part](const char *name) { return part(name)->property("text").toString(); };
        QTRY_COMPARE(text("pillSpeaker"), QStringLiteral("Listening…"));

        call.say(QStringLiteral("The first thing is the checkout."));
        call.tracker->settle({{0, 1000, 1, true}});
        QTRY_COMPARE(text("pillWords"), QStringLiteral("The first thing is the checkout."));
        QCOMPARE(text("pillSpeaker"), QStringLiteral("Speaker 1"));
        QVERIFY(part("pillWords")->isVisible());
        // Somebody else talks now, and nothing of theirs is written yet.
        call.tracker->settle({{0, 1000, 1}, {2900, 3000, 2, true}});
        QTRY_COMPARE(text("pillSpeaker"), QStringLiteral("Speaker 2"));
        QVERIFY(!part("pillWords")->isVisible());

        const qreal closed = pill->height();
        QMetaObject::invokeMethod(part("pillExpand"), "clicked");
        QTRY_VERIFY(pill->height() > closed + 40);
        QCOMPARE(text("pillLine"), QStringLiteral("The first thing is the checkout."));
        // Hidden, and back when its setting is turned on again.
        QMetaObject::invokeMethod(part("pillHide"), "clicked");
        QTRY_VERIFY(!window->isVisible());
        for (const bool on : {false, true}) {
            controller.settings()->edit([on](AppSettings &draft) { draft.recording.showPill = on; return true; });
        }
        QTRY_VERIFY(window->isVisible() && pill->property("shown").toBool());
        QMetaObject::invokeMethod(part("pillPause"), "clicked");
        QVERIFY(controller.recording()->isPaused());
        QMetaObject::invokeMethod(part("pillStop"), "clicked");
        QTRY_COMPARE(text("recordingPillText"), QStringLiteral("Saved"));
        QTRY_COMPARE(pill->height(), closed);
        // It stays up while there is time to press them.
        test::letSettle();
        QVERIFY(pill->property("shown").toBool());
        QMetaObject::invokeMethod(part("pillCopyPath"), "copied");
        QVERIFY(QGuiApplication::clipboard()->text().contains(QStringLiteral("checkout-redesign")));
    }

    // The recording's pill and a dictation's are one box, which stays as one
    // takes over from the other.
    void theBoxStaysFromACallToADictation()
    {
        FakeCall call(false);
        ApplicationController &controller = call.controller;
        TrayIcon tray(&controller);
        QuickFrontEnd ui(&controller, &tray);
        controller.recording()->start({.title = QStringLiteral("Checkout redesign")}, [](const QString &) {});
        QQuickWindow *window = nullptr;
        QTRY_VERIFY((window = openWindow("PopupWindow")));
        QQuickItem *box = findItem(window->contentItem(), QStringLiteral("capsule"));
        QTRY_COMPARE(box->opacity(), 1.0);
        qreal faintest = 1;
        connect(window, &QQuickWindow::afterAnimating, this, [&] { faintest = std::min(faintest, box->opacity()); });
        for (const DictationState state : {DictationState::Starting, DictationState::Listening, DictationState::Idle}) {
            emit controller.session()->stateChanged(state);
            test::letSettle();
        }
        QCOMPARE(faintest, 1.0);
    }

    // On Models, Use for… gives a speech model one job and leaves the others
    // as they are; the rows at the top and the line on Meetings say what runs
    // and whether a call's audio leaves this computer.
    void aModelIsUsedForOneJobAtATime()
    {
        ApplicationController controller(true);
        TrayIcon tray(&controller);
        QuickFrontEnd ui(&controller, &tray);
        ui.showMainWindow();
        QQuickWindow *main = openWindow("Main");
        QVERIFY(main);
        QVERIFY(QTest::qWaitForWindowExposed(main));
        auto *navigation = qmlEngine(main)->singletonInstance<QuickNavigation *>(QStringLiteral("Speecher.Backend"),
                                                                                 QStringLiteral("Navigation"));
        navigation->goToRow(QStringLiteral("models"), QStringLiteral("recordingService"));
        QQuickItem *models = nullptr;
        QTRY_VERIFY((models = findItem(main->contentItem(), QStringLiteral("modelsPage"))));
        const auto inUse = [models](const char *row) {
            QQuickItem *item = findItem(models, QLatin1String(row));
            return item ? item->property("title").toString() : QString();
        };
        const auto useFor = [models](const char *model, const char *job) {
            QQuickItem *row = findItem(models, QStringLiteral("modelRow_model:speech/") + QLatin1String(model));
            QVERIFY2(row, model);
            QMetaObject::invokeMethod(row, "useFor", Q_ARG(QVariant, QString::fromLatin1(job)));
        };
        QTRY_COMPARE(inUse("meetingDuring"), QStringLiteral("Parakeet 0.6B"));
        QCOMPARE(inUse("meetingAfter"), QStringLiteral("Cohere Transcribe 2"));
        const QString dictation = inUse("speechOrderRow");

        // A model that can't run yet offers what it needs, never a job.
        const auto action = [models](const char *model) {
            QQuickItem *row = findItem(models, QStringLiteral("modelRow_model:speech/") + QLatin1String(model));
            return row ? findItem(row, QStringLiteral("modelAction"))->property("text").toString() : QString();
        };
        QCOMPARE(action("local/parakeet"), QStringLiteral("Download"));
        // Once the sign-in is checked, which a Mac's Keychain takes a moment for.
        QTRY_VERIFY2(action("claude").contains(QStringLiteral("ign in")) || action("claude").contains(QStringLiteral("sign-in")),
                     qPrintable(action("claude")));

        useFor("claude", "during");
        QTRY_COMPARE(controller.settings()->snapshot().recording.first->service, QStringLiteral("claude"));
        QCOMPARE(inUse("meetingAfter"), QStringLiteral("Cohere Transcribe 2"));
        QCOMPARE(inUse("speechOrderRow"), dictation);

        // Off keeps what was written during the call, and on brings it back.
        QQuickItem *second = findItem(models, QStringLiteral("secondPassSwitch"));
        QMetaObject::invokeMethod(second, "clicked");
        QTRY_VERIFY(!controller.settings()->snapshot().recording.secondPass);
        QTRY_COMPARE(inUse("meetingAfter"), QStringLiteral("Off"));
        QMetaObject::invokeMethod(second, "clicked");
        QTRY_COMPARE(inUse("meetingAfter"), QStringLiteral("Cohere Transcribe 2"));

        navigation->go(QStringLiteral("meetings"));
        QQuickItem *line = nullptr;
        QTRY_VERIFY((line = findItem(main->contentItem(), QStringLiteral("meetingModels"))));
        QTRY_VERIFY(line->property("plainText").toString().contains(QStringLiteral("Sends the call's audio to Claude.")));
        controller.settings()->edit([](AppSettings &draft) { draft.recording.first.reset(); return true; });
        QTRY_VERIFY(line->property("plainText").toString().contains(QStringLiteral("No audio leaves this computer.")));
    }
};

SPEECHER_TEST_SUITE(quick_meetings, QuickMeetingsTests)

#include "test_quick_meetings.moc"
