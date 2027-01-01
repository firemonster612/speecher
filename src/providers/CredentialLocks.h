#pragma once

#include <QFile>
#include <QString>
#include <QStringList>
#include <QTimer>

namespace speecher {

// Claude Code's locks on its sign-in: directories, each there while it is
// held, which the holder touches every few seconds. One left untouched longer
// than that is from a process that died. Blocking: worker threads only.
class DirectoryLock {
public:
    // Taken in order, and all let go while another process holds one.
    explicit DirectoryLock(const QStringList &paths);
    ~DirectoryLock();
    bool lock(int timeoutMs);

private:
    void release();

    QStringList m_paths;
    QStringList m_held;
    QTimer m_touch;
};

// CLI Proxy API's lock on an account file and Codex's on its sign-in: the
// system's own lock on a file beside it, which is never deleted, as another process may be waiting on it.
class FileLock {
public:
    explicit FileLock(const QString &path);
    bool lock(int timeoutMs);

private:
    // Closing it lets the lock go.
    QFile m_file;
};

} // namespace speecher
