#pragma once

#include <QByteArray>
#include <QString>
#include <QStringList>

namespace speecher {

// Where a Claude sign-in is kept, in Claude Code's format: a file, or on macOS
// the Keychain entry of Claude Code's config directory. Made for one load, so
// a renewed token goes back where its login came from.
class ClaudeCredentialStorage {
public:
    explicit ClaudeCredentialStorage(const QString &path);
    // Empty when there is none.
    QByteArray read();
    bool write(const QByteArray &bytes, QString *error) const;
    // What DirectoryLock takes to renew the sign-in, and to save it.
    QStringList refreshLocks() const;
    QStringList saveLocks() const;

private:
    bool writeFile(const QByteArray &bytes, QString *error) const;

    QString m_path;
    bool m_claudeCode;
    // The Keychain entry, or empty for the file.
    QByteArray m_service;
    QByteArray m_account;
    bool m_entryRead = false;
};

} // namespace speecher
