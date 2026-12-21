#include "app/AppImageUpdater.h"

#include "app/CommandLine.h"
#include "app/CompositionSockets.h"

#include <QCoreApplication>
#include <QFile>
#include <QFileInfo>
#include <QLocalServer>
#include <QLocalSocket>
#include <QProcess>
#include <QTemporaryFile>
#include <QTimer>
#include <QUuid>

#include <cerrno>
#include <cstring>
#include <filesystem>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

namespace speecher {
namespace {

constexpr int restartHandshakeTimeoutMs = 15000;
// The replacement waits for the old process's teardown, which can block on a
// joined provider probe; the longest probe network timeout is 30 s (Claude
// credential refresh), so the disconnect wait must cover that plus slack.
constexpr int restartTeardownTimeoutMs = 45000;
constexpr auto restartSocketEnvironment = "SPEECHER_RESTART_SOCKET";

void setError(QString *error, const QString &message)
{
    if (error) {
        *error = message;
    }
}

bool synchronizePath(const QString &path,
                     int flags,
                     const QString &description,
                     QString *error)
{
    const QByteArray encodedPath = QFile::encodeName(path);
    const int descriptor = ::open(encodedPath.constData(), flags);
    if (descriptor < 0) {
        setError(error,
                 QStringLiteral("Could not open the %1 for synchronization: %2")
                     .arg(description,
                          QString::fromLocal8Bit(std::strerror(errno))));
        return false;
    }
    if (::fsync(descriptor) != 0) {
        const QString cause = QString::fromLocal8Bit(std::strerror(errno));
        ::close(descriptor);
        setError(error,
                 QStringLiteral("Could not synchronize the %1: %2")
                     .arg(description, cause));
        return false;
    }
    ::close(descriptor);
    return true;
}

} // namespace

AppImageUpdater::AppImageUpdater(SettingsStore *settings,
                                 QObject *parent)
    : ManifestUpdater(settings,
                      QStringLiteral("linux-x86_64"),
                      QStringLiteral("appimage"),
                      QStringLiteral("AppImage"),
                      parent)
{
    m_appImagePath = currentAppImagePath();
    m_restartHandshake.setSingleShot(true);
    connect(&m_restartHandshake, &QTimer::timeout, this, &AppImageUpdater::abandonRestart);
}

// Read fresh rather than kept from construction: the setup assistant can move
// the image into the user's application folder and update APPIMAGE while
// Speecher runs.
QString AppImageUpdater::currentAppImagePath()
{
    const QFileInfo appImage(QString::fromLocal8Bit(qgetenv("APPIMAGE")));
    return appImage.isFile() ? appImage.absoluteFilePath() : QString();
}

bool AppImageUpdater::isAppImage() const
{
    return !currentAppImagePath().isEmpty();
}

bool AppImageUpdater::supportsAutomaticDownloads() const
{
    return isAppImage();
}

void AppImageUpdater::waitForRestartParent()
{
    const QString socketName = qEnvironmentVariable(restartSocketEnvironment);
    if (socketName.isEmpty()) {
        return;
    }
    qunsetenv(restartSocketEnvironment);

    QLocalSocket socket;
    socket.connectToServer(socketName);
    if (socket.waitForConnected(restartHandshakeTimeoutMs)) {
        socket.waitForDisconnected(restartTeardownTimeoutMs);
    }
}

std::optional<AppImageFileIdentity> AppImageUpdater::fileIdentity(const QString &path,
                                                                  QString *error)
{
    struct stat status {};
    const QByteArray encodedPath = QFile::encodeName(path);
    if (::stat(encodedPath.constData(), &status) != 0) {
        setError(error,
                 QStringLiteral("Could not inspect the installed AppImage: %1")
                     .arg(QString::fromLocal8Bit(std::strerror(errno))));
        return std::nullopt;
    }
#ifdef __APPLE__
    const auto &modified = status.st_mtimespec;
#else
    const auto &modified = status.st_mtim;
#endif
    return AppImageFileIdentity{quint64(status.st_ino),
                                qint64(modified.tv_sec),
                                qint64(modified.tv_nsec)};
}

bool AppImageUpdater::swapAppImage(const QString &downloadedPath,
                                   const QString &installedPath,
                                   const AppImageFileIdentity &expectedIdentity,
                                   QString *error)
{
    const std::optional<AppImageFileIdentity> currentIdentity =
        fileIdentity(installedPath, error);
    if (!currentIdentity || *currentIdentity != expectedIdentity) {
        if (currentIdentity) {
            setError(error, QStringLiteral(
                                "The installed AppImage changed since the download started; "
                                "the update was not installed."));
        }
        return false;
    }

    QFile downloaded(downloadedPath);
    QFileDevice::Permissions permissions = QFile::permissions(installedPath);
    permissions |= QFileDevice::ExeOwner;
    if (!downloaded.setPermissions(permissions)) {
        setError(error, QStringLiteral("Could not preserve the installed AppImage permissions."));
        return false;
    }
    if (!synchronizePath(downloadedPath,
                         O_RDONLY | O_CLOEXEC | O_NONBLOCK,
                         QStringLiteral("downloaded AppImage"),
                         error)) {
        return false;
    }

    std::error_code renameError;
    std::filesystem::rename(QFile::encodeName(downloadedPath).constData(),
                            QFile::encodeName(installedPath).constData(),
                            renameError);
    if (renameError) {
        setError(error,
                 QStringLiteral("Could not install the new AppImage: %1")
                     .arg(QString::fromStdString(renameError.message())));
        return false;
    }
    if (!synchronizePath(QFileInfo(installedPath).absolutePath(),
                         O_RDONLY | O_CLOEXEC | O_DIRECTORY,
                         QStringLiteral("AppImage folder"),
                         error)) {
        return false;
    }
    return true;
}

std::unique_ptr<QFile> AppImageUpdater::createDownload(QString *error,
                                                        bool *manualInstallRequired)
{
    m_appImagePath = currentAppImagePath();
    const QString folder = QFileInfo(m_appImagePath).absolutePath();
    if (!QFileInfo(folder).isWritable()) {
        *manualInstallRequired = true;
        setError(error,
                 QStringLiteral("The AppImage folder is not writable. Download the replacement "
                                "from the release page."));
        return {};
    }

    m_appImageIdentity = fileIdentity(m_appImagePath, error);
    if (!m_appImageIdentity) {
        return {};
    }
    auto download = std::make_unique<QTemporaryFile>(
        folder + QStringLiteral("/.speecher-update-XXXXXX.AppImage"));
    if (!download->open()) {
        setError(error, QStringLiteral("Could not create the AppImage update file."));
        return {};
    }
    download->setAutoRemove(false);
    return download;
}

bool AppImageUpdater::installDownload(const QString &path, QString *error)
{
    return swapAppImage(path, m_appImagePath, *m_appImageIdentity, error);
}

QProcessEnvironment AppImageUpdater::restartEnvironment(
    const QStringList &arguments,
    QProcessEnvironment environment)
{
    if (environment.contains(QStringLiteral("APPIMAGE_EXTRACT_AND_RUN"))
        || arguments.contains(QStringLiteral("--appimage-extract-and-run"))) {
        environment.insert(QStringLiteral("APPIMAGE_EXTRACT_AND_RUN"),
                           QStringLiteral("1"));
    }
    return environment;
}

void AppImageUpdater::restartApplication()
{
    if (m_restartServer) {
        return;
    }
    if (!isAppImage()) {
        emit openReleasePageRequested();
        return;
    }
    // Parented to the application, not the updater: the replacement holds
    // startup until this server's socket closes, and the updater is destroyed
    // early in controller teardown, while the old IPC listener (created after
    // the provider registry, whose destruction can block on a probe join) is
    // still connectable. Releasing the replacement then makes its
    // single-instance check refuse startup. As an application child the server
    // dies with QCoreApplication, after the controller and its IPC listener.
    m_restartServer = new QLocalServer(QCoreApplication::instance());
    // In the private runtime folder, not /tmp, where another user could see
    // the socket and connect to make this process quit.
    const QString socketName = inRuntimeDirectory(QStringLiteral("speecher-restart-%1").arg(
        QUuid::createUuid().toString(QUuid::WithoutBraces)));
    if (socketName.isEmpty() || !m_restartServer->listen(socketName)) {
        delete m_restartServer;
        m_restartServer = nullptr;
        setState(State::ReadyToRestart,
                 QStringLiteral("Could not prepare to restart Speecher."));
        return;
    }
    connect(m_restartServer, &QLocalServer::newConnection, this, [this] {
        bool replacementConnected = false;
        while (QLocalSocket *socket = m_restartServer->nextPendingConnection()) {
            // Only a process of this user's may make this one quit.
            if (!peerIsThisUser(*socket)) {
                socket->abort();
                socket->deleteLater();
                continue;
            }
            socket->setParent(m_restartServer);
            replacementConnected = true;
        }
        if (!replacementConnected) {
            return;
        }
        m_restartHandshake.stop();
        quitAfterKeySaves();
    });

    m_appImagePath = currentAppImagePath();
    QProcess process;
    process.setProgram(m_appImagePath);
    process.setArguments(updateRelaunchArguments(QCoreApplication::arguments().mid(1)));
    process.setWorkingDirectory(QFileInfo(m_appImagePath).absolutePath());
    QProcessEnvironment environment = restartEnvironment(
        QCoreApplication::arguments(), QProcessEnvironment::systemEnvironment());
    environment.insert(QString::fromLatin1(restartSocketEnvironment), socketName);
    process.setProcessEnvironment(environment);
    if (!process.startDetached()) {
        delete m_restartServer;
        m_restartServer = nullptr;
        setState(State::ReadyToRestart, QStringLiteral("Could not restart Speecher."));
        return;
    }
    setState(State::Restarting);
    m_restartHandshake.start(restartHandshakeTimeoutMs);
}

// The handshake's deadline: a replacement that never connected failed to
// start. One that did waits for this process to quit, which can take until
// the key saves under way settle, so its server stays.
void AppImageUpdater::abandonRestart()
{
    delete m_restartServer;
    m_restartServer = nullptr;
    setState(State::ReadyToRestart,
             QStringLiteral("The updated AppImage did not finish starting."));
}

} // namespace speecher
