#include "providers/ClaudeCredentialStorage.h"
#include "core/settings/SettingsCodecs.h"
#include "providers/ClaudeCredentials.h"
#include "providers/NativeCredentialStorage.h"

#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QSaveFile>

#ifdef Q_OS_MACOS
#include <pwd.h>
#include <unistd.h>
#endif

namespace speecher {

ClaudeCredentialStorage::ClaudeCredentialStorage(const QString &path)
    : m_path(path)
    , m_claudeCode(path != ClaudeCredentials::ownPath())
{
#ifdef Q_OS_MACOS
    // Claude Code keeps the sign-in of its config directory in the Keychain.
    // A stored ~/.claude path, from before the default followed
    // CLAUDE_CONFIG_DIR, still names that sign-in.
    const QString absolutePath = QFileInfo(path).absoluteFilePath();
    if (absolutePath != QFileInfo(defaultClaudeCredentialsPath()).absoluteFilePath()
        && absolutePath != QDir::homePath() + QStringLiteral("/.claude/.credentials.json")) return;
    m_path = defaultClaudeCredentialsPath();

    // Claude Code hashes the config directory as typed, in NFC, only when nonempty.
    const QString configDir = qEnvironmentVariable("CLAUDE_CONFIG_DIR").normalized(QString::NormalizationForm_C);
    m_service = "Claude Code-credentials";
    if (!configDir.isEmpty()) {
        m_service += '-' + QCryptographicHash::hash(configDir.toUtf8(), QCryptographicHash::Sha256).toHex().left(8);
    }
    m_account = qgetenv("USER");
    if (m_account.isEmpty()) {
        if (const passwd *user = getpwuid(getuid())) m_account = user->pw_name;
        if (m_account.isEmpty()) m_account = "claude-code-user";
    }
#endif
}

QByteArray ClaudeCredentialStorage::read()
{
    if (!m_service.isEmpty()) {
        QString error;
        const QByteArray stored = readNativeCredential(m_service, m_account, &error);
        m_entryRead = m_entryRead || QJsonDocument::fromJson(stored).isObject();
        if (m_entryRead) return stored;
        // Claude Code reads the file whenever it can't read the entry.
        m_service.clear();
    }
    QFile file(m_path);
    return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
}

bool ClaudeCredentialStorage::write(const QByteArray &bytes, QString *error) const
{
    if (m_service.isEmpty()) return writeFile(bytes, error);
    if (writeNativeCredential(m_service, m_account, bytes, error)) return true;
    // As Claude Code does: the file takes over, and the entry goes so that it
    // no longer hides the file.
    if (!writeFile(bytes, error)) return false;
    removeNativeCredential(m_service, m_account);
    return true;
}

bool ClaudeCredentialStorage::writeFile(const QByteArray &bytes, QString *error) const
{
    QDir().mkpath(QFileInfo(m_path).path());
    QSaveFile file(m_path);
    file.setDirectWriteFallback(false);
    if (!file.open(QIODevice::WriteOnly) || !file.setPermissions(QFileDevice::ReadOwner | QFileDevice::WriteOwner)
        || file.write(bytes) != bytes.size() || !file.commit()) {
        *error = QStringLiteral("Could not save the Claude sign-in.");
        return false;
    }
    return true;
}

// Claude Code 2.1.358 takes its own lock, then the one older versions take.
QStringList ClaudeCredentialStorage::refreshLocks() const
{
    if (!m_claudeCode) return {m_path + QStringLiteral(".lock")};
    const QString directory = QFileInfo(m_path).absolutePath();
    return {directory + QStringLiteral("/.oauth_refresh.lock"), directory + QStringLiteral(".lock")};
}

QStringList ClaudeCredentialStorage::saveLocks() const
{
    return m_claudeCode ? QStringList{QFileInfo(m_path).absolutePath() + QStringLiteral("/.storage-write.lock")}
                        : QStringList();
}

} // namespace speecher
