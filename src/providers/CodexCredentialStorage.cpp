#include "providers/CodexCredentialStorage.h"
#include "providers/NativeCredentialStorage.h"

#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QRegularExpression>
#include <QSaveFile>
#include <QTemporaryFile>

#ifdef Q_OS_WIN
#include <windows.h>
#else
#include <cstdlib>
#endif

namespace speecher {
namespace {

const QByteArray keyringService = QByteArrayLiteral("Codex Auth");

// A string or true/false from a config.toml; table is empty for a key above
// every table.
QString configValue(const QString &codexHome, const QString &table, const QString &key)
{
    QFile file(QDir(codexHome).filePath(QStringLiteral("config.toml")));
    if (!file.open(QIODevice::ReadOnly | QIODevice::Text)) return {};
    static const QRegularExpression header(QStringLiteral(R"(^\s*\[+\s*([^\]]+?)\s*\]+)"));
    static const QRegularExpression entry(QStringLiteral(R"re(^\s*(?|"([\w-]+)"|'([\w-]+)'|([\w.-]+))\s*=\s*(?|"([^"]*)"|'([^']*)'|([\w-]+))\s*(?:#.*)?$)re"));
    static const QRegularExpression multiline(QStringLiteral(R"("""|''')"));
    const QString wanted = table.isEmpty() ? key : table + QLatin1Char('.') + key;
    QString current;
    bool inText = false;
    while (!file.atEnd()) {
        const QString line = QString::fromUtf8(file.readLine());
        const bool opensOrCloses = line.count(multiline) % 2 == 1;
        if (inText || opensOrCloses) {
            inText = inText != opensOrCloses;
            continue;
        }
        if (const auto match = header.match(line); match.hasMatch()) {
            current = match.captured(1) + QLatin1Char('.');
        } else if (const auto match = entry.match(line); match.hasMatch() && current + match.captured(1) == wanted) {
            return match.captured(2);
        }
    }
    return {};
}

// The home as Rust's canonicalize spells it, which names the keyring entry.
QByteArray canonicalHome(const QByteArray &home)
{
#ifdef Q_OS_WIN
    QString canonical;
    // Rust std::fs::canonicalize returns the verbatim Windows path, including
    // the \\?\ prefix. Qt's canonicalFilePath strips it and hashes differently.
    const QString nativeHome = QDir::toNativeSeparators(QFile::decodeName(home));
    const HANDLE directory = CreateFileW(reinterpret_cast<LPCWSTR>(nativeHome.utf16()), 0,
        FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING,
        FILE_FLAG_BACKUP_SEMANTICS, nullptr);
    if (directory != INVALID_HANDLE_VALUE) {
        const DWORD size = GetFinalPathNameByHandleW(directory, nullptr, 0, FILE_NAME_NORMALIZED);
        if (size > 0) {
            std::wstring path(size, L'\0');
            const DWORD length = GetFinalPathNameByHandleW(directory, path.data(), size, FILE_NAME_NORMALIZED);
            if (length > 0 && length < size) canonical = QString::fromWCharArray(path.data(), length);
        }
        CloseHandle(directory);
    }
    return canonical.isEmpty() ? QFile::decodeName(home).toUtf8() : canonical.toUtf8();
#else
    // Qt's canonicalFilePath normalizes Darwin paths to NFC. Rust hashes
    // realpath's native spelling, so retain the path's bytes.
    char *resolved = realpath(home.constData(), nullptr);
    const QByteArray canonical = resolved ? QByteArray(resolved) : home;
    free(resolved);
    // Match Rust to_string_lossy without applying Unicode normalization.
    return QString::fromUtf8(canonical).toUtf8();
#endif
}

// CODEX_HOME, else ~/.codex, in the environment's own bytes.
QByteArray cliHome()
{
    if (const QByteArray home = qgetenv("CODEX_HOME"); !home.isEmpty()) return home;
#ifdef Q_OS_WIN
    const QByteArray user = QFile::encodeName(QDir::homePath());
#else
    const QByteArray user = qEnvironmentVariableIsEmpty("HOME") ? QFile::encodeName(QDir::homePath()) : qgetenv("HOME");
#endif
    return user + (user.endsWith('/') ? ".codex" : "/.codex");
}

// Codex can keep a keyring login encrypted in its home instead, with only the
// key in the keyring. It does so by default on Windows.
bool encryptsKeyringLogins(const QString &codexHome)
{
    const QString chosen = configValue(codexHome, QStringLiteral("features"), QStringLiteral("secret_auth_storage"));
#ifdef Q_OS_WIN
    return chosen != QStringLiteral("false");
#else
    return chosen == QStringLiteral("true");
#endif
}

} // namespace

CodexCredentialStorage::CodexCredentialStorage(const QString &codexHome)
{
    // Even an empty explicit override must never reach a real credential store.
    if (codexHome.isEmpty() && qEnvironmentVariableIsSet("SPEECHER_TEST_CODEX_AUTH_PATH")) {
        m_path = qEnvironmentVariable("SPEECHER_TEST_CODEX_AUTH_PATH");
        return;
    }
    const QByteArray nativeHome = codexHome.isEmpty() ? cliHome() : QFile::encodeName(codexHome);
    const QString home = QFile::decodeName(nativeHome);
    m_path = QDir(home).filePath(QStringLiteral("auth.json"));

    m_baseUrl = configValue(home, {}, QStringLiteral("openai_base_url"));
    const QString store = configValue(home, {}, QStringLiteral("cli_auth_credentials_store"));
    if (store == QStringLiteral("ephemeral")) {
        m_problem = QStringLiteral("Codex is set to forget its sign-in when it closes (cli_auth_credentials_store), "
                                   "so Speecher can't use it.");
        return;
    }
    const bool orFile = store == QStringLiteral("auto");
    if (!orFile && store != QStringLiteral("keyring")) return;
    if (encryptsKeyringLogins(home)) {
        // Codex deletes auth.json once the login is encrypted.
        if (orFile && QFile::exists(m_path)) return;
        m_problem = QStringLiteral("Codex encrypts its sign-in, which Speecher can't read. Set "
                                   "cli_auth_credentials_store = \"file\" in Codex's config.toml, then run codex login.");
        return;
    }
    const QByteArray account =
        "cli|" + QCryptographicHash::hash(canonicalHome(nativeHome), QCryptographicHash::Sha256).toHex().left(16);
    QString error;
    if (!orFile || !readNativeCredential(keyringService, account, &error).isEmpty()) m_account = account;
}

QByteArray CodexCredentialStorage::read(QString *error) const
{
    if (!m_problem.isEmpty()) {
        *error = m_problem;
        return {};
    }
    if (!m_account.isEmpty()) return readNativeCredential(keyringService, m_account, error);
    QFile file(m_path);
    if (!file.open(QIODevice::ReadOnly)) {
        *error = QStringLiteral("Could not read Codex auth file; sign in with codex login");
        return {};
    }
    return file.readAll();
}

bool CodexCredentialStorage::canWrite(const QByteArray &bytes, QString *error) const
{
    return m_account.isEmpty() || canWriteNativeCredential(keyringService, m_account, bytes, error);
}

bool CodexCredentialStorage::write(const QByteArray &contents, QString *error) const
{
    if (!canWrite(contents, error)) return false;
    if (!m_account.isEmpty()) return writeNativeCredential(keyringService, m_account, contents, error);
    QString saveError;
#ifdef Q_OS_WIN
    QString temporaryPath;
    bool savedOk = false;
    {
        QTemporaryFile saved(QFileInfo(m_path).dir().filePath(
            QStringLiteral("auth.json.speecher.XXXXXX.tmp")));
        savedOk = saved.open() && saved.write(contents) == contents.size() && saved.flush();
        temporaryPath = saved.fileName();
        saveError = saved.errorString();
        if (savedOk) {
            saved.setAutoRemove(false);
        }
    }
    // QSaveFile cannot replace auth.json while Codex briefly has it open.
    // MoveFileEx keeps the crash-safe same-directory replacement and permits a retry.
    DWORD moveError = ERROR_SUCCESS;
    if (savedOk) {
        savedOk = false;
        for (int attempt = 0; attempt < 3; ++attempt) {
            if (MoveFileExW(reinterpret_cast<const wchar_t *>(temporaryPath.utf16()),
                            reinterpret_cast<const wchar_t *>(m_path.utf16()),
                            MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
                savedOk = true;
                break;
            }
            moveError = GetLastError();
            if (attempt < 2) {
                Sleep(50);
            }
        }
    }
    if (savedOk) {
        saveError.clear();
    } else if (moveError != ERROR_SUCCESS) {
        saveError = QStringLiteral("Windows error %1").arg(moveError);
        QFile::remove(temporaryPath);
    }
#else
    QSaveFile saved(m_path);
    const bool savedOk = saved.open(QIODevice::WriteOnly)
        && saved.write(contents) == contents.size() && saved.commit();
    saveError = saved.errorString();
#endif
    if (!savedOk) *error = QStringLiteral("Could not write refreshed Codex auth file: %1").arg(saveError);
    return savedOk;
}

QString CodexCredentialStorage::homeLockPath() const
{
    return QFileInfo(m_path).dir().filePath(QStringLiteral("auth.lock"));
}

QString CodexCredentialStorage::fileLockPath() const
{
    // Homes that link to one auth.json share its lock.
    const QString linked = QFileInfo(m_path).canonicalFilePath();
    const QFileInfo file(linked.isEmpty() ? m_path : linked);
    return file.dir().filePath(file.completeBaseName() + QStringLiteral(".json.lock"));
}

bool CodexCredentialStorage::codexMustWrite() const
{
#ifdef Q_OS_MACOS
    return !m_account.isEmpty();
#else
    return false;
#endif
}

} // namespace speecher
