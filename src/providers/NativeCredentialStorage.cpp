#include "providers/NativeCredentialStorage.h"

#ifdef Q_OS_MACOS
#include <QDebug>
#include <QProcess>
#include <Security/Security.h>
#elif defined(Q_OS_WIN)
#include <QStringDecoder>
#include <windows.h>
#include <wincred.h>
#else
#include <QDBusArgument>
#include <QDBusConnection>
#include <QDBusMessage>
#include <QDBusMetaType>
#include <QDBusObjectPath>
#include <QDBusVariant>
#include <QMap>
#endif

namespace speecher {

#ifdef Q_OS_MACOS
static QByteArray keychainCommand(const QByteArray &operation, const QByteArray &service,
                                 const QByteArray &account, const QByteArray &options, QString *error)
{
    for (const QByteArray &identity : {service, account}) {
        if (identity.contains('\0') || identity.contains('\r') || identity.contains('\n')) {
            *error = QStringLiteral("macOS Keychain login name contains unsupported control characters");
            return {};
        }
    }
    const auto quoted = [](QByteArray value) {
        value.replace("\\", "\\\\");
        value.replace("\"", "\\\"");
        return '\"' + value + '\"';
    };
    return operation + " -s " + quoted(service) + " -a " + quoted(account) + ' ' + options + '\n';
}

static bool finishKeychainTool(QProcess &process, const QString &failure, QString *error)
{
    if (!process.waitForStarted(1000) || !process.waitForFinished(3000)) {
        process.kill();
        process.waitForFinished(1000);
        *error = QStringLiteral("macOS Keychain tool did not finish; check Keychain access");
        return false;
    }
    if (process.exitStatus() != QProcess::NormalExit || process.exitCode() != 0) {
        // Neither stdout nor stderr is safe to include in errors. A login
        // that isn't there, security's errSecItemNotFound, is no failure of
        // the Keychain: someone who never signed in has none.
        constexpr int itemNotFound = 44;
        if (process.exitStatus() != QProcess::NormalExit || process.exitCode() != itemNotFound) {
            qWarning().noquote() << "macOS Keychain operation failed exit=" + QString::number(process.exitCode());
        }
        *error = failure;
        return false;
    }
    return true;
}
#elif !defined(Q_OS_WIN)
namespace {

constexpr int keyringTimeoutMs = 3000;

// The Secret Service API's Secret struct, (oayays).
struct KeyringSecret {
    QDBusObjectPath session;
    QByteArray parameters;
    QByteArray value;
    QString contentType;
};

QDBusArgument &operator<<(QDBusArgument &argument, const KeyringSecret &secret)
{
    argument.beginStructure();
    argument << secret.session << secret.parameters << secret.value << secret.contentType;
    argument.endStructure();
    return argument;
}

const QDBusArgument &operator>>(const QDBusArgument &argument, KeyringSecret &secret)
{
    argument.beginStructure();
    argument >> secret.session >> secret.parameters >> secret.value >> secret.contentType;
    argument.endStructure();
    return argument;
}

QDBusMessage callKeyring(const QString &path, const QString &interface, const QString &method,
                         const QVariantList &arguments)
{
    QDBusMessage message = QDBusMessage::createMethodCall(QStringLiteral("org.freedesktop.secrets"), path,
                                                          QStringLiteral("org.freedesktop.Secret.") + interface, method);
    message.setArguments(arguments);
    return QDBusConnection::sessionBus().call(message, QDBus::Block, keyringTimeoutMs);
}

QDBusMessage callKeyring(const QString &method, const QVariantList &arguments)
{
    return callKeyring(QStringLiteral("/org/freedesktop/secrets"), QStringLiteral("Service"), method, arguments);
}

// The entry, unlocked, or empty without one. A keyring that asks for a
// password to unlock reads as having none.
QString keyringItem(const QByteArray &service, const QByteArray &account)
{
    qDBusRegisterMetaType<QMap<QString, QString>>();
    qDBusRegisterMetaType<KeyringSecret>();
    const QMap<QString, QString> attributes{{QStringLiteral("service"), QString::fromUtf8(service)},
                                            {QStringLiteral("username"), QString::fromUtf8(account)}};
    const QVariantList found = callKeyring(QStringLiteral("SearchItems"), {QVariant::fromValue(attributes)}).arguments();
    if (found.size() != 2) return {};
    const auto unlocked = qdbus_cast<QList<QDBusObjectPath>>(found.at(0));
    if (!unlocked.isEmpty()) return unlocked.first().path();
    const auto locked = qdbus_cast<QList<QDBusObjectPath>>(found.at(1));
    if (locked.isEmpty()) return {};
    const QDBusMessage opened =
        callKeyring(QStringLiteral("Unlock"), {QVariant::fromValue(QList<QDBusObjectPath>{locked.first()})});
    const auto items = qdbus_cast<QList<QDBusObjectPath>>(opened.arguments().value(0));
    return items.isEmpty() ? QString() : items.first().path();
}

QDBusObjectPath keyringSession()
{
    return callKeyring(QStringLiteral("OpenSession"),
                       {QStringLiteral("plain"), QVariant::fromValue(QDBusVariant(QString()))})
        .arguments().value(1).value<QDBusObjectPath>();
}

} // namespace
#endif

QByteArray readNativeCredential([[maybe_unused]] const QByteArray &service, [[maybe_unused]] const QByteArray &account,
                                QString *error)
{
#ifdef Q_OS_MACOS
    // QProcess normalizes argv to NFD on macOS. Stdin preserves the exact
    // service/account bytes, and security retains its partition across builds.
    const QByteArray command = keychainCommand("find-generic-password", service, account, "-w", error);
    if (command.isEmpty()) return {};
    QProcess process;
    process.start(QStringLiteral("/usr/bin/security"), {QStringLiteral("-i")});
    process.write(command);
    process.closeWriteChannel();
    if (!finishKeychainTool(process,
                            QStringLiteral("Speecher can't read the saved login. Unlock your Keychain or sign in again."),
                            error)) return {};
    QByteArray bytes = process.readAllStandardOutput();
    if (bytes.endsWith('\n')) bytes.chop(1);
    // security prints non-printable bytes as hex. A JSON object cannot itself
    // consist solely of hex digits, so decoding is unambiguous here.
    const QByteArray decoded = QByteArray::fromHex(bytes);
    if (!bytes.isEmpty() && decoded.toHex() == bytes.toLower()) bytes = decoded;
    return bytes;
#elif defined(Q_OS_WIN)
    const QString target = QString::fromUtf8(account + '.' + service);
    PCREDENTIALW credential = nullptr;
    if (!CredReadW(reinterpret_cast<LPCWSTR>(target.utf16()), CRED_TYPE_GENERIC, 0, &credential)) {
        *error = QStringLiteral("Could not read Windows Credential Manager login (%1); sign in with codex login")
                     .arg(GetLastError());
        return {};
    }
    // Rust keyring's set_password stores UTF-16LE without a terminating NUL.
    QStringDecoder decoder(QStringDecoder::Utf16LE, QStringConverter::Flag::Stateless);
    const QString value = decoder(QByteArrayView(reinterpret_cast<const char *>(credential->CredentialBlob),
                                                credential->CredentialBlobSize));
    const bool invalid = credential->CredentialBlobSize % 2 != 0 || decoder.hasError();
    CredFree(credential);
    if (invalid) {
        *error = QStringLiteral("Windows Credential Manager login contains invalid UTF-16");
        return {};
    }
    return value.toUtf8();
#else
    const QString item = keyringItem(service, account);
    const QByteArray bytes = item.isEmpty() ? QByteArray()
        : qdbus_cast<KeyringSecret>(callKeyring(item, QStringLiteral("Item"), QStringLiteral("GetSecret"),
                                         {QVariant::fromValue(keyringSession())}).arguments().value(0)).value;
    if (bytes.isEmpty()) {
        *error = QStringLiteral("Speecher can't read the saved login. Unlock your keyring or sign in again.");
    }
    return bytes;
#endif
}

bool canWriteNativeCredential([[maybe_unused]] const QByteArray &service, [[maybe_unused]] const QByteArray &account,
                              [[maybe_unused]] const QByteArray &bytes, [[maybe_unused]] QString *error)
{
#ifdef Q_OS_MACOS
    return !keychainCommand("add-generic-password -U", service, account, "-X " + bytes.toHex(), error).isEmpty();
#elif defined(Q_OS_WIN)
    if (QString::fromUtf8(bytes).size() * sizeof(ushort) > CRED_MAX_CREDENTIAL_BLOB_SIZE) {
        *error = QStringLiteral("Windows Credential Manager login is too large for automatic refresh; run codex login");
        return false;
    }
    return true;
#else
    return true;
#endif
}

bool writeNativeCredential([[maybe_unused]] const QByteArray &service, [[maybe_unused]] const QByteArray &account,
                           [[maybe_unused]] const QByteArray &bytes, QString *error)
{
#ifdef Q_OS_MACOS
    const QByteArray command = keychainCommand("add-generic-password -U", service, account, "-X " + bytes.toHex(), error);
    if (command.isEmpty()) return false;
    SecKeychainItemRef item = nullptr;
    const OSStatus status = SecKeychainFindGenericPassword(nullptr, service.size(), service.constData(),
        account.size(), account.constData(), nullptr, nullptr, &item);
    if (item) CFRelease(item);
    if (status != errSecSuccess) {
        *error = QStringLiteral("Could not find macOS Keychain login for refresh (%1)").arg(status);
        return false;
    }
    // Only security carries apple-tool:. Native or osascript writes change
    // the partition and break the owning CLI's next read. Keep secrets on
    // stdin and send one command only, so EOF retains that command's status.
    // security's interactive reader takes 4096 bytes at most; past 4032,
    // Claude Code passes the entry as arguments, and so does this.
    const bool fitsStdin = command.size() <= 4032;
    QProcess process;
    process.start(QStringLiteral("/usr/bin/security"),
                  fitsStdin ? QStringList{QStringLiteral("-i")}
                            : QStringList{QStringLiteral("add-generic-password"), QStringLiteral("-U"),
                                          QStringLiteral("-a"), QString::fromUtf8(account), QStringLiteral("-s"),
                                          QString::fromUtf8(service), QStringLiteral("-X"),
                                          QString::fromLatin1(bytes.toHex())});
    if (fitsStdin) process.write(command);
    process.closeWriteChannel();
    return finishKeychainTool(process,
                              QStringLiteral("Speecher can't save the refreshed login. Unlock your Keychain, then try again."),
                              error);
#elif defined(Q_OS_WIN)
    if (!canWriteNativeCredential(service, account, bytes, error)) return false;
    const QString target = QString::fromUtf8(account + '.' + service);
    PCREDENTIALW credential = nullptr;
    if (!CredReadW(reinterpret_cast<LPCWSTR>(target.utf16()), CRED_TYPE_GENERIC, 0, &credential)) {
        *error = QStringLiteral("Could not find Windows Credential Manager login for refresh (%1)").arg(GetLastError());
        return false;
    }
    const QString value = QString::fromUtf8(bytes);
    // Windows is little-endian; retain the existing credential's metadata.
    credential->CredentialBlob = reinterpret_cast<LPBYTE>(const_cast<ushort *>(value.utf16()));
    credential->CredentialBlobSize = static_cast<DWORD>(value.size() * sizeof(ushort));
    const bool saved = CredWriteW(credential, 0);
    const DWORD status = saved ? ERROR_SUCCESS : GetLastError();
    CredFree(credential);
    if (!saved) *error = QStringLiteral("Could not save refreshed Windows Credential Manager login (%1)").arg(status);
    return saved;
#else
    const QString item = keyringItem(service, account);
    const KeyringSecret secret{keyringSession(), {}, bytes, QStringLiteral("text/plain")};
    const bool saved = !item.isEmpty()
        && callKeyring(item, QStringLiteral("Item"), QStringLiteral("SetSecret"), {QVariant::fromValue(secret)}).type()
            == QDBusMessage::ReplyMessage;
    if (!saved) *error = QStringLiteral("Speecher can't save the refreshed login. Unlock your keyring, then try again.");
    return saved;
#endif
}

void removeNativeCredential([[maybe_unused]] const QByteArray &service, [[maybe_unused]] const QByteArray &account)
{
#ifdef Q_OS_MACOS
    QString error;
    const QByteArray command = keychainCommand("delete-generic-password", service, account, {}, &error);
    if (command.isEmpty()) return;
    QProcess process;
    process.start(QStringLiteral("/usr/bin/security"), {QStringLiteral("-i")});
    process.write(command);
    process.closeWriteChannel();
    finishKeychainTool(process, {}, &error);
#endif
}

} // namespace speecher
