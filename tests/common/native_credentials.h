#pragma once

#include "core/settings/SettingsCodecs.h"
#include "providers/NativeCredentialStorage.h"

#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QProcess>
#include <QTemporaryDir>

#include <memory>
#include <utility>

#ifdef Q_OS_MACOS
#include <Security/Security.h>
#include <QUuid>
#include <cstdlib>
#elif defined(Q_OS_WIN)
#include <windows.h>
#include <wincred.h>
#else
#include <QDBusArgument>
#include <QDBusInterface>
#include <QDBusMetaType>
#include <QDBusObjectPath>
#include <QDBusReply>
#include <cstdlib>
#endif

namespace speecher::test {

#ifdef Q_OS_MACOS
// A unique account ensures these tests never query a user's Claude login.
class DummyClaudeKeychain {
public:
    DummyClaudeKeychain(QByteArray config = {}, QByteArray serviceName = "Claude Code-credentials",
                        QByteArray accountName = "speecher-test-" + QUuid::createUuid().toByteArray(QUuid::WithoutBraces))
        : previousUser(qgetenv("USER")), previousConfig(qgetenv("CLAUDE_CONFIG_DIR")),
          account(std::move(accountName)),
          service(std::move(serviceName))
    {
        qputenv("USER", account);
        config.isEmpty() ? qunsetenv("CLAUDE_CONFIG_DIR") : qputenv("CLAUDE_CONFIG_DIR", config);
    }
    ~DummyClaudeKeychain()
    {
        SecKeychainItemRef item = nullptr;
        if (SecKeychainFindGenericPassword(nullptr, service.size(), service.constData(),
                                          account.size(), account.constData(), nullptr, nullptr, &item) == errSecSuccess) {
            SecKeychainItemDelete(item);
            CFRelease(item);
        }
        previousUser.isNull() ? qunsetenv("USER") : qputenv("USER", previousUser);
        previousConfig.isNull() ? qunsetenv("CLAUDE_CONFIG_DIR") : qputenv("CLAUDE_CONFIG_DIR", previousConfig);
    }
    static QByteArray quoted(QByteArray value)
    {
        value.replace("\\", "\\\\");
        value.replace("\"", "\\\"");
        return '\"' + value + '\"';
    }
    bool write(const QByteArray &bytes)
    {
        SecKeychainItemRef item = nullptr;
        const OSStatus found = SecKeychainFindGenericPassword(nullptr, service.size(), service.constData(),
                                                              account.size(), account.constData(), nullptr, nullptr, &item);
        if (found == errSecSuccess) {
            CFRelease(item);
            QString error;
            return writeNativeCredential(service, account, bytes, &error);
        }
        // Match Claude Code: only the Apple security tool is trusted to decrypt,
        // and its apple-tool partition owns the item. A native Speecher read
        // would prompt here even with an unchanged designated requirement.
        QProcess process;
        const QByteArray command = "add-generic-password -s " + quoted(service) + " -a " + quoted(account)
            + " -X " + bytes.toHex() + " -T /usr/bin/security\n";
        if (command.size() < 4096) {
            process.start(QStringLiteral("/usr/bin/security"), {QStringLiteral("-i")});
            process.write(command);
        } else {
            // Large dummy documents need argv; hex is ASCII and cannot be
            // normalized by QProcess. These fixtures use ASCII identities.
            process.start(QStringLiteral("/usr/bin/security"),
                          {QStringLiteral("add-generic-password"), QStringLiteral("-s"),
                           QString::fromUtf8(service), QStringLiteral("-a"), QString::fromUtf8(account),
                           QStringLiteral("-X"), QString::fromLatin1(bytes.toHex()), QStringLiteral("-T"),
                           QStringLiteral("/usr/bin/security")});
        }
        process.closeWriteChannel();
        if (!process.waitForFinished(4000)) {
            process.kill();
            process.waitForFinished(1000);
            return false;
        }
        return process.exitStatus() == QProcess::NormalExit && process.exitCode() == 0;
    }
    QByteArray read() const
    {
        QProcess process;
        process.start(QStringLiteral("/usr/bin/security"), {QStringLiteral("-i")});
        process.write("find-generic-password -s " + quoted(service) + " -a " + quoted(account) + " -w\n");
        process.closeWriteChannel();
        if (!process.waitForFinished(4000)) {
            process.kill();
            process.waitForFinished(1000);
            return {};
        }
        if (process.exitStatus() != QProcess::NormalExit || process.exitCode() != 0) return {};
        QByteArray bytes = process.readAllStandardOutput();
        if (bytes.endsWith('\n')) bytes.chop(1);
        const QByteArray decoded = QByteArray::fromHex(bytes);
        if (!bytes.isEmpty() && decoded.toHex() == bytes.toLower()) bytes = decoded;
        return bytes;
    }
    QString path() const { return defaultClaudeCredentialsPath(); }
    QByteArray previousUser, previousConfig, account;
    const QByteArray service;
};
#endif

#ifdef Q_OS_LINUX
// An entry's secret as the Secret Service API passes it, (oayays).
struct DummySecret {
    QDBusObjectPath session;
    QByteArray parameters, value;
    QString contentType;
};
inline QDBusArgument &operator<<(QDBusArgument &argument, const DummySecret &secret)
{
    argument.beginStructure();
    argument << secret.session << secret.parameters << secret.value << secret.contentType;
    argument.endStructure();
    return argument;
}
inline const QDBusArgument &operator>>(const QDBusArgument &argument, DummySecret &secret)
{
    argument.beginStructure();
    argument >> secret.session >> secret.parameters >> secret.value >> secret.contentType;
    argument.endStructure();
    return argument;
}
#endif

// Independent dummy entry, as Codex's Rust keyring writes it. No test ever
// reads the user's Codex home. On Linux it needs a run with a keyring of its
// own (tests/keyring/with_session_keyring.sh).
class DummyCodexNative {
public:
    DummyCodexNative()
        : oldHome(qgetenv("CODEX_HOME")), oldPath(qgetenv("SPEECHER_TEST_CODEX_AUTH_PATH"))
    {
        const QString home = directory.filePath(QStringLiteral("codex-é"));
        QDir().mkpath(home);
        qputenv("CODEX_HOME", QFile::encodeName(home));
        qunsetenv("SPEECHER_TEST_CODEX_AUTH_PATH");
        useStore("keyring");
#ifdef Q_OS_WIN
        // This fresh directory has no links. Rust canonicalize's spelling is
        // the absolute native path with the verbatim prefix, unlike Qt's path.
        const QByteArray canonical = (QStringLiteral("\\\\?\\") + QDir::toNativeSeparators(QFileInfo(home).absoluteFilePath())).toUtf8();
#else
        // Independent POSIX path bytes, as used by Rust's canonicalize. Qt's
        // canonicalFilePath would normalize this Unicode name and hide a bug.
        char *resolved = realpath(qgetenv("CODEX_HOME").constData(), nullptr);
        const QByteArray canonical = resolved ? QByteArray(resolved) : qgetenv("CODEX_HOME");
        free(resolved);
#endif
        account = "cli|" + QCryptographicHash::hash(canonical, QCryptographicHash::Sha256).toHex().left(16);
#ifdef Q_OS_MACOS
        keychain = std::make_unique<DummyClaudeKeychain>(QByteArray{}, QByteArray("Codex Auth"), account);
#endif
    }
    ~DummyCodexNative()
    {
        remove();
        oldHome.isNull() ? qunsetenv("CODEX_HOME") : qputenv("CODEX_HOME", oldHome);
        oldPath.isNull() ? qunsetenv("SPEECHER_TEST_CODEX_AUTH_PATH") : qputenv("SPEECHER_TEST_CODEX_AUTH_PATH", oldPath);
    }
    static bool available()
    {
#ifdef Q_OS_LINUX
        return qEnvironmentVariableIsSet("SPEECHER_TEST_PRIVATE_KEYRING");
#else
        return true;
#endif
    }
    // Where config.toml says Codex keeps its login, in the keyring itself
    // rather than encrypted beside it.
    void useStore(const QByteArray &store)
    {
        QFile config(QDir(qEnvironmentVariable("CODEX_HOME")).filePath(QStringLiteral("config.toml")));
        if (config.open(QIODevice::WriteOnly)) {
            config.write("cli_auth_credentials_store = \"" + store + "\"\n[features]\nsecret_auth_storage = false\n");
        }
    }
    bool write(const QByteArray &bytes)
    {
#ifdef Q_OS_MACOS
        return keychain->write(bytes);
#elif defined(Q_OS_LINUX)
        qDBusRegisterMetaType<DummySecret>();
        qDBusRegisterMetaType<QMap<QString, QString>>();
        QDBusInterface service(secrets, QStringLiteral("/org/freedesktop/secrets"), secretInterface + QStringLiteral("Service"));
        const auto session = service.call(QStringLiteral("OpenSession"), QStringLiteral("plain"),
                                          QVariant::fromValue(QDBusVariant(QString()))).arguments().value(1).value<QDBusObjectPath>();
        const QMap<QString, QString> attributes{{QStringLiteral("service"), QStringLiteral("Codex Auth")},
                                                {QStringLiteral("username"), QString::fromUtf8(account)},
                                                {QStringLiteral("target"), QStringLiteral("default")},
                                                {QStringLiteral("application"), QStringLiteral("rust-keyring")}};
        const QVariantMap properties{{secretInterface + QStringLiteral("Item.Label"), QStringLiteral("dummy")},
                                     {secretInterface + QStringLiteral("Item.Attributes"), QVariant::fromValue(attributes)}};
        QDBusInterface collection(secrets, QStringLiteral("/org/freedesktop/secrets/aliases/default"),
                                  secretInterface + QStringLiteral("Collection"));
        const QDBusReply<QDBusObjectPath> created =
            collection.call(QStringLiteral("CreateItem"), properties,
                            QVariant::fromValue(DummySecret{session, {}, bytes, QStringLiteral("text/plain")}), true);
        item = created.value().path();
        return created.isValid() && item.size() > 1;
#else
        QString target = QString::fromUtf8(account) + QStringLiteral(".Codex Auth");
        QString username = QString::fromUtf8(account);
        const QString password = QString::fromUtf8(bytes);
        CREDENTIALW credential{};
        credential.Type = CRED_TYPE_GENERIC;
        credential.TargetName = reinterpret_cast<LPWSTR>(target.data());
        credential.UserName = reinterpret_cast<LPWSTR>(username.data());
        credential.Persist = CRED_PERSIST_LOCAL_MACHINE;
        credential.CredentialBlobSize = static_cast<DWORD>(password.size() * sizeof(wchar_t));
        credential.CredentialBlob = reinterpret_cast<LPBYTE>(const_cast<ushort *>(password.utf16()));
        return CredWriteW(&credential, 0);
#endif
    }
    void remove()
    {
#ifdef Q_OS_MACOS
        SecKeychainItemRef item = nullptr;
        if (SecKeychainFindGenericPassword(nullptr, 10, "Codex Auth", account.size(), account.constData(),
                                          nullptr, nullptr, &item) == errSecSuccess) {
            SecKeychainItemDelete(item);
            CFRelease(item);
        }
#elif defined(Q_OS_LINUX)
        if (!item.isEmpty()) {
            QDBusInterface(secrets, std::exchange(item, {}), secretInterface + QStringLiteral("Item")).call(QStringLiteral("Delete"));
        }
#else
        const QString target = QString::fromUtf8(account) + QStringLiteral(".Codex Auth");
        CredDeleteW(reinterpret_cast<LPCWSTR>(target.utf16()), CRED_TYPE_GENERIC, 0);
#endif
    }
    QString authPath() const { return QDir(qEnvironmentVariable("CODEX_HOME")).filePath(QStringLiteral("auth.json")); }
    QTemporaryDir directory;
    QByteArray oldHome, oldPath, account;
#ifdef Q_OS_MACOS
    std::unique_ptr<DummyClaudeKeychain> keychain;
#elif defined(Q_OS_LINUX)
    const QString secrets = QStringLiteral("org.freedesktop.secrets");
    const QString secretInterface = QStringLiteral("org.freedesktop.Secret.");
    QString item;
#endif
};

} // namespace speecher::test
