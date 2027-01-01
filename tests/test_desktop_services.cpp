// The KWin active-window probe, media pausing and notifications with buttons
// against a fake KWin, media player and notification service on the suite's
// private session bus.
#include "common/test_dbus_service.h"
#include "common/test_http.h"
#include "common/test_suites.h"

#include "platform/DesktopNotifier.h"
#include "platform/KWinActiveWindow.h"
#include "platform/MediaPauseController.h"
#include "providers/AntigravityAuth.h"

#include <QDBusArgument>
#include <QDBusConnection>
#include <QDBusMessage>
#include <QDBusObjectPath>
#include <QDBusPendingCallWatcher>
#include <QDBusVariant>
#include <QFile>
#include <QJSEngine>
#include <QRegularExpression>
#include <QScopeGuard>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QTest>
#include <QThread>
#include <QTimer>

#include <optional>

using namespace speecher;
using namespace speecher::test;

namespace {

// A Secret Service holding the Antigravity CLI's sign-in, as agy 1.6.0 files it.
class FakeKeyring final : public FakeDBusService {
public:
    explicit FakeKeyring(const QByteArray &login)
        : FakeDBusService(QStringLiteral("speecher-fake-keyring")), secret(login)
    {
        m_thread.start();
        moveToThread(&m_thread);
    }
    ~FakeKeyring() override
    {
        QDBusConnection::disconnectFromBus(m_bus.name());
        m_thread.quit();
        m_thread.wait();
    }

    bool handleMessage(const QDBusMessage &message, const QDBusConnection &) override
    {
        const QString item = QStringLiteral("/org/freedesktop/secrets/collection/login/1");
        const QString session = QStringLiteral("/org/freedesktop/secrets/session/1");
        const QString member = message.member();
        if (member == QStringLiteral("SearchItems")) {
            const auto wanted = qdbus_cast<QMap<QString, QString>>(message.arguments().first());
            const bool found = wanted == QMap<QString, QString>{{"service", "gemini"}, {"username", "antigravity"}};
            const QList<QDBusObjectPath> items = found ? QList{QDBusObjectPath(item)} : QList<QDBusObjectPath>{};
            return m_bus.send(message.createReply({QVariant::fromValue(items), QVariant::fromValue(QList<QDBusObjectPath>{})}));
        }
        if (member == QStringLiteral("OpenSession")) {
            return m_bus.send(message.createReply({QVariant::fromValue(QDBusVariant(QString())),
                                                   QVariant::fromValue(QDBusObjectPath(session))}));
        }
        if (member == QStringLiteral("GetSecret") && message.path() == item) {
            QDBusArgument answer;
            answer.beginStructure();
            answer << QDBusObjectPath(session) << QByteArray() << secret << QStringLiteral("text/plain; charset=utf8");
            answer.endStructure();
            return m_bus.send(message.createReply(QVariant::fromValue(answer)));
        }
        if (member == QStringLiteral("SetSecret") && message.path() == item) {
            const auto argument = message.arguments().first().value<QDBusArgument>();
            QDBusObjectPath path;
            QByteArray parameters;
            argument.beginStructure();
            argument >> path >> parameters >> secret;
            argument.endStructure();
            return m_bus.send(message.createReply());
        }
        return false;
    }

    QByteArray secret;

private:
    QThread m_thread;
};

// KWin's scripting interface with a fixed active window and controllable signals.
class FakeKWin final : public FakeDBusService {
public:
    FakeKWin()
        : FakeDBusService(QStringLiteral("speecher-fake-kwin"))
    {
        m_thread.start();
        moveToThread(&m_thread);
    }
    ~FakeKWin() override
    {
        QMetaObject::invokeMethod(this, [this] { m_guard.reset(); }, Qt::BlockingQueuedConnection);
        QDBusConnection::disconnectFromBus(m_bus.name());
        m_thread.quit();
        m_thread.wait();
    }

    // A script already loaded under `plugin`, as a probe that never got to
    // unload leaves it.
    void leaveLoaded(const QString &plugin) { m_loaded.insert(plugin, 0); }
    // How long after each run the script reports, as a busy KWin is slow to.
    void delayReports(int ms) { m_reportDelayMs = ms; }

    void changeWindow(const QString &source)
    {
        QMetaObject::invokeMethod(this, [this, source] {
            if (!m_guard) return;
            m_guard->evaluate(source);
            sendGuardReports();
        });
    }

    void replayGuardInvalidation()
    {
        QMetaObject::invokeMethod(this, [this] {
            if (m_lastInvalidation) m_bus.send(*m_lastInvalidation);
        });
    }

    bool handleMessage(const QDBusMessage &message, const QDBusConnection &) override
    {
        const QVariantList arguments = message.arguments();
        if (message.member() == QLatin1String("loadScript")) {
            // KWin turns down a plugin name it already has.
            const QString plugin = arguments.at(1).toString();
            if (m_loaded.contains(plugin)) {
                m_bus.send(message.createReply(-1));
                return true;
            }
            const int id = ++m_scriptId;
            m_loaded.insert(plugin, id);
            m_scripts.insert(id, arguments.at(0).toString());
            m_bus.send(message.createReply(id));
        } else if (message.member() == QLatin1String("unloadScript")) {
            const int id = m_loaded.take(arguments.at(0).toString());
            m_scripts.remove(id);
            if (id == m_guardId) {
                m_guard.reset();
                m_guardId = -1;
            }
            m_bus.send(message.createReply(true));
        } else if (message.member() == QLatin1String("run")) {
            m_bus.send(message.createReply());
            const int id = message.path().sliced(QStringLiteral("/Scripting/Script").size()).toInt();
            const QString path = m_scripts.value(id);
            if (path.endsWith(QStringLiteral("speecher-kwin-active-window.js"))) {
                ++m_runs;
                reportWindowTo(path);
            } else {
                runGuard(id, path);
            }
        }
        return true;
    }

private:
    void runGuard(int id, const QString &path)
    {
        QFile script(path);
        if (!script.open(QIODevice::ReadOnly)) return;
        m_guardId = id;
        m_guard = std::make_unique<QJSEngine>();
        m_guard->evaluate(QStringLiteral(R"JS(
            var reports = [];
            function callDBus() { reports.push(Array.prototype.slice.call(arguments)); }
            function signal() {
                var handler;
                return {
                    connect: function (slot) { handler = slot; },
                    emit: function (value) { if (handler) handler(value); }
                };
            }
            var target = {
                internalId: '{window-1}', pid: 4242,
                frameGeometry: {x: -24, y: 8, width: 900, height: 450},
                frameGeometryChanged: signal()
            };
            var workspace = {activeWindow: target, windowActivated: signal()};
        )JS"));
        m_guard->evaluate(QString::fromUtf8(script.readAll()));
        sendGuardReports();
    }

    void sendGuardReports()
    {
        const auto reports = m_guard->evaluate(QStringLiteral("reports.splice(0, reports.length)")).toVariant().toList();
        for (const auto &report : reports) {
            const auto args = report.toList();
            auto message = QDBusMessage::createMethodCall(args.at(0).toString(), args.at(1).toString(),
                                                          args.at(2).toString(), args.at(3).toString());
            message.setArguments(args.mid(4));
            if (message.member() == u"invalidateGuard") m_lastInvalidation = message;
            m_bus.send(message);
        }
    }

    // Reports a different window on each run, {window-1} first, and hands
    // back the probe number the script carries.
    void reportWindowTo(const QString &scriptPath)
    {
        QFile script(scriptPath);
        if (!script.open(QIODevice::ReadOnly)) {
            return;
        }
        const QRegularExpressionMatch target =
            QRegularExpression(QStringLiteral(
                "callDBus\\('([^']*)', '([^']*)', '([^']*)', 'reportWindow'[^)]*?(?:, '(\\d+)')?\\)"))
                .match(QString::fromUtf8(script.readAll()));
        QDBusMessage report = QDBusMessage::createMethodCall(
            target.captured(1), target.captured(2), target.captured(3), QStringLiteral("reportWindow"));
        report << QStringLiteral("konsole") << QStringLiteral("konsole") << QStringLiteral("Shell")
               << QStringLiteral("4242") << QStringLiteral("{window-%1}").arg(m_runs)
               << QStringLiteral("org.kde.konsole") << QStringLiteral("-24,8,900,450");
        if (target.hasCaptured(4)) {
            report << target.captured(4);
        }
        QTimer::singleShot(m_reportDelayMs, this, [this, report] { m_bus.send(report); });
    }

    QThread m_thread;
    QHash<QString, int> m_loaded;
    QHash<int, QString> m_scripts;
    int m_scriptId = 0;
    int m_guardId = -1;
    std::unique_ptr<QJSEngine> m_guard;
    std::optional<QDBusMessage> m_lastInvalidation;
    int m_runs = 0;
    int m_reportDelayMs = 0;
};

// An MPRIS media player that is playing until told to pause.
class FakePlayer final : public FakeDBusService {
public:
    FakePlayer()
        : FakeDBusService(QStringLiteral("speecher-fake-player"))
    {
    }

    bool handleMessage(const QDBusMessage &message, const QDBusConnection &) override
    {
        if (message.member() == QLatin1String("Get")) {
            const QString status = playing ? QStringLiteral("Playing") : QStringLiteral("Paused");
            m_bus.send(message.createReply(QVariant::fromValue(QDBusVariant(status))));
            return true;
        }
        if (message.member() == QLatin1String("Play") && refusedPlays > 0) {
            --refusedPlays;
            m_bus.send(message.createErrorReply(QDBusError::Failed, QStringLiteral("Not now")));
            return true;
        }
        if (message.member() == QLatin1String("Pause")) {
            playing = false;
        } else if (message.member() == QLatin1String("Play")) {
            playing = true;
            if (holdsPlayAnswer) {
                heldPlayAnswer = message.createReply();
                return true;
            }
        }
        m_bus.send(message.createReply());
        return true;
    }

    // Answers the Play held back while holdsPlayAnswer was set.
    void answerHeldPlay()
    {
        m_bus.send(*heldPlayAnswer);
        heldPlayAnswer.reset();
        holdsPlayAnswer = false;
    }

    bool playing = true;
    int refusedPlays = 0;
    bool holdsPlayAnswer = false;
    std::optional<QDBusMessage> heldPlayAnswer;
};

// A desktop's notification service.
class FakeNotifications final : public FakeDBusService {
public:
    explicit FakeNotifications(const QStringList &capabilities)
        : FakeDBusService(QStringLiteral("speecher-fake-notifications"))
        , m_capabilities(capabilities)
    {
    }

    bool handleMessage(const QDBusMessage &message, const QDBusConnection &) override
    {
        if (message.member() == QLatin1String("GetCapabilities")) {
            m_bus.send(message.createReply(m_capabilities));
        } else if (message.member() == QLatin1String("Notify")) {
            shown.append(message.arguments());
            const QDBusMessage answer = message.createReply(uint(100 + shown.size()));
            holdsAnswer ? void(heldAnswer = answer) : void(m_bus.send(answer));
        } else if (message.member() == QLatin1String("CloseNotification")) {
            closed.append(message.arguments().first().toUInt());
            m_bus.send(message.createReply());
        }
        return true;
    }

    void answerHeldNotify() { m_bus.send(*heldAnswer); }

    void press(uint id, const QString &action)
    {
        QDBusMessage signal = QDBusMessage::createSignal(QStringLiteral("/org/freedesktop/Notifications"),
                                                         QStringLiteral("org.freedesktop.Notifications"),
                                                         QStringLiteral("ActionInvoked"));
        signal << id << action;
        m_bus.send(signal);
    }

    // Each Notify's arguments, the first numbered 101.
    QList<QVariantList> shown;
    QList<uint> closed;
    bool holdsAnswer = false;
    std::optional<QDBusMessage> heldAnswer;

private:
    QStringList m_capabilities;
};

const Notification callNotification{1, QStringLiteral("Zoom call started"), QStringLiteral("Record it?"),
                                    {{QStringLiteral("start"), QStringLiteral("Start")},
                                     {QStringLiteral("notNow"), QStringLiteral("Not now")}}};

// Waits until the test player has answered everything sent to it so far. The
// controller shares this connection, so it has those answers by then too.
bool playerAnsweredEarlierCalls()
{
    QDBusPendingCallWatcher answered(QDBusConnection::sessionBus().asyncCall(
        QDBusMessage::createMethodCall(QStringLiteral("org.mpris.MediaPlayer2.speecherTest"),
                                       QStringLiteral("/org/mpris/MediaPlayer2"),
                                       QStringLiteral("org.mpris.MediaPlayer2.Player"),
                                       QStringLiteral("Stop"))));
    QSignalSpy finished(&answered, &QDBusPendingCallWatcher::finished);
    return finished.wait(5000);
}

class DesktopServicesTests : public QObject {
    Q_OBJECT

private slots:
    void theAntigravityCliSignInRenewsInTheKeyring()
    {
        FakeKeyring keyring(R"({"token":{"access_token":"old","refresh_token":"r","expiry":"2026-12-17T21:39:46Z"},"auth_method":"consumer"})");
        QVERIFY(keyring.start(QStringLiteral("org.freedesktop.secrets"), QStringLiteral("/org/freedesktop/secrets")));
        FakeServer google;
        google.route("POST /token", httpResponse("200 OK", "application/json", R"({"access_token":"new","expires_in":3600})"));
        google.route("POST /v1internal:loadCodeAssist",
                     httpResponse("200 OK", "application/json", R"({"cloudaicompanionProject":"p"})"));
        const QByteArray force = qgetenv("AGY_CLI_FORCE_FILE_TOKEN_STORAGE");
        qunsetenv("AGY_CLI_FORCE_FILE_TOKEN_STORAGE");
        qputenv("SPEECHER_ANTIGRAVITY_TOKEN_URL", google.origin().toUtf8() + "/token");
        qputenv("SPEECHER_CLOUD_CODE_URL", google.origin().toUtf8());
        const auto restore = qScopeGuard([&force] {
            qputenv("AGY_CLI_FORCE_FILE_TOKEN_STORAGE", force);
            qunsetenv("SPEECHER_ANTIGRAVITY_TOKEN_URL");
            qunsetenv("SPEECHER_CLOUD_CODE_URL");
        });
        const AntigravityAuthResult result = AntigravityAuth::load({});
        QVERIFY2(!result.failure, qPrintable(result.failure ? result.failure->message : QString()));
        QCOMPARE(result.login.accessToken, QStringLiteral("new"));
        const QJsonObject saved = QJsonDocument::fromJson(keyring.secret).object();
        QCOMPARE(saved["token"]["access_token"].toString(), QStringLiteral("new"));
        QCOMPARE(saved["token"]["refresh_token"].toString(), QStringLiteral("r"));
        QCOMPARE(saved["auth_method"].toString(), QStringLiteral("consumer"));
    }

    void notificationsHaveButtons()
    {
        FakeNotifications desktop({QStringLiteral("body"), QStringLiteral("actions")});
        QVERIFY(desktop.start(QStringLiteral("org.freedesktop.Notifications"),
                              QStringLiteral("/org/freedesktop/Notifications")));
        DesktopNotifier notifier;
        QSignalSpy pressed(&notifier, &Notifier::pressed);
        notifier.show(callNotification);
        QTRY_COMPARE(desktop.shown.size(), 1);
        const QVariantList shown = desktop.shown.first();
        QCOMPARE(shown.at(3).toString(), QStringLiteral("Zoom call started"));
        QCOMPARE(shown.at(4).toString(), QStringLiteral("Record it?"));
        QCOMPARE(shown.at(5).toStringList(),
                 (QStringList{QStringLiteral("default"), QStringLiteral("Open Speecher"), QStringLiteral("start"),
                              QStringLiteral("Start"), QStringLiteral("notNow"), QStringLiteral("Not now")}));
        // Long enough to answer.
        QCOMPARE(shown.at(7).toInt(), 30000);

        // Another app's, Speecher's button, and Speecher's notification itself.
        desktop.press(7, QStringLiteral("start"));
        desktop.press(101, QStringLiteral("start"));
        desktop.press(101, QStringLiteral("default"));
        QTRY_COMPARE(pressed.size(), 2);
        QCOMPARE(pressed.at(0), (QVariantList{1, QStringLiteral("start")}));
        QCOMPARE(pressed.at(1), (QVariantList{1, QString()}));

        notifier.withdraw(1);
        QTRY_COMPARE(desktop.closed, QList<uint>{101});
        // Withdrawn before the desktop has even said which one it is.
        desktop.holdsAnswer = true;
        notifier.show(callNotification);
        QTRY_VERIFY(desktop.heldAnswer);
        notifier.withdraw(1);
        desktop.answerHeldNotify();
        QTRY_COMPARE(desktop.closed, (QList<uint>{101, 102}));
    }

    void aDesktopWithoutButtonsGetsAPlainNotification()
    {
        DesktopNotifier notifier;
        QSignalSpy failed(&notifier, &Notifier::failed);
        // None at all.
        notifier.show(callNotification);
        QTRY_COMPARE(failed.size(), 1);

        FakeNotifications desktop({QStringLiteral("body")});
        QVERIFY(desktop.start(QStringLiteral("org.freedesktop.Notifications"),
                              QStringLiteral("/org/freedesktop/Notifications")));
        notifier.show(callNotification);
        QTRY_COMPARE(failed.size(), 2);
        QCOMPARE(failed.last().first().value<Notification>().title, QStringLiteral("Zoom call started"));
        QVERIFY(desktop.shown.isEmpty());
    }

    void kwinMonitorGuardInvalidatesTransientChanges()
    {
        QTemporaryDir runtime;
        QVERIFY(runtime.isValid());
        const QByteArray previousRuntime = qgetenv("XDG_RUNTIME_DIR");
        qputenv("XDG_RUNTIME_DIR", QFile::encodeName(runtime.path()));
        const auto restoreRuntime = qScopeGuard([&] {
            previousRuntime.isNull() ? qunsetenv("XDG_RUNTIME_DIR")
                                     : qputenv("XDG_RUNTIME_DIR", previousRuntime);
        });
        FakeKWin kwin;
        QVERIFY(kwin.start(QStringLiteral("org.kde.KWin"), QStringLiteral("/Scripting")));

        KWinWindowGuard guard;
        QSignalSpy armed(&guard, &KWinWindowGuard::armed);
        QSignalSpy invalidated(&guard, &KWinWindowGuard::invalidated);
        guard.start(QStringLiteral("{window-1}"), 4242);
        QTRY_COMPARE(armed.size(), 1);
        QCOMPARE(armed.first().first().toRect(), QRect(-24, 8, 900, 450));

        KWinActiveWindow probe;
        kwin.changeWindow(QStringLiteral(R"JS(
            target.frameGeometry.x = 60;
            target.frameGeometryChanged.emit();
            target.frameGeometry.x = -24;
            target.frameGeometryChanged.emit();
        )JS"));
        QTRY_COMPARE(invalidated.size(), 1);

        guard.start({}, 4242);
        QTRY_COMPARE(armed.size(), 2);
        kwin.replayGuardInvalidation();
        bool answered = false;
        probe.activeWindow([&](const auto &window) {
            answered = window && window->geometry == QRect(-24, 8, 900, 450);
        }, 2000);
        QTRY_VERIFY(answered);
        QCOMPARE(invalidated.size(), 1);

        kwin.changeWindow(QStringLiteral(R"JS(
            workspace.activeWindow = null;
            workspace.windowActivated.emit(null);
            workspace.activeWindow = target;
            workspace.windowActivated.emit(target);
        )JS"));
        QTRY_COMPARE(invalidated.size(), 2);

        guard.start(QStringLiteral("{other-window}"), 4242);
        QTRY_COMPARE(invalidated.size(), 3);
        QCOMPARE(armed.size(), 2);
    }

    // A probe killed before it unloaded leaves its script loaded for the rest
    // of the KWin session; the next probe must still get its answer.
    void kwinProbeReplacesAScriptLeftLoaded()
    {
        // The probe writes its script to the runtime directory; keep it off
        // the real one.
        QTemporaryDir runtime;
        QVERIFY(runtime.isValid());
        const QByteArray previousRuntime = qgetenv("XDG_RUNTIME_DIR");
        qputenv("XDG_RUNTIME_DIR", QFile::encodeName(runtime.path()));
        const auto restoreRuntime = qScopeGuard([&] {
            previousRuntime.isNull() ? qunsetenv("XDG_RUNTIME_DIR")
                                     : qputenv("XDG_RUNTIME_DIR", previousRuntime);
        });
        FakeKWin kwin;
        kwin.leaveLoaded(QStringLiteral("speecher-active-window"));
        QVERIFY(kwin.start(QStringLiteral("org.kde.KWin"), QStringLiteral("/Scripting")));

        KWinActiveWindow probe;
        bool answered = false;
        std::optional<KWinWindowInfo> window;
        probe.activeWindow(
            [&](const std::optional<KWinWindowInfo> &active) {
                answered = true;
                window = active;
            },
            2000);
        QTRY_VERIFY(answered);
        QVERIFY(window);
        QCOMPARE(window->resourceClass, QStringLiteral("konsole"));
        QCOMPARE(window->desktopFileName, QStringLiteral("org.kde.konsole"));
        QCOMPARE(window->internalId, QStringLiteral("{window-1}"));
        QCOMPARE(window->geometry, QRect(-24, 8, 900, 450));
        QVERIFY(QFile::exists(runtime.filePath(QStringLiteral("speecher-kwin-active-window.js"))));
    }

    // The probe asks KWin without waiting in a nested event loop: it answers
    // only after activeWindow() returns, and a second ask while the first is
    // under way shares its answer.
    void kwinProbeAnswersLaterAndSharesAProbeUnderWay()
    {
        QTemporaryDir runtime;
        QVERIFY(runtime.isValid());
        const QByteArray previousRuntime = qgetenv("XDG_RUNTIME_DIR");
        qputenv("XDG_RUNTIME_DIR", QFile::encodeName(runtime.path()));
        const auto restoreRuntime = qScopeGuard([&] {
            previousRuntime.isNull() ? qunsetenv("XDG_RUNTIME_DIR")
                                     : qputenv("XDG_RUNTIME_DIR", previousRuntime);
        });
        FakeKWin kwin;
        QVERIFY(kwin.start(QStringLiteral("org.kde.KWin"), QStringLiteral("/Scripting")));

        KWinActiveWindow probe;
        QStringList answers;
        const auto record = [&answers](const std::optional<KWinWindowInfo> &window) {
            answers << (window ? window->resourceClass : QStringLiteral("none"));
        };
        probe.activeWindow(record, 2000);
        probe.activeWindow(record, 2000);
        QString freshWindow;
        probe.activeWindowAfterPending([&](const auto &window) {
            if (window) freshWindow = window->internalId;
        });
        QVERIFY(answers.isEmpty());
        QTRY_COMPARE(answers, (QStringList{QStringLiteral("konsole"), QStringLiteral("konsole")}));
        QTRY_COMPARE(freshWindow, QStringLiteral("{window-2}"));
    }

    // A probe that timed out can still report while the next one waits: that
    // late report is not the next probe's answer, which names the window as
    // KWin saw it for that probe.
    void kwinProbeIgnoresALateReportFromAnEarlierProbe()
    {
        QTemporaryDir runtime;
        QVERIFY(runtime.isValid());
        const QByteArray previousRuntime = qgetenv("XDG_RUNTIME_DIR");
        qputenv("XDG_RUNTIME_DIR", QFile::encodeName(runtime.path()));
        const auto restoreRuntime = qScopeGuard([&] {
            previousRuntime.isNull() ? qunsetenv("XDG_RUNTIME_DIR")
                                     : qputenv("XDG_RUNTIME_DIR", previousRuntime);
        });
        FakeKWin kwin;
        kwin.delayReports(300);
        QVERIFY(kwin.start(QStringLiteral("org.kde.KWin"), QStringLiteral("/Scripting")));

        KWinActiveWindow probe;
        std::optional<std::optional<KWinWindowInfo>> first;
        std::optional<std::optional<KWinWindowInfo>> second;
        probe.activeWindow([&first](const std::optional<KWinWindowInfo> &window) { first = window; }, 50);
        QTRY_VERIFY(first.has_value());
        QVERIFY(!*first);
        probe.activeWindow([&second](const std::optional<KWinWindowInfo> &window) { second = window; }, 2000);
        QTRY_VERIFY(second.has_value());
        QVERIFY(*second);
        QCOMPARE((*second)->internalId, QStringLiteral("{window-2}"));
    }

    // Media paused for one dictation and again before it resumed is still
    // resumed.
    void mediaPausedTwiceIsResumed()
    {
        FakePlayer player;
        QVERIFY(player.start(QStringLiteral("org.mpris.MediaPlayer2.speecherTest"),
                             QStringLiteral("/org/mpris/MediaPlayer2")));
        MediaPauseController media;
        media.pausePlaying();
        QTRY_VERIFY(!player.playing);
        QVERIFY(playerAnsweredEarlierCalls());
        media.pausePlaying();
        media.resumePaused();
        QTRY_VERIFY(player.playing);
    }

    // A player that refuses Play stays paused, and the next resume asks again.
    void refusedResumeIsTriedAgain()
    {
        FakePlayer player;
        QVERIFY(player.start(QStringLiteral("org.mpris.MediaPlayer2.speecherTest"),
                             QStringLiteral("/org/mpris/MediaPlayer2")));
        MediaPauseController media;
        media.pausePlaying();
        QTRY_VERIFY(!player.playing);
        QVERIFY(playerAnsweredEarlierCalls());
        player.refusedPlays = 1;
        media.resumePaused();
        QVERIFY(playerAnsweredEarlierCalls());
        QVERIFY(!player.playing);
        media.resumePaused();
        QTRY_VERIFY(player.playing);
    }

    // A pause answered before the previous resume's Play keeps the player
    // listed, so the last resume plays it again.
    void pauseBeforeALateResumeAnswerIsResumed()
    {
        FakePlayer player;
        QVERIFY(player.start(QStringLiteral("org.mpris.MediaPlayer2.speecherTest"),
                             QStringLiteral("/org/mpris/MediaPlayer2")));
        MediaPauseController media;
        media.pausePlaying();
        QTRY_VERIFY(!player.playing);
        QVERIFY(playerAnsweredEarlierCalls());
        player.holdsPlayAnswer = true;
        media.resumePaused();
        QTRY_VERIFY(player.playing);
        media.pausePlaying();
        QTRY_VERIFY(!player.playing);
        QVERIFY(playerAnsweredEarlierCalls());
        player.answerHeldPlay();
        QVERIFY(playerAnsweredEarlierCalls());
        media.resumePaused();
        QTRY_VERIFY(player.playing);
    }
};

} // namespace

SPEECHER_TEST_SUITE(desktop_services, DesktopServicesTests)

#include "test_desktop_services.moc"
