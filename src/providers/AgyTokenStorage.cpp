#include "providers/AgyTokenStorage.h"

#include <QDir>
#include <QFile>
#include <QSaveFile>

#if defined(Q_OS_WIN)
#include <windows.h>
#include <wincred.h>
#else
#include "providers/NativeCredentialStorage.h"
#endif

namespace speecher {
namespace {

// The entry's name in every keyring, which the CLI keeps through go-keyring.
#if defined(Q_OS_MACOS)

// go-keyring stores a marker and base64 through security(1).
const QByteArray encodedPrefix = QByteArrayLiteral("go-keyring-base64:");

QByteArray readKeyring()
{
    QString error;
    const QByteArray stored = readNativeCredential("gemini", "antigravity", &error);
    return stored.startsWith(encodedPrefix) ? QByteArray::fromBase64(stored.sliced(encodedPrefix.size())) : stored;
}

bool writeKeyring(const QByteArray &bytes)
{
    QString error;
    return writeNativeCredential("gemini", "antigravity", encodedPrefix + bytes.toBase64(), &error);
}

#elif defined(Q_OS_WIN)

const wchar_t *const credentialName = L"gemini:antigravity";

QByteArray readKeyring()
{
    PCREDENTIALW credential = nullptr;
    if (!CredReadW(credentialName, CRED_TYPE_GENERIC, 0, &credential)) return {};
    const QByteArray bytes(reinterpret_cast<const char *>(credential->CredentialBlob), credential->CredentialBlobSize);
    CredFree(credential);
    return bytes;
}

bool writeKeyring(const QByteArray &bytes)
{
    PCREDENTIALW credential = nullptr;
    if (!CredReadW(credentialName, CRED_TYPE_GENERIC, 0, &credential)) return false;
    // Keep the entry's other fields.
    credential->CredentialBlob = reinterpret_cast<LPBYTE>(const_cast<char *>(bytes.constData()));
    credential->CredentialBlobSize = static_cast<DWORD>(bytes.size());
    const bool saved = CredWriteW(credential, 0);
    CredFree(credential);
    return saved;
}

#else

// go-keyring's Secret Service entry holds the JSON as is.
QByteArray readKeyring()
{
    QString error;
    return readNativeCredential("gemini", "antigravity", &error);
}

bool writeKeyring(const QByteArray &bytes)
{
    QString error;
    return writeNativeCredential("gemini", "antigravity", bytes, &error);
}

#endif

bool keyringOff()
{
    const QByteArray forced = qgetenv("AGY_CLI_FORCE_FILE_TOKEN_STORAGE").toLower();
    return !forced.isEmpty() && forced != "0" && forced != "false";
}

} // namespace

AgyTokenStorage::AgyTokenStorage()
{
    m_keyring = !keyringOff() && !readKeyring().isEmpty();
    if (m_keyring) return;
    // agy 1.6.0 signs in from the first file; the newer client's stands in.
    m_path = QDir::homePath() + QStringLiteral("/.gemini/antigravity-cli/antigravity-oauth-token");
    const QString unified = m_path + QStringLiteral("-unified");
    if (!QFile::exists(m_path) && QFile::exists(unified)) {
        m_path = unified;
        m_unified = true;
    }
}

QByteArray AgyTokenStorage::read() const
{
    if (m_keyring) return readKeyring();
    QFile file(m_path);
    return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
}

bool AgyTokenStorage::write(const QByteArray &bytes) const
{
    if (m_keyring) return writeKeyring(bytes);
    QSaveFile file(m_path);
    file.setDirectWriteFallback(false);
    if (!file.open(QIODevice::WriteOnly)) return false;
    file.setPermissions(QFileDevice::ReadOwner | QFileDevice::WriteOwner);
    return file.write(bytes) == bytes.size() && file.commit();
}

} // namespace speecher
