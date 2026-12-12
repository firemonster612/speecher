#include "platform/KWinActiveWindow.h"

#include <QCoreApplication>
#include <QDBusConnection>
#include <QDBusConnectionInterface>
#include <QDBusMessage>
#include <QDBusPendingCallWatcher>
#include <QDBusPendingReply>
#include <QDBusServiceWatcher>
#include <QFile>
#include <QStandardPaths>
#include <QUuid>

#include <utility>

namespace speecher {

namespace {

const auto kKWinService = QStringLiteral("org.kde.KWin");
constexpr auto kScriptingPath = "/Scripting";
constexpr auto kScriptingInterface = "org.kde.kwin.Scripting";
constexpr auto kProbeInterface = "org.speecher.WindowProbe";
constexpr int kScriptLoadTimeoutMs = 500;
constexpr int kGuardArmTimeoutMs = kScriptLoadTimeoutMs + 250;
const auto kProbeName = QStringLiteral("speecher-active-window");
const auto kGuardPath = QStringLiteral("/org/speecher/MonitorGuard");

// One script, both KWin generations: Plasma 6 exposes workspace.activeWindow,
// Plasma 5 workspace.activeClient. Everything is stringified so D-Bus never has
// to guess a number's width, and the pid lets the caller confirm the window is
// not Speecher's own surface. internalId is KWin's per-window handle; a
// compositor that does not have it reports an empty string rather than failing.
// probe comes back with the report, so a late one from an earlier probe is
// told apart.
QString scriptSource(const QString &service, const QString &path, quint64 probe)
{
    return QStringLiteral(
               "var w = workspace.activeWindow || workspace.activeClient;\n"
               "var cls = '', name = '', cap = '', pid = '0', id = '', desktop = '';\n"
               "if (w) {\n"
               "  cls = w.resourceClass ? '' + w.resourceClass : '';\n"
               "  name = w.resourceName ? '' + w.resourceName : '';\n"
               "  cap = w.caption ? '' + w.caption : '';\n"
               "  pid = w.pid ? '' + w.pid : '0';\n"
               "  id = w.internalId ? '' + w.internalId : '';\n"
               "  desktop = w.desktopFileName ? '' + w.desktopFileName : '';\n"
               "}\n"
               "var g = w && w.frameGeometry;"
               "var bounds = g ? [g.x, g.y, g.width, g.height].join(',') : '';"
               "callDBus('%1', '%2', '%3', 'reportWindow', cls, name, cap, pid, id, desktop, bounds, '%4');\n")
        .arg(service, path, QString::fromLatin1(kProbeInterface), QString::number(probe));
}

QString guardSource(const QString &service, const QString &token)
{
    return QStringLiteral(R"JS(
var w = workspace.activeWindow || workspace.activeClient;
var activation = workspace.windowActivated || workspace.clientActivated;
if (w && w.frameGeometry && w.frameGeometryChanged && activation) {
    var valid = true;
    function invalidate() {
        if (!valid) return;
        valid = false;
        callDBus('%1', '%2', 'org.speecher.MonitorGuard', 'invalidateGuard', '%3');
    }
    w.frameGeometryChanged.connect(invalidate);
    activation.connect(function (active) {
        if (active !== w) invalidate();
    });
    var g = w.frameGeometry;
    var id = w.internalId ? '' + w.internalId : '';
    callDBus('%1', '%2', 'org.speecher.MonitorGuard', 'reportGuard', '%3',
             [g.x, g.y, g.width, g.height].join(','), id, '' + w.pid);
}
)JS").arg(service, kGuardPath, token);
}

QRect windowGeometry(const QString &geometry)
{
    const QStringList bounds = geometry.split(QLatin1Char(','));
    return QRect(qRound(bounds.value(0).toDouble()), qRound(bounds.value(1).toDouble()),
                 qRound(bounds.value(2).toDouble()), qRound(bounds.value(3).toDouble()));
}

bool kwinAvailable()
{
    QDBusConnectionInterface *iface = QDBusConnection::sessionBus().interface();
    return iface && iface->isServiceRegistered(kKWinService);
}

// KWin only loads scripts from a file path (there is no loadScriptFromText on
// the shipping interface), so the templated source is written to a runtime file
// KWin reads back. Only the private runtime directory will do: a fixed name in
// a shared one such as /tmp lets another account plant the script KWin runs.
QString writeScriptFile(const QString &source, const QString &fileName)
{
    const QString dir = QStandardPaths::writableLocation(QStandardPaths::RuntimeLocation);
    if (dir.isEmpty()) {
        return {};
    }
    const QString path = dir + u'/' + fileName;
    QFile file(path);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        return {};
    }
    const QByteArray bytes = source.toUtf8();
    if (file.write(bytes) != bytes.size() || !file.flush()) {
        file.remove();
        return {};
    }
    return path;
}

// KWin's answer is the script's id, or a negative one when it turned the
// script down.
QDBusPendingCall loadKWinScript(const QString &scriptPath, const QString &name = kProbeName,
                                const QString &owner = kKWinService)
{
    QDBusMessage load = QDBusMessage::createMethodCall(
        owner,
        QString::fromLatin1(kScriptingPath),
        QString::fromLatin1(kScriptingInterface),
        QStringLiteral("loadScript"));
    load.setArguments({scriptPath, name});
    return QDBusConnection::sessionBus().asyncCall(load, kScriptLoadTimeoutMs);
}

void runKWinScript(int scriptId, const QString &owner = kKWinService)
{
    const QString path = QStringLiteral("/Scripting/Script%1").arg(scriptId);
    QDBusMessage run = QDBusMessage::createMethodCall(
        owner, path,
        QStringLiteral("org.kde.kwin.Script"), QStringLiteral("run"));
    QDBusConnection::sessionBus().call(run, QDBus::NoBlock);
}

void unloadKWinScript(const QString &name = kProbeName, const QString &owner = kKWinService)
{
    QDBusMessage unload = QDBusMessage::createMethodCall(
        owner,
        QString::fromLatin1(kScriptingPath),
        QString::fromLatin1(kScriptingInterface),
        QStringLiteral("unloadScript"));
    unload.setArguments({name});
    QDBusConnection::sessionBus().call(unload, QDBus::NoBlock, 500);
}

} // namespace

KWinActiveWindow::KWinActiveWindow(QObject *parent)
    : QObject(parent)
    , m_objectPath(QStringLiteral("/org/speecher/WindowProbe"))
{
    m_timeout.setSingleShot(true);
    connect(&m_timeout, &QTimer::timeout, this, [this] { answer(std::nullopt); });
}

KWinActiveWindow::~KWinActiveWindow()
{
    // Gone mid-probe: the script must not stay loaded. One still loading is
    // unloaded by the next probe, whichever process runs it.
    if (!m_waiting.isEmpty()) {
        unloadKWinScript();
    }
    if (m_registered) {
        QDBusConnection::sessionBus().unregisterObject(m_objectPath);
    }
}

bool KWinActiveWindow::ensureRegistered()
{
    if (m_registered) {
        return true;
    }
    m_registered = QDBusConnection::sessionBus().registerObject(
        m_objectPath, this, QDBusConnection::ExportScriptableSlots);
    return m_registered;
}

void KWinActiveWindow::reportWindow(const QString &resourceClass,
                                    const QString &resourceName,
                                    const QString &caption,
                                    const QString &processId,
                                    const QString &internalId,
                                    const QString &desktopFileName,
                                    const QString &geometry,
                                    const QString &probe)
{
    // A probe that timed out can still report, while the next one waits.
    if (m_waiting.isEmpty() || probe != QString::number(m_probes)) {
        return;
    }
    const KWinWindowInfo window{resourceClass.trimmed(), resourceName.trimmed(), caption.trimmed(),
                                desktopFileName.trimmed(), internalId.trimmed(), processId.toLongLong(),
                                windowGeometry(geometry)};
    // Never report Speecher's own surface: pasting into ourselves is never the
    // intent, and the popup can momentarily read as active on some setups.
    if (window.resourceClass.isEmpty() || window.processId == QCoreApplication::applicationPid()) {
        answer(std::nullopt);
        return;
    }
    answer(window);
}

void KWinActiveWindow::activeWindow(std::function<void(const std::optional<KWinWindowInfo> &)> done, int timeoutMs)
{
    if (!kwinAvailable() || !ensureRegistered()) {
        done(std::nullopt);
        return;
    }
    m_waiting << std::move(done);
    if (m_waiting.size() > 1) {
        return;
    }

    const quint64 probe = ++m_probes;
    const QString scriptPath = writeScriptFile(
        scriptSource(QDBusConnection::sessionBus().baseService(), m_objectPath, probe),
        QStringLiteral("speecher-kwin-active-window.js"));
    if (scriptPath.isEmpty()) {
        answer(std::nullopt);
        return;
    }
    // KWin refuses to load a plugin name it already has, and a probe that
    // never got to unload (Speecher was killed mid-probe) leaves its script
    // loaded for the rest of the KWin session.
    unloadKWinScript();
    auto *loading = new QDBusPendingCallWatcher(loadKWinScript(scriptPath), this);
    connect(loading, &QDBusPendingCallWatcher::finished, this,
            [this, probe, timeoutMs](QDBusPendingCallWatcher *watcher) {
        watcher->deleteLater();
        if (probe != m_probes || m_waiting.isEmpty()) {
            return;
        }
        const QDBusPendingReply<int> scriptId = *watcher;
        if (scriptId.isError() || scriptId.value() < 0) {
            answer(std::nullopt);
            return;
        }
        // reportWindow arrives once the script has run. The load has its own
        // limit; this one is KWin's to run the script and report.
        m_timeout.start(timeoutMs);
        runKWinScript(scriptId.value());
    });
}

void KWinActiveWindow::answer(const std::optional<KWinWindowInfo> &window)
{
    m_timeout.stop();
    unloadKWinScript();
    // Taken first: an answer may ask again, which starts a probe of its own.
    const auto waiting = std::exchange(m_waiting, {});
    for (const auto &done : waiting) {
        done(window);
    }
}

void KWinActiveWindow::activeWindowAfterPending(std::function<void(const std::optional<KWinWindowInfo> &)> done)
{
    if (m_waiting.isEmpty()) {
        activeWindow(std::move(done));
        return;
    }
    m_waiting << [this, done = std::move(done)](const auto &) { activeWindow(done); };
}

KWinWindowGuard::KWinWindowGuard(QObject *parent)
    : QObject(parent)
{
    auto *serviceWatcher = new QDBusServiceWatcher(kKWinService, QDBusConnection::sessionBus(),
                                                   QDBusServiceWatcher::WatchForOwnerChange, this);
    m_armTimeout.setSingleShot(true);
    connect(&m_armTimeout, &QTimer::timeout, this, &KWinWindowGuard::invalidate);
    connect(serviceWatcher, &QDBusServiceWatcher::serviceOwnerChanged, this,
            [this](const QString &, const QString &oldOwner, const QString &) {
        if (!m_scriptName.isEmpty() && oldOwner == m_kwinOwner) invalidate();
    });
}

KWinWindowGuard::~KWinWindowGuard()
{
    stop();
}

void KWinWindowGuard::start(const QString &windowId, qint64 processId)
{
    stop();
    auto bus = QDBusConnection::sessionBus();
    m_registered = bus.registerObject(kGuardPath, this, QDBusConnection::ExportScriptableSlots);
    const auto *iface = bus.interface();
    m_kwinOwner = iface ? iface->serviceOwner(kKWinService).value() : QString{};
    if (!m_registered || m_kwinOwner.isEmpty() || (windowId.isEmpty() && processId <= 0)) {
        invalidate();
        return;
    }

    const QString name = QStringLiteral("speecher-monitor-") + QUuid::createUuid().toString(QUuid::Id128);
    m_scriptPath = writeScriptFile(guardSource(bus.baseService(), name), name + QStringLiteral(".js"));
    if (m_scriptPath.isEmpty()) {
        invalidate();
        return;
    }
    m_scriptName = name;
    m_windowId = windowId;
    m_processId = processId;
    m_armTimeout.start(kGuardArmTimeoutMs);
    auto *loading = new QDBusPendingCallWatcher(loadKWinScript(m_scriptPath, name, m_kwinOwner), this);
    connect(loading, &QDBusPendingCallWatcher::finished, this, [this, name](QDBusPendingCallWatcher *watcher) {
        watcher->deleteLater();
        if (name != m_scriptName) return;
        const QDBusPendingReply<int> id = *watcher;
        if (id.isError() || id.value() < 0) {
            invalidate();
            return;
        }
        runKWinScript(id.value(), m_kwinOwner);
    });
}

void KWinWindowGuard::stop()
{
    m_armTimeout.stop();
    if (!m_scriptName.isEmpty()) {
        unloadKWinScript(std::exchange(m_scriptName, {}), m_kwinOwner);
        QFile::remove(std::exchange(m_scriptPath, {}));
    }
    if (std::exchange(m_registered, false)) QDBusConnection::sessionBus().unregisterObject(kGuardPath);
}

bool KWinWindowGuard::isCurrentReport(const QString &token) const
{
    return !m_scriptName.isEmpty() && token == m_scriptName
        && calledFromDBus() && message().service() == m_kwinOwner;
}

void KWinWindowGuard::reportGuard(const QString &token, const QString &geometry,
                                   const QString &windowId, const QString &processId)
{
    if (!isCurrentReport(token) || !m_armTimeout.isActive()) return;
    const QRect bounds = windowGeometry(geometry);
    const bool sameWindow = m_windowId.isEmpty() ? m_processId == processId.toLongLong()
                                                : m_windowId == windowId;
    if (!sameWindow || !bounds.isValid()) {
        invalidate();
        return;
    }
    m_armTimeout.stop();
    emit armed(bounds);
}

void KWinWindowGuard::invalidateGuard(const QString &token)
{
    if (isCurrentReport(token)) invalidate();
}

void KWinWindowGuard::invalidate()
{
    stop();
    emit invalidated();
}

} // namespace speecher
