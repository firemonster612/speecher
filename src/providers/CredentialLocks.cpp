#include "providers/CredentialLocks.h"

#include <QDeadlineTimer>
#include <QEventLoop>
#include <QFileInfo>

#include <chrono>
#include <filesystem>

#ifdef Q_OS_WIN
#include <io.h>
#include <windows.h>
#else
#include <sys/file.h>
#endif

namespace speecher {
namespace {

using namespace std::chrono_literals;

// As Claude Code times them.
constexpr auto touchEvery = 5s;
constexpr auto abandonedAfter = 10s;
constexpr auto retryEvery = 50ms;

void waitToRetry()
{
    QEventLoop loop;
    QTimer::singleShot(retryEvery, &loop, &QEventLoop::quit);
    loop.exec();
}

enum class Take { Taken, Held, Impossible };

// As Claude Code does: makes the directory it locks first, which a Mac that
// keeps the sign-in in the Keychain may lack, and waits only for a holder.
Take takeDirectory(const QString &path)
{
    const std::filesystem::path directory = QFileInfo(path).filesystemFilePath();
    std::error_code error;
    std::filesystem::create_directories(directory.parent_path(), error);
    if (std::filesystem::create_directory(directory, error)) return Take::Taken;
    if (error) return Take::Impossible;
    const auto touched = std::filesystem::last_write_time(directory, error);
    if (error || std::filesystem::file_time_type::clock::now() - touched < abandonedAfter) return Take::Held;
    std::filesystem::remove(directory, error);
    return std::filesystem::create_directory(directory, error) ? Take::Taken : Take::Held;
}

bool tryLockFile(int handle)
{
#ifdef Q_OS_WIN
    OVERLAPPED start{};
    return LockFileEx(reinterpret_cast<HANDLE>(_get_osfhandle(handle)),
                      LOCKFILE_EXCLUSIVE_LOCK | LOCKFILE_FAIL_IMMEDIATELY, 0, 1, 0, &start);
#else
    return flock(handle, LOCK_EX | LOCK_NB) == 0;
#endif
}

} // namespace

DirectoryLock::DirectoryLock(const QStringList &paths) : m_paths(paths)
{
    QObject::connect(&m_touch, &QTimer::timeout, &m_touch, [this] {
        for (const QString &path : std::as_const(m_held)) {
            std::error_code error;
            std::filesystem::last_write_time(QFileInfo(path).filesystemFilePath(),
                                             std::filesystem::file_time_type::clock::now(), error);
        }
    });
}

DirectoryLock::~DirectoryLock()
{
    release();
}

bool DirectoryLock::lock(int timeoutMs)
{
    const QDeadlineTimer deadline(timeoutMs);
    for (;;) {
        Take last = Take::Taken;
        for (const QString &path : std::as_const(m_paths)) {
            last = takeDirectory(path);
            if (last != Take::Taken) break;
            m_held.append(path);
        }
        if (m_held.size() == m_paths.size()) {
            m_touch.start(touchEvery);
            return true;
        }
        release();
        if (last == Take::Impossible || deadline.hasExpired()) return false;
        waitToRetry();
    }
}

void DirectoryLock::release()
{
    while (!m_held.isEmpty()) {
        std::error_code error;
        std::filesystem::remove(QFileInfo(m_held.takeLast()).filesystemFilePath(), error);
    }
}

FileLock::FileLock(const QString &path) : m_file(path) {}

bool FileLock::lock(int timeoutMs)
{
    if (!m_file.open(QIODevice::ReadWrite, QFile::ReadOwner | QFile::WriteOwner)) return false;
    const QDeadlineTimer deadline(timeoutMs);
    while (!tryLockFile(m_file.handle())) {
        if (deadline.hasExpired()) return false;
        waitToRetry();
    }
    return true;
}

} // namespace speecher
