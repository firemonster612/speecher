#include "common/test_prelude.h"
#include <QScopeGuard>
#include "common/test_http.h"
#include "common/test_auth.h"
#include "core/SettingsStore.h"
#include "core/AppSettings.h"
#include "core/ChatGptProfile.h"
#include "providers/ProviderSignIn.h"
#include "providers/SignInCheck.h"
#include "providers/ClaudeCredentialStorage.h"
#include "providers/NativeCredentialStorage.h"
#include "providers/CodexCredentialStorage.h"
#include "providers/ClaudeSpeechTranscriber.h"
#include "providers/CodexSpeechTranscriber.h"
#include "providers/OpenAiTranscriptRefiner.h"
#include <QCryptographicHash>
#include <QProcess>

#ifdef Q_OS_MACOS
#include <Security/Security.h>
#include <QUuid>
#include <cstdlib>
#elif defined(Q_OS_WIN)
#include <windows.h>
#include <wincred.h>
#endif

using namespace speecher::test;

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

#if defined(Q_OS_MACOS) || defined(Q_OS_WIN)
// Independent dummy entry, using the target and UTF-16 password format of
// Codex's Rust keyring. No test ever reads the user's Codex home.
class DummyCodexNative {
public:
    DummyCodexNative()
        : oldHome(qgetenv("CODEX_HOME")), oldPath(qgetenv("SPEECHER_TEST_CODEX_AUTH_PATH"))
    {
        const QString home = directory.filePath(QStringLiteral("codex-é"));
        QDir().mkpath(home);
        qputenv("CODEX_HOME", QFile::encodeName(home));
        qunsetenv("SPEECHER_TEST_CODEX_AUTH_PATH");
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
    bool write(const QByteArray &bytes)
    {
#ifdef Q_OS_MACOS
        return keychain->write(bytes);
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
#endif
};
#endif

class ProviderAuthTests : public QObject {
    Q_OBJECT

private slots:
#ifdef Q_OS_MACOS
    void claudeKeychainReadAndRefreshPreserveBytes()
    {
        Boolean interactionAllowed = true;
        QCOMPARE(SecKeychainGetUserInteractionAllowed(&interactionAllowed), errSecSuccess);
        QCOMPARE(SecKeychainSetUserInteractionAllowed(false), errSecSuccess);
        const auto restoreInteraction = qScopeGuard([&] {
            SecKeychainSetUserInteractionAllowed(interactionAllowed);
        });
        DummyClaudeKeychain keychain({}, "Claude Code-credentials",
            "speecher-test-\"quoted\\ café " + QUuid::createUuid().toByteArray(QUuid::WithoutBraces));
        const QByteArray initial = " {\"token\":\"dummy quoted \\\" token\"} \n\n";
        QVERIFY(keychain.write(initial));
        const auto nativeReadStatus = [&] {
            UInt32 length = 0;
            void *data = nullptr;
            const OSStatus status = SecKeychainFindGenericPassword(nullptr,
                keychain.service.size(), keychain.service.constData(),
                keychain.account.size(), keychain.account.constData(), &length, &data, nullptr);
            if (data) SecKeychainItemFreeContent(nullptr, data);
            return status;
        };
        const OSStatus denied = nativeReadStatus();
        QVERIFY(denied == errSecAuthFailed || denied == errSecInteractionNotAllowed);
        ClaudeCredentialStorage storage(keychain.path());
        QString error;
        QCOMPARE(storage.read(&error), initial);
        QVERIFY2(error.isEmpty(), qPrintable(error));
        const QByteArray rotated = " {\"token\":\"dummy rotated " + QByteArray(100, 'x') + "\",\"unknown\":\"café 🎙\"} \n";
        QVERIFY2(storage.write(rotated, &error), qPrintable(error));
        QCOMPARE(storage.read(&error), rotated);
        QCOMPARE(keychain.read(), rotated);
        // Refresh must not grant the calling build access or replace the item.
        QCOMPARE(nativeReadStatus(), denied);

        SecKeychainItemRef item = nullptr;
        QCOMPARE(SecKeychainFindGenericPassword(nullptr, keychain.service.size(), keychain.service.constData(),
                                                keychain.account.size(), keychain.account.constData(),
                                                nullptr, nullptr, &item), errSecSuccess);
        QCOMPARE(SecKeychainItemDelete(item), errSecSuccess);
        CFRelease(item);
        QVERIFY(storage.read(&error).isEmpty());
        QVERIFY(!error.isEmpty());
        QVERIFY(!error.contains(QStringLiteral("dummy")));
        QVERIFY(!storage.write(rotated, &error));
    }

    void keychainWriteRejectsCommandControlCharacters()
    {
        for (const char control : {'\0', '\r', '\n'}) {
            QString error;
            QVERIFY(!canWriteNativeCredential("Codex Auth", QByteArray("cli|dummy") + control, "{}", &error));
            QVERIFY(!error.isEmpty());
        }
    }

    void claudeKeychainLargeLoginRejectsRefreshBeforeNetwork()
    {
        DummyClaudeKeychain keychain;
        const QDateTime expired = QDateTime::currentDateTimeUtc().addSecs(-60);
        const QByteArray document = QJsonDocument(QJsonObject{
            {QStringLiteral("padding"), QString(6000, QLatin1Char('x'))},
            {QStringLiteral("claudeAiOauth"), QJsonObject{
                {QStringLiteral("accessToken"), QStringLiteral("dummy-expired")},
                {QStringLiteral("refreshToken"), QStringLiteral("dummy-refresh")},
                {QStringLiteral("expiresAt"), double(expired.toMSecsSinceEpoch())}
            }}
        }).toJson();
        QVERIFY(keychain.write(document));
        QString error;
        const ClaudeCredentialStorage storage(keychain.path());
        QCOMPARE(storage.read(&error), document);
        QVERIFY(!storage.write(document, &error));
        error.clear();
        QCOMPARE(storage.read(&error), document);

        QTcpServer server;
        QVERIFY(server.listen(QHostAddress::LocalHost));
        int requests = 0;
        connect(&server, &QTcpServer::newConnection, this, [&] {
            QTcpSocket *socket = server.nextPendingConnection();
            readHttpRequest(socket, 1000);
            ++requests;
            socket->write("HTTP/1.1 400 Bad Request\r\nContent-Length: 2\r\nConnection: close\r\n\r\n{}");
            socket->flush();
        });
        const QByteArray previousUrl = qgetenv("SPEECHER_TEST_CLAUDE_TOKEN_URL");
        const auto restore = qScopeGuard([&] {
            previousUrl.isNull() ? qunsetenv("SPEECHER_TEST_CLAUDE_TOKEN_URL")
                                 : qputenv("SPEECHER_TEST_CLAUDE_TOKEN_URL", previousUrl);
        });
        qputenv("SPEECHER_TEST_CLAUDE_TOKEN_URL", QStringLiteral("http://127.0.0.1:%1/token").arg(server.serverPort()).toUtf8());
        const ClaudeCredentialResult auth = ClaudeCredentials::load(keychain.path(), true);
        QVERIFY(!auth.ok);
        QCOMPARE(requests, 0);
        QVERIFY2(auth.error.contains(QStringLiteral("too large")), qPrintable(auth.error));
        QVERIFY(auth.error.contains(QStringLiteral("claude")));
    }

    void codexMacKeychainRejectsRefreshBeforeNetwork()
    {
        DummyCodexNative native;
        const QByteArray document = QJsonDocument(QJsonObject{
            {QStringLiteral("auth_mode"), QStringLiteral("chatgpt")},
            {QStringLiteral("tokens"), QJsonObject{
                {QStringLiteral("access_token"), jwtWithExpiry(QDateTime::currentDateTimeUtc().addSecs(-60))},
                {QStringLiteral("refresh_token"), QStringLiteral("dummy-refresh")}
            }}
        }).toJson();
        QVERIFY(native.write(document));
        const CodexCredentialStorage storage;
        QString error;
        QVERIFY(!storage.write(document, &error));
        error.clear();
        QCOMPARE(storage.read(&error), document);

        QTcpServer server;
        QVERIFY(server.listen(QHostAddress::LocalHost));
        int requests = 0;
        connect(&server, &QTcpServer::newConnection, this, [&] {
            QTcpSocket *socket = server.nextPendingConnection();
            readHttpRequest(socket, 1000);
            ++requests;
            socket->write("HTTP/1.1 400 Bad Request\r\nContent-Length: 2\r\nConnection: close\r\n\r\n{}");
            socket->flush();
        });
        const QByteArray previousUrl = qgetenv("SPEECHER_CODEX_TOKEN_URL");
        const auto restore = qScopeGuard([&] {
            previousUrl.isNull() ? qunsetenv("SPEECHER_CODEX_TOKEN_URL") : qputenv("SPEECHER_CODEX_TOKEN_URL", previousUrl);
        });
        qputenv("SPEECHER_CODEX_TOKEN_URL", QStringLiteral("http://127.0.0.1:%1/token").arg(server.serverPort()).toUtf8());
        const OpenAiAuth auth = OpenAiAuthProvider(nullptr, OpenAiAuthMode::CodexOauth).resolve();
        QVERIFY(!auth.ok);
        QCOMPARE(requests, 0);
        QVERIFY2(auth.status.contains(QStringLiteral("codex login")), qPrintable(auth.status));
        QCOMPARE(storage.read(&error), document);
    }

    void claudeCredentialsReadKeychainThroughSecurity_data()
    {
        QTest::addColumn<QByteArray>("config");
        QTest::addColumn<QByteArray>("service");
        QTest::newRow("default") << QByteArray{} << QByteArray("Claude Code-credentials");
        QTest::newRow("custom config") << QByteArray("/tmp/speecher-claude-test-config")
                                     << QByteArray("Claude Code-credentials-d27569d7");
    }

    void claudeCredentialsReadKeychainThroughSecurity()
    {
        QFETCH(QByteArray, config);
        QFETCH(QByteArray, service);
        DummyClaudeKeychain keychain(config, service);
        QVERIFY(keychain.write(QJsonDocument(QJsonObject{
            {QStringLiteral("claudeAiOauth"), QJsonObject{
                {QStringLiteral("accessToken"), QStringLiteral("dummy-keychain-token")},
                {QStringLiteral("expiresAt"), double(QDateTime::currentMSecsSinceEpoch() + 3600000)}
            }}
        }).toJson()));
        const auto result = ClaudeCredentials::load(keychain.path());
        QVERIFY2(result.ok, qPrintable(result.error));
        QCOMPARE(result.accessToken, QStringLiteral("dummy-keychain-token"));
        // A ~/.claude path stored before the default followed
        // CLAUDE_CONFIG_DIR still names this sign-in.
        QCOMPARE(ClaudeCredentials::load(QDir::homePath() + QStringLiteral("/.claude/.credentials.json")).accessToken,
                 QStringLiteral("dummy-keychain-token"));
        QTemporaryDir directory;
        const QString explicitPath = directory.filePath(QStringLiteral("credentials.json"));
        QVERIFY(writeJsonCredentials(explicitPath, QStringLiteral("explicit-file-token"),
                                     QDateTime::currentDateTimeUtc().addSecs(3600)));
        QCOMPARE(ClaudeCredentials::load(explicitPath).accessToken, QStringLiteral("explicit-file-token"));
    }
#endif

    void claudeCredentialsParse()
    {
        QTemporaryDir dir;
        const QString path = dir.filePath(QStringLiteral("credentials.json"));
        QFile file(path);
        QVERIFY(file.open(QIODevice::WriteOnly));
        QJsonObject oauth{
            {QStringLiteral("accessToken"), QStringLiteral("secret-token")},
            {QStringLiteral("refreshToken"), QStringLiteral("refresh-token")},
            {QStringLiteral("expiresAt"), double(QDateTime::currentDateTimeUtc().addDays(1).toSecsSinceEpoch())},
            {QStringLiteral("subscriptionType"), QStringLiteral("pro")},
            {QStringLiteral("rateLimitTier"), QStringLiteral("tier")},
        };
        file.write(QJsonDocument(QJsonObject{{QStringLiteral("claudeAiOauth"), oauth}}).toJson());
        file.close();

        const ClaudeCredentialResult result = ClaudeCredentials::load(path);
        QVERIFY(result.ok);
        QCOMPARE(result.accessToken, QStringLiteral("secret-token"));
        QVERIFY(!result.error.contains(QStringLiteral("secret-token")));
    }

    void claudeCredentialsExpired()
    {
        QTemporaryDir dir;
        const QString path = dir.filePath(QStringLiteral("credentials.json"));
        QVERIFY(writeJsonCredentials(path,
                                     QStringLiteral("secret-token"),
                                     QDateTime::currentDateTimeUtc().addSecs(-60)));
        QVERIFY(ClaudeCredentials::requiresRefresh(path));
        const ClaudeCredentialResult result = ClaudeCredentials::load(path);
        QVERIFY(!result.ok);
        QVERIFY(result.error.contains(QStringLiteral("claude")));
    }

    void claudeCredentialsOauthRefresh_data()
    {
        QTest::addColumn<bool>("nativeKeychain");
        QTest::addColumn<bool>("nearLimit");
        QTest::newRow("file") << false << false;
#ifdef Q_OS_MACOS
        QTest::newRow("keychain") << true << false;
        QTest::newRow("keychain-compact") << true << true;
#endif
    }

    void claudeCredentialsOauthRefresh()
    {
        QFETCH(bool, nativeKeychain);
        QFETCH(bool, nearLimit);
#ifdef Q_OS_MACOS
        std::unique_ptr<DummyClaudeKeychain> keychain;
        if (nativeKeychain) keychain = std::make_unique<DummyClaudeKeychain>();
#else
        Q_UNUSED(nativeKeychain);
#endif
        QTemporaryDir dir;
        const QString credentialsPath = dir.filePath(QStringLiteral("credentials.json"));
        QFile credentialsFile(credentialsPath);
        QVERIFY(credentialsFile.open(QIODevice::WriteOnly));
        QJsonObject initialRoot{
            {QStringLiteral("unrelated"), true},
            {QStringLiteral("claudeAiOauth"), QJsonObject{
                {QStringLiteral("accessToken"), QStringLiteral("expired-token")},
                {QStringLiteral("refreshToken"), QStringLiteral("old-refresh-token")},
                {QStringLiteral("expiresAt"), double(QDateTime::currentDateTimeUtc().addSecs(-60).toMSecsSinceEpoch())},
                {QStringLiteral("scopes"), QJsonArray{QStringLiteral("user:profile"), QStringLiteral("user:inference")}},
                {QStringLiteral("subscriptionType"), QStringLiteral("pro")}
            }}
        };
        if (nearLimit) initialRoot.insert(QStringLiteral("padding"), QString(1700, QLatin1Char('x')));
        credentialsFile.write(QJsonDocument(initialRoot).toJson());
        credentialsFile.close();

        QString loadPath = credentialsPath;
#ifdef Q_OS_MACOS
        if (keychain) {
            QFile initial(credentialsPath);
            QVERIFY(initial.open(QIODevice::ReadOnly));
            QVERIFY(keychain->write(initial.readAll()));
            loadPath = keychain->path();
            if (nearLimit) {
                const ClaudeCredentialStorage storage(loadPath);
                QString error;
                QVERIFY(storage.canWrite(QJsonDocument(initialRoot).toJson(QJsonDocument::Compact), &error));
                QVERIFY(!storage.canWrite(QJsonDocument(initialRoot).toJson(), &error));
            }
        }
#endif
        QVERIFY(ClaudeCredentials::requiresRefresh(loadPath));

        QTcpServer server;
        QVERIFY(server.listen(QHostAddress::LocalHost));
        qputenv("SPEECHER_TEST_CLAUDE_TOKEN_URL",
                QStringLiteral("http://127.0.0.1:%1/token").arg(server.serverPort()).toUtf8());
        const auto cleanup = qScopeGuard([] {
            qunsetenv("SPEECHER_TEST_CLAUDE_TOKEN_URL");
        });

        auto refresh = std::async(std::launch::async, [&] {
            return ClaudeCredentials::load(loadPath, true);
        });
        QTRY_VERIFY_WITH_TIMEOUT(server.hasPendingConnections(), 1000);
        QTcpSocket *socket = server.nextPendingConnection();
        QVERIFY(socket);
        const QByteArray request = readHttpRequest(socket, 1000);
        const int headerEnd = request.indexOf("\r\n\r\n");
        QVERIFY2(headerEnd >= 0, request.constData());
        QCOMPARE(request.left(request.indexOf('\n')).trimmed(), QByteArrayLiteral("POST /token HTTP/1.1"));
        QVERIFY(request.left(headerEnd).toLower().contains(QByteArrayLiteral("content-type: application/json")));
        // Qt's unset-UA default ("Mozilla/5.0") is rejected by the token
        // endpoint's bot rules with a 429; the request must identify as the
        // native CLI's HTTP client.
        QVERIFY2(request.left(headerEnd).toLower().contains(QByteArrayLiteral("user-agent: axios/1.15.2")),
                 request.left(headerEnd).constData());
        QVERIFY2(request.left(headerEnd).toLower().contains(QByteArrayLiteral("accept: application/json, text/plain, */*")),
                 request.left(headerEnd).constData());

        const int contentLength = httpContentLength(request.left(headerEnd));
        const QJsonObject body = QJsonDocument::fromJson(request.mid(headerEnd + 4, contentLength)).object();
        QCOMPARE(body.value(QStringLiteral("grant_type")).toString(), QStringLiteral("refresh_token"));
        QCOMPARE(body.value(QStringLiteral("refresh_token")).toString(), QStringLiteral("old-refresh-token"));
        QCOMPARE(body.value(QStringLiteral("client_id")).toString(),
                 QStringLiteral("9d1c250a-e61b-44d9-88ed-5944d1962f5e"));
        QCOMPARE(body.value(QStringLiteral("scope")).toString(),
                 QStringLiteral("user:profile user:inference"));

#ifdef Q_OS_MACOS
        // A changed environment during the HTTP round trip must not redirect
        // refreshed credentials into another account or service.
        if (keychain) {
            qputenv("USER", keychain->account + "-changed");
            qputenv("CLAUDE_CONFIG_DIR", "/dummy/changed-during-refresh");
        }
#endif
        const QByteArray responseBody = QJsonDocument(QJsonObject{
                                                          {QStringLiteral("access_token"), QStringLiteral("refreshed-token")},
                                                          {QStringLiteral("refresh_token"), QStringLiteral("rotated-refresh-token")},
                                                          {QStringLiteral("expires_in"), 3600},
                                                          {QStringLiteral("scope"),
                                                           QStringLiteral("user:profile user:inference")},
                                                      })
                                            .toJson(QJsonDocument::Compact);
        socket->write(QByteArrayLiteral("HTTP/1.1 200 OK\r\nContent-Type: application/json\r\nContent-Length: ")
                      + QByteArray::number(responseBody.size())
                      + QByteArrayLiteral("\r\nConnection: close\r\n\r\n")
                      + responseBody);
        QVERIFY(socket->waitForBytesWritten(1000));
        socket->disconnectFromHost();

        const ClaudeCredentialResult result = refresh.get();
        QVERIFY2(result.ok, qPrintable(result.error));
        QCOMPARE(result.accessToken, QStringLiteral("refreshed-token"));
        QCOMPARE(result.refreshToken, QStringLiteral("rotated-refresh-token"));
        QVERIFY(result.expiresAt > QDateTime::currentDateTimeUtc().addSecs(3500));

        QVERIFY(credentialsFile.open(QIODevice::ReadOnly));
        QByteArray savedBytes = credentialsFile.readAll();
#ifdef Q_OS_MACOS
        if (keychain) savedBytes = keychain->read();
#endif
        const QJsonObject saved = QJsonDocument::fromJson(savedBytes).object();
        QVERIFY(saved.value(QStringLiteral("unrelated")).toBool());
        const QJsonObject savedOauth = saved.value(QStringLiteral("claudeAiOauth")).toObject();
        QCOMPARE(savedOauth.value(QStringLiteral("accessToken")).toString(), QStringLiteral("refreshed-token"));
        QCOMPARE(savedOauth.value(QStringLiteral("refreshToken")).toString(), QStringLiteral("rotated-refresh-token"));
        QCOMPARE(savedOauth.value(QStringLiteral("subscriptionType")).toString(), QStringLiteral("pro"));
    }

    void claudeCredentialsOauthRefreshFailureIsSanitized()
    {
        QTemporaryDir dir;
        const QString credentialsPath = dir.filePath(QStringLiteral("credentials.json"));
        QFile credentialsFile(credentialsPath);
        QVERIFY(credentialsFile.open(QIODevice::WriteOnly));
        credentialsFile.write(QJsonDocument(QJsonObject{
                                                {QStringLiteral("claudeAiOauth"),
                                                 QJsonObject{
                                                     {QStringLiteral("accessToken"), QStringLiteral("expired-token")},
                                                     {QStringLiteral("refreshToken"), QStringLiteral("secret-refresh-token")},
                                                     {QStringLiteral("expiresAt"),
                                                      double(QDateTime::currentDateTimeUtc().addSecs(-60).toMSecsSinceEpoch())},
                                                 }},
                                            })
                                  .toJson());
        credentialsFile.close();

        QTcpServer server;
        QVERIFY(server.listen(QHostAddress::LocalHost));
        qputenv("SPEECHER_TEST_CLAUDE_TOKEN_URL",
                QStringLiteral("http://127.0.0.1:%1/token").arg(server.serverPort()).toUtf8());
        const auto cleanup = qScopeGuard([] {
            qunsetenv("SPEECHER_TEST_CLAUDE_TOKEN_URL");
        });

        auto refresh = std::async(std::launch::async, [&] {
            return ClaudeCredentials::load(credentialsPath, true);
        });
        QTRY_VERIFY_WITH_TIMEOUT(server.hasPendingConnections(), 1000);
        QTcpSocket *socket = server.nextPendingConnection();
        QVERIFY(socket);
        readHttpRequest(socket, 1000);
        const QByteArray responseBody = QByteArrayLiteral(
            "{\"error\":\"invalid_grant\",\"error_description\":\"secret-refresh-token was rejected\"}");
        socket->write(QByteArrayLiteral("HTTP/1.1 400 Bad Request\r\nContent-Type: application/json\r\nContent-Length: ")
                      + QByteArray::number(responseBody.size())
                      + QByteArrayLiteral("\r\nConnection: close\r\n\r\n")
                      + responseBody);
        QVERIFY(socket->waitForBytesWritten(1000));
        socket->disconnectFromHost();

        const ClaudeCredentialResult result = refresh.get();
        QVERIFY(!result.ok);
        QVERIFY(result.error.contains(QStringLiteral("/login")));
        QVERIFY(!result.error.contains(QStringLiteral("secret-refresh-token")));
    }

    void claudeCredentialsRefreshDoesNotOverwriteNewerLogin_data()
    {
        QTest::addColumn<bool>("nativeKeychain");
        QTest::newRow("file") << false;
#ifdef Q_OS_MACOS
        QTest::newRow("keychain") << true;
#endif
    }

    void claudeCredentialsRefreshDoesNotOverwriteNewerLogin()
    {
        QFETCH(bool, nativeKeychain);
#ifdef Q_OS_MACOS
        std::unique_ptr<DummyClaudeKeychain> keychain;
        if (nativeKeychain) keychain = std::make_unique<DummyClaudeKeychain>();
#else
        Q_UNUSED(nativeKeychain);
#endif
        QTemporaryDir dir;
        const QString credentialsPath = dir.filePath(QStringLiteral("credentials.json"));
        QVERIFY(writeJsonCredentials(credentialsPath,
                                     QStringLiteral("expired-token"),
                                     QDateTime::currentDateTimeUtc().addSecs(-60),
                                     QStringLiteral("old-refresh-token")));

        QString loadPath = credentialsPath;
#ifdef Q_OS_MACOS
        if (keychain) {
            QFile initial(credentialsPath);
            QVERIFY(initial.open(QIODevice::ReadOnly));
            QVERIFY(keychain->write(initial.readAll()));
            loadPath = keychain->path();
        }
#endif
        QVERIFY(ClaudeCredentials::requiresRefresh(loadPath));

        QTcpServer server;
        QVERIFY(server.listen(QHostAddress::LocalHost));
        qputenv("SPEECHER_TEST_CLAUDE_TOKEN_URL",
                QStringLiteral("http://127.0.0.1:%1/token").arg(server.serverPort()).toUtf8());
        const auto cleanup = qScopeGuard([] {
            qunsetenv("SPEECHER_TEST_CLAUDE_TOKEN_URL");
        });

        auto refresh = std::async(std::launch::async, [&] {
            return ClaudeCredentials::load(loadPath, true);
        });
        QTRY_VERIFY_WITH_TIMEOUT(server.hasPendingConnections(), 1000);
        QTcpSocket *socket = server.nextPendingConnection();
        QVERIFY(socket);
        readHttpRequest(socket, 1000);
        const bool lockWasHeld = QFileInfo::exists(credentialsPath + QStringLiteral(".lock"));

        QVERIFY(writeJsonCredentials(credentialsPath,
                                     QStringLiteral("newer-token"),
                                     QDateTime::currentDateTimeUtc().addSecs(3600),
                                     QStringLiteral("newer-refresh-token")));
#ifdef Q_OS_MACOS
        if (keychain) {
            QFile newer(credentialsPath);
            QVERIFY(newer.open(QIODevice::ReadOnly));
            QVERIFY(keychain->write(newer.readAll()));
        }
#endif
        const QByteArray responseBody = QByteArrayLiteral(
            R"({"access_token":"stale-refreshed-token","refresh_token":"stale-rotated-token","expires_in":3600})");
        socket->write(QByteArrayLiteral(
                          "HTTP/1.1 200 OK\r\nContent-Type: application/json\r\nContent-Length: ")
                      + QByteArray::number(responseBody.size())
                      + QByteArrayLiteral("\r\nConnection: close\r\n\r\n")
                      + responseBody);
        QVERIFY(socket->waitForBytesWritten(1000));
        socket->disconnectFromHost();

        const ClaudeCredentialResult result = refresh.get();
        if (!nativeKeychain) QVERIFY(lockWasHeld);
        QVERIFY(!result.ok);
        QVERIFY(result.error.contains(QStringLiteral("changed during refresh")));

        const ClaudeCredentialResult saved = ClaudeCredentials::load(loadPath);
        QVERIFY(saved.ok);
        QCOMPARE(saved.accessToken, QStringLiteral("newer-token"));
        QCOMPARE(saved.refreshToken, QStringLiteral("newer-refresh-token"));
    }

    void claudeInstalledVersion()
    {
        const QString version = ClaudeCredentials::installedVersion();
        if (!version.isEmpty()) {
            QVERIFY(QRegularExpression(QStringLiteral("^\\d+\\.\\d+\\.\\d+")).match(version).hasMatch());
        }
    }

    void claudeInstalledVersionIsCachedUntilExecutableChanges()
    {
#ifdef Q_OS_WIN
        QSKIP("This test uses a POSIX shell script as the fake Claude executable");
#else
        QTemporaryDir dir;
        const QString countPath = dir.filePath(QStringLiteral("version-count"));
        const QString fakeClaude = writeFakeClaudeScript(
            dir.filePath(QStringLiteral("claude-fake")),
            QStringLiteral("printf x >> \"$SPEECHER_TEST_VERSION_COUNT\"\nprintf '1.2.3\\n'\n"));
        QVERIFY(!fakeClaude.isEmpty());

        qputenv("SPEECHER_TEST_CLAUDE_EXECUTABLE", QFile::encodeName(fakeClaude));
        qputenv("SPEECHER_TEST_VERSION_COUNT", QFile::encodeName(countPath));
        const auto cleanup = qScopeGuard([] {
            qunsetenv("SPEECHER_TEST_CLAUDE_EXECUTABLE");
            qunsetenv("SPEECHER_TEST_VERSION_COUNT");
        });

        QCOMPARE(ClaudeCredentials::installedVersion(), QStringLiteral("1.2.3"));
        QCOMPARE(ClaudeCredentials::installedVersion(), QStringLiteral("1.2.3"));
        QFile count(countPath);
        QVERIFY(count.open(QIODevice::ReadOnly));
        QCOMPARE(count.readAll(), QByteArrayLiteral("x"));
        count.close();

        QFile executable(fakeClaude);
        QVERIFY(executable.open(QIODevice::ReadWrite));
        QVERIFY(executable.setFileTime(QDateTime::currentDateTimeUtc().addSecs(5),
                                       QFileDevice::FileModificationTime));
        executable.close();

        QCOMPARE(ClaudeCredentials::installedVersion(), QStringLiteral("1.2.3"));
        QVERIFY(count.open(QIODevice::ReadOnly));
        QCOMPARE(count.readAll(), QByteArrayLiteral("xx"));
#endif
    }

    void codexUsesHomeAndIsolatesExplicitTestPath()
    {
        QTemporaryDir dir;
        QTemporaryDir isolatedHome;
        // Populate the default location with a dummy so older implementations
        // cannot reach a real login while this test proves CODEX_HOME support.
        QVERIFY(writeCodexAuth(isolatedHome.path(), QStringLiteral("default-token")));
        QVERIFY(writeCodexAuth(dir.path(), QStringLiteral("home-token")));
        const QByteArray oldUserHome = qgetenv("HOME");
        const QByteArray oldUserProfile = qgetenv("USERPROFILE");
        const QByteArray oldHome = qgetenv("CODEX_HOME");
        const QByteArray oldTestPath = qgetenv("SPEECHER_TEST_CODEX_AUTH_PATH");
        const auto cleanup = qScopeGuard([&] {
            oldUserHome.isNull() ? qunsetenv("HOME") : qputenv("HOME", oldUserHome);
            oldUserProfile.isNull() ? qunsetenv("USERPROFILE") : qputenv("USERPROFILE", oldUserProfile);
            oldHome.isNull() ? qunsetenv("CODEX_HOME") : qputenv("CODEX_HOME", oldHome);
            oldTestPath.isNull() ? qunsetenv("SPEECHER_TEST_CODEX_AUTH_PATH")
                                 : qputenv("SPEECHER_TEST_CODEX_AUTH_PATH", oldTestPath);
        });
        qputenv("HOME", QFile::encodeName(isolatedHome.path()));
        qputenv("USERPROFILE", QFile::encodeName(isolatedHome.path()));
        qputenv("CODEX_HOME", QFile::encodeName(dir.filePath(QStringLiteral(".codex"))));
        qunsetenv("SPEECHER_TEST_CODEX_AUTH_PATH");
        OpenAiAuthProvider provider(nullptr, OpenAiAuthMode::CodexOauth);
        QVERIFY(provider.resolve(false).bearerToken == QStringLiteral("home-token"));
        qputenv("SPEECHER_TEST_CODEX_AUTH_PATH", QFile::encodeName(dir.filePath(QStringLiteral("missing.json"))));
        QVERIFY(!provider.resolve(false).ok);
#ifndef Q_OS_WIN
        // On Windows qputenv(empty) unsets the variable instead.
        qputenv("SPEECHER_TEST_CODEX_AUTH_PATH", QByteArray{});
        QVERIFY(!provider.resolve(false).ok);
#endif
    }

#if defined(Q_OS_MACOS) || defined(Q_OS_WIN)
    void codexNativeLoginAndFilePrecedence()
    {
        DummyCodexNative native;
        const QByteArray root = R"({"auth_mode":"chatgpt","OPENAI_API_KEY":"sk-native-key","tokens":{"access_token":"native-é-🎙","account_id":"native-account"}})";
        QVERIFY(native.write(root));
        OpenAiAuthProvider oauth(nullptr, OpenAiAuthMode::CodexOauth);
        QVERIFY(oauth.resolve(false).bearerToken == QStringLiteral("native-é-🎙"));
        OpenAiAuthProvider key(nullptr, OpenAiAuthMode::CodexApiKey);
        QVERIFY(key.resolve(false).bearerToken == QStringLiteral("sk-native-key"));

        // Explicit test paths cannot use the native entry, even when absent.
        qputenv("SPEECHER_TEST_CODEX_AUTH_PATH", QFile::encodeName(native.directory.filePath(QStringLiteral("missing"))));
        QVERIFY(!key.resolve(false).ok);
        qunsetenv("SPEECHER_TEST_CODEX_AUTH_PATH");

        QFile file(native.authPath());
        QVERIFY(file.open(QIODevice::WriteOnly));
        file.write(R"({"OPENAI_API_KEY":"sk-file-key"})");
        file.close();
        QVERIFY(key.resolve(false).bearerToken == QStringLiteral("sk-file-key"));
        // A malformed existing file does not quietly choose the native login.
        QVERIFY(file.open(QIODevice::WriteOnly | QIODevice::Truncate));
        file.write("invalid JSON");
        file.close();
        QVERIFY(!key.resolve(false).ok);
        QVERIFY(file.remove());
        QVERIFY(key.resolve(false).bearerToken == QStringLiteral("sk-native-key"));
    }
#endif

#ifdef Q_OS_WIN
    void windowsCredentialSizeUsesUtf16()
    {
        DummyCodexNative native;
        QVERIFY(native.write("{}"));
        const CodexCredentialStorage storage;
        const QByteArray unicode = QJsonDocument(QJsonObject{
            {QStringLiteral("value"), QString(1000, QChar(0x00e9))}
        }).toJson(QJsonDocument::Compact);
        QString error;
        QVERIFY(storage.canWrite(unicode, &error));
        QVERIFY2(storage.write(unicode, &error), qPrintable(error));
        QCOMPARE(storage.read(&error), unicode);
        const QByteArray oversized = QJsonDocument(QJsonObject{
            {QStringLiteral("value"), QString(1500, QLatin1Char('x'))}
        }).toJson(QJsonDocument::Compact);
        QVERIFY(!storage.canWrite(oversized, &error));
        QVERIFY(!storage.write(oversized, &error));
        error.clear();
        QCOMPARE(storage.read(&error), unicode);
    }
#endif

    void codexRefreshKeepsStoreAndConcurrentLogin_data()
    {
        QTest::addColumn<bool>("nativeStore");
        QTest::addColumn<QString>("concurrentChange");
        for (const QString &change : {QStringLiteral("none"), QStringLiteral("metadata"), QStringLiteral("login"), QStringLiteral("logout")}) {
            QTest::newRow(qPrintable(QStringLiteral("file-") + change)) << false << change;
#ifdef Q_OS_WIN
            QTest::newRow(qPrintable(QStringLiteral("native-") + change)) << true << change;
#endif
        }
    }

    void codexRefreshKeepsStoreAndConcurrentLogin()
    {
        QFETCH(bool, nativeStore);
        QFETCH(QString, concurrentChange);
        QTemporaryDir directory;
#if defined(Q_OS_MACOS) || defined(Q_OS_WIN)
        std::unique_ptr<DummyCodexNative> native;
        if (nativeStore) native = std::make_unique<DummyCodexNative>();
#else
        Q_UNUSED(nativeStore);
#endif
        const QByteArray previousPath = qgetenv("SPEECHER_TEST_CODEX_AUTH_PATH");
        const QByteArray previousUrl = qgetenv("SPEECHER_CODEX_TOKEN_URL");
        const auto restore = qScopeGuard([&] {
            previousPath.isNull() ? qunsetenv("SPEECHER_TEST_CODEX_AUTH_PATH") : qputenv("SPEECHER_TEST_CODEX_AUTH_PATH", previousPath);
            previousUrl.isNull() ? qunsetenv("SPEECHER_CODEX_TOKEN_URL") : qputenv("SPEECHER_CODEX_TOKEN_URL", previousUrl);
        });
        const QString path = directory.filePath(QStringLiteral("auth.json"));
        if (!nativeStore) qputenv("SPEECHER_TEST_CODEX_AUTH_PATH", QFile::encodeName(path));
        const auto write = [&](const QByteArray &bytes) {
#if defined(Q_OS_MACOS) || defined(Q_OS_WIN)
            if (native) return native->write(bytes);
#endif
            QFile file(path);
            return file.open(QIODevice::WriteOnly | QIODevice::Truncate) && file.write(bytes) == bytes.size();
        };
        const QJsonObject original{
            {QStringLiteral("auth_mode"), QStringLiteral("chatgpt")},
            {QStringLiteral("unknown"), QStringLiteral("preserved-é-🎙")},
            {QStringLiteral("tokens"), QJsonObject{
                {QStringLiteral("access_token"), jwtWithExpiry(QDateTime::currentDateTimeUtc().addSecs(-60))},
                {QStringLiteral("refresh_token"), QStringLiteral("old-refresh")},
                {QStringLiteral("account_id"), QStringLiteral("original-account")}
            }}
        };
        QVERIFY(write(QJsonDocument(original).toJson()));
        CodexCredentialStorage storage;
        QTcpServer server;
        QVERIFY(server.listen(QHostAddress::LocalHost));
        connect(&server, &QTcpServer::newConnection, this, [&] {
            QTcpSocket *socket = server.nextPendingConnection();
            readHttpRequest(socket, 1000);
            if (concurrentChange == QStringLiteral("login")) {
                QVERIFY(write(R"({"auth_mode":"chatgpt","tokens":{"access_token":"newer-login","account_id":"newer-account"}})"));
            } else if (concurrentChange == QStringLiteral("metadata")) {
                QJsonObject updated = original;
                updated.insert(QStringLiteral("unknown"), QStringLiteral("edited-during-refresh"));
                updated.insert(QStringLiteral("OPENAI_API_KEY"), QStringLiteral("sk-concurrent-edit"));
                QJsonObject tokens = updated.value(QStringLiteral("tokens")).toObject();
                tokens.insert(QStringLiteral("extra"), QStringLiteral("keep-me"));
                updated.insert(QStringLiteral("tokens"), tokens);
                QVERIFY(write(QJsonDocument(updated).toJson(QJsonDocument::Compact)));
            } else if (concurrentChange == QStringLiteral("logout")) {
#if defined(Q_OS_MACOS) || defined(Q_OS_WIN)
                if (native) native->remove();
                else
#endif
                    QVERIFY(QFile::remove(path));
            }
#if defined(Q_OS_MACOS) || defined(Q_OS_WIN)
            if (native) {
                // A file appearing during a native refresh cannot redirect its
                // rotated tokens or the result of this resolution.
                QFile file(native->authPath());
                QVERIFY(file.open(QIODevice::WriteOnly));
                file.write(R"({"tokens":{"access_token":"other-store"}})");
            }
#endif
            const QByteArray payload = R"({"access_token":"refreshed","refresh_token":"rotated"})";
            socket->write("HTTP/1.1 200 OK\r\nContent-Length: " + QByteArray::number(payload.size())
                          + "\r\nConnection: close\r\n\r\n" + payload);
            socket->flush();
        });
        qputenv("SPEECHER_CODEX_TOKEN_URL", QStringLiteral("http://127.0.0.1:%1/token").arg(server.serverPort()).toUtf8());
        const OpenAiAuth auth = OpenAiAuthProvider(nullptr, OpenAiAuthMode::CodexOauth).resolve();
        QString error;
        const QByteArray bytes = storage.read(&error);
        if (concurrentChange == QStringLiteral("logout")) {
            QVERIFY(!auth.ok);
            QVERIFY(bytes.isEmpty());
            QVERIFY(!error.isEmpty());
            return;
        }
        QVERIFY2(auth.ok, qPrintable(auth.status));
        if (concurrentChange == QStringLiteral("login")) {
            QVERIFY(auth.bearerToken == QStringLiteral("newer-login"));
            QCOMPARE(auth.accountId, QStringLiteral("newer-account"));
        } else {
            QVERIFY(auth.bearerToken == QStringLiteral("refreshed"));
            const QJsonObject saved = QJsonDocument::fromJson(bytes).object();
            QCOMPARE(saved.value(QStringLiteral("unknown")).toString(), concurrentChange == QStringLiteral("metadata")
                         ? QStringLiteral("edited-during-refresh") : QStringLiteral("preserved-é-🎙"));
            if (concurrentChange == QStringLiteral("metadata")) {
                QCOMPARE(saved.value(QStringLiteral("tokens")).toObject().value(QStringLiteral("extra")).toString(), QStringLiteral("keep-me"));
                QCOMPARE(saved.value(QStringLiteral("OPENAI_API_KEY")).toString(), QStringLiteral("sk-concurrent-edit"));
            }
            QCOMPARE(saved.value(QStringLiteral("tokens")).toObject().value(QStringLiteral("refresh_token")).toString(), QStringLiteral("rotated"));
        }
#if defined(Q_OS_MACOS) || defined(Q_OS_WIN)
        if (native) {
            QFile file(native->authPath());
            QVERIFY(file.open(QIODevice::ReadOnly));
            QCOMPARE(file.readAll(), QByteArray(R"({"tokens":{"access_token":"other-store"}})"));
        }
#endif
    }

    void codexOauthRefreshesExpiredToken()
    {
        QTemporaryDir dir;
        QVERIFY(writeCodexAuth(dir.path(), jwtWithExpiry(QDateTime::currentDateTimeUtc().addSecs(-60))));

        QTcpServer server;
        QVERIFY(server.listen(QHostAddress::LocalHost));
        QByteArray requestBody;
        connect(&server, &QTcpServer::newConnection, this, [&] {
            QTcpSocket *socket = server.nextPendingConnection();
            const QByteArray request = readHttpRequest(socket, 1000);
            requestBody = request.mid(request.indexOf("\r\n\r\n") + 4);
            const QByteArray payload = QJsonDocument(QJsonObject{
                {QStringLiteral("access_token"), QStringLiteral("REFRESHED_TOKEN")},
                {QStringLiteral("refresh_token"), QStringLiteral("rotated-codex-refresh")},
                {QStringLiteral("id_token"), QStringLiteral("new-id-token")},
                {QStringLiteral("expires_in"), QStringLiteral("7200")},
            }).toJson(QJsonDocument::Compact);
            socket->write("HTTP/1.1 200 OK\r\nContent-Type: application/json\r\nContent-Length: "
                          + QByteArray::number(payload.size()) + "\r\nConnection: close\r\n\r\n" + payload);
            socket->flush();
        });

        qputenv("SPEECHER_TEST_CODEX_AUTH_PATH",
                QFile::encodeName(dir.filePath(QStringLiteral(".codex/auth.json"))));
        qputenv("SPEECHER_CODEX_TOKEN_URL",
                QStringLiteral("http://127.0.0.1:%1/oauth/token").arg(server.serverPort()).toUtf8());
        const auto cleanup = qScopeGuard([] {
            qunsetenv("SPEECHER_TEST_CODEX_AUTH_PATH");
            qunsetenv("SPEECHER_CODEX_TOKEN_URL");
        });

        OpenAiAuthProvider provider(nullptr, OpenAiAuthMode::CodexOauth);
        QCOMPARE(provider.status().text, QStringLiteral("Codex OAuth token expired"));
        const OpenAiAuth auth = provider.resolve();
        QVERIFY2(auth.ok, qPrintable(auth.status));
        QCOMPARE(auth.bearerToken, QStringLiteral("REFRESHED_TOKEN"));
        QVERIFY(provider.status().ready);

        const QJsonObject body = QJsonDocument::fromJson(requestBody).object();
        QCOMPARE(body.value(QStringLiteral("grant_type")).toString(), QStringLiteral("refresh_token"));
        QCOMPARE(body.value(QStringLiteral("refresh_token")).toString(), QStringLiteral("codex-refresh-token"));
        QCOMPARE(body.value(QStringLiteral("client_id")).toString(), CliProxyCredentials::codexClientId());
        QCOMPARE(body.value(QStringLiteral("scope")).toString(), QStringLiteral("openid profile email"));

        // Rotated tokens land back in ~/.codex/auth.json.
        QFile file(dir.filePath(QStringLiteral(".codex/auth.json")));
        QVERIFY(file.open(QIODevice::ReadOnly));
        const QJsonObject tokens =
            QJsonDocument::fromJson(file.readAll()).object().value(QStringLiteral("tokens")).toObject();
        QCOMPARE(tokens.value(QStringLiteral("refresh_token")).toString(), QStringLiteral("rotated-codex-refresh"));
        QCOMPARE(tokens.value(QStringLiteral("id_token")).toString(), QStringLiteral("new-id-token"));
    }

    void codexOauthRefreshFailure()
    {
        QTemporaryDir dir;
        QVERIFY(writeCodexAuth(dir.path(), jwtWithExpiry(QDateTime::currentDateTimeUtc().addSecs(-60))));

        QTcpServer server;
        QVERIFY(server.listen(QHostAddress::LocalHost));
        connect(&server, &QTcpServer::newConnection, this, [&] {
            QTcpSocket *socket = server.nextPendingConnection();
            readHttpRequest(socket, 1000);
            const QByteArray payload = QByteArrayLiteral("{\"error\":{\"message\":\"invalid_grant\"}}");
            socket->write("HTTP/1.1 400 Bad Request\r\nContent-Type: application/json\r\nContent-Length: "
                          + QByteArray::number(payload.size()) + "\r\nConnection: close\r\n\r\n" + payload);
            socket->flush();
        });

        qputenv("SPEECHER_TEST_CODEX_AUTH_PATH",
                QFile::encodeName(dir.filePath(QStringLiteral(".codex/auth.json"))));
        qputenv("SPEECHER_CODEX_TOKEN_URL",
                QStringLiteral("http://127.0.0.1:%1/oauth/token").arg(server.serverPort()).toUtf8());
        const auto cleanup = qScopeGuard([] {
            qunsetenv("SPEECHER_TEST_CODEX_AUTH_PATH");
            qunsetenv("SPEECHER_CODEX_TOKEN_URL");
        });

        OpenAiAuthProvider provider(nullptr, OpenAiAuthMode::CodexOauth);
        const OpenAiAuth auth = provider.resolve();
        QVERIFY(!auth.ok);
        QVERIFY2(auth.status.contains(QStringLiteral("invalid_grant")), qPrintable(auth.status));
    }

    void automaticRefinementNeverRefreshesCodexCredentials()
    {
        QTemporaryDir dir;
        QVERIFY(writeCodexAuth(dir.path(), jwtWithExpiry(QDateTime::currentDateTimeUtc().addSecs(-60))));

        QTcpServer server;
        QVERIFY(server.listen(QHostAddress::LocalHost));
        int refreshRequests = 0;
        connect(&server, &QTcpServer::newConnection, this, [&] {
            QTcpSocket *socket = server.nextPendingConnection();
            readHttpRequest(socket, 1000);
            ++refreshRequests;
            const QByteArray payload = QByteArrayLiteral("{\"error\":\"invalid_grant\"}");
            socket->write("HTTP/1.1 400 Bad Request\r\nContent-Type: application/json\r\nContent-Length: "
                          + QByteArray::number(payload.size()) + "\r\nConnection: close\r\n\r\n" + payload);
            socket->flush();
        });

        const bool hadOpenAiKey = qEnvironmentVariableIsSet("OPENAI_API_KEY");
        const QByteArray oldOpenAiKey = qgetenv("OPENAI_API_KEY");
        qputenv("SPEECHER_TEST_CODEX_AUTH_PATH",
                QFile::encodeName(dir.filePath(QStringLiteral(".codex/auth.json"))));
        qputenv("SPEECHER_CODEX_TOKEN_URL",
                QStringLiteral("http://127.0.0.1:%1/oauth/token").arg(server.serverPort()).toUtf8());
        qunsetenv("OPENAI_API_KEY");
        const auto cleanup = qScopeGuard([hadOpenAiKey, oldOpenAiKey] {
            qunsetenv("SPEECHER_TEST_CODEX_AUTH_PATH");
            qunsetenv("SPEECHER_CODEX_TOKEN_URL");
            if (hadOpenAiKey) {
                qputenv("OPENAI_API_KEY", oldOpenAiKey);
            } else {
                qunsetenv("OPENAI_API_KEY");
            }
        });

        OpenAiAuthProvider provider(nullptr, OpenAiAuthMode::Auto);
        const OpenAiAuth auth = provider.resolve();
        QVERIFY(!auth.ok);
        QCOMPARE(refreshRequests, 0);
        AccountSettings legacy;
        legacy.openAiAuthMode = OpenAiAuthMode::CodexOauth;
        QVERIFY(!OpenAiAuthProvider::forRefinement(nullptr, legacy).resolve().ok);
        QCOMPARE(refreshRequests, 0);
    }

    void refreshFailureSaysWhy_data()
    {
        QTest::addColumn<QByteArray>("response");
        QTest::addColumn<ProviderFailureKind>("kind");
        QTest::addColumn<int>("httpStatus");
        QTest::newRow("invalid_grant") << QByteArray("400 Bad Request\r\n\r\n{\"error\":\"invalid_grant\"}")
                                       << ProviderFailureKind::Authentication << 400;
        QTest::newRow("503") << QByteArray("503 Service Unavailable\r\n\r\n{}") << ProviderFailureKind::Server << 503;
        QTest::newRow("no server") << QByteArray() << ProviderFailureKind::Network << 0;
    }

    // A rejected refresh is a rejected sign-in; one that could not reach the
    // token endpoint is not. Checked through each reader's preparation.
    void refreshFailureSaysWhy()
    {
        QFETCH(QByteArray, response);
        QFETCH(ProviderFailureKind, kind);
        QFETCH(int, httpStatus);
        QTcpServer server;
        QVERIFY(server.listen(QHostAddress::LocalHost));
        // With no response, port 1, where nothing listens: a port let go
        // could be taken by a server in another test process.
        const QByteArray tokenUrl =
            QStringLiteral("http://127.0.0.1:%1/token").arg(response.isEmpty() ? 1 : server.serverPort()).toUtf8();
        connect(&server, &QTcpServer::newConnection, this, [&server, response] {
            QTcpSocket *socket = server.nextPendingConnection();
            connect(socket, &QTcpSocket::readyRead, socket, [socket, response] {
                if (!hasWholeRequest(socket)) return;
                socket->readAll();
                socket->write("HTTP/1.1 " + response);
                socket->disconnectFromHost();
            });
        });
        qputenv("SPEECHER_TEST_CLAUDE_TOKEN_URL", tokenUrl);
        qputenv("SPEECHER_CLIPROXY_CODEX_TOKEN_URL", tokenUrl);
        const auto restoreEnv = qScopeGuard([] {
            qunsetenv("SPEECHER_TEST_CLAUDE_TOKEN_URL");
            qunsetenv("SPEECHER_CLIPROXY_CODEX_TOKEN_URL");
        });
        QTemporaryDir dir;
        const QDateTime expired = QDateTime::currentDateTimeUtc().addSecs(-60);

        AccountSettings accounts;
        accounts.claudeCredentialsPath = dir.filePath(QStringLiteral("credentials.json"));
        QFile credentials(accounts.claudeCredentialsPath);
        QVERIFY(credentials.open(QIODevice::WriteOnly));
        credentials.write(QJsonDocument(QJsonObject{{QStringLiteral("claudeAiOauth"), QJsonObject{
            {QStringLiteral("accessToken"), QStringLiteral("expired-token")},
            {QStringLiteral("refreshToken"), QStringLiteral("refresh-token")},
            {QStringLiteral("expiresAt"), double(expired.toMSecsSinceEpoch())},
        }}}).toJson());
        credentials.close();
        const std::optional<ProviderFailure> claude =
            ClaudeSpeechTranscriber().createPrepareJob({}, accounts)->run();
        QVERIFY(claude);
        QCOMPARE(claude->kind, kind);
        QCOMPARE(claude->httpStatus, httpStatus);

        accounts.chatGptSignIn = ChatGptSignIn::Cliproxy;
        accounts.cliproxyOauthDir = dir.path();
        QVERIFY(writeCliProxyAccount(dir.path(), QStringLiteral("codex-a@example.com.json"),
                                     QStringLiteral("codex"), QStringLiteral("stale-token"), expired));
        const std::optional<ProviderFailure> codex = CodexSpeechTranscriber().prepare({}, accounts);
        QVERIFY(codex);
        QCOMPARE(codex->kind, kind);
        QCOMPARE(codex->httpStatus, httpStatus);
    }

    void tokenEndpointThatNeverAnswersTimesOut()
    {
        QTcpServer server;
        QVERIFY(server.listen(QHostAddress::LocalHost));
        const OauthRefreshResult result = CliProxyCredentials::oauthRefresh(
            QStringLiteral("http://127.0.0.1:%1/token").arg(server.serverPort()),
            CliProxyCredentials::codexClientId(), QStringLiteral("refresh"), {}, 200);
        QVERIFY(!result.ok);
        QCOMPARE(result.kind, ProviderFailureKind::Timeout);
    }

    void missingSignInIsUnavailable()
    {
        QTemporaryDir dir;
        AccountSettings accounts;
        accounts.chatGptSignIn = ChatGptSignIn::Cliproxy;
        accounts.cliproxyOauthDir = dir.path();
        const std::optional<ProviderFailure> codex = CodexSpeechTranscriber().prepare({}, accounts);
        QVERIFY(codex);
        QCOMPARE(codex->kind, ProviderFailureKind::Unavailable);
    }

    // Two renewals of one account that overlap, as a recording's microphone
    // and system audio streams prepare together, share the first one's
    // result: the second waits out the first's token request, longer than a
    // second, instead of failing to lock the account.
    void overlappingCliproxyRenewalsShareOneRefresh()
    {
        QTcpServer server;
        QVERIFY(server.listen(QHostAddress::LocalHost));
        int requests = 0;
        connect(&server, &QTcpServer::newConnection, this, [&] {
            QTcpSocket *socket = server.nextPendingConnection();
            // Only this account's renewals count, not a stray connection
            // another test process on the machine makes to the port.
            if (readHttpRequest(socket, 1000).contains("refresh-stale-token")) {
                ++requests;
            }
            QTimer::singleShot(1500, socket, [socket] {
                const QByteArray payload = R"({"access_token":"fresh-token","expires_in":3600})";
                socket->write("HTTP/1.1 200 OK\r\nContent-Type: application/json\r\nContent-Length: "
                              + QByteArray::number(payload.size()) + "\r\nConnection: close\r\n\r\n" + payload);
                socket->flush();
            });
        });
        qputenv("SPEECHER_CLIPROXY_CODEX_TOKEN_URL",
                QStringLiteral("http://127.0.0.1:%1/token").arg(server.serverPort()).toUtf8());
        const auto restoreEnv = qScopeGuard([] { qunsetenv("SPEECHER_CLIPROXY_CODEX_TOKEN_URL"); });
        QTemporaryDir dir;
        QVERIFY(writeCliProxyAccount(dir.path(), QStringLiteral("codex-a@example.com.json"), QStringLiteral("codex"),
                                     QStringLiteral("stale-token"), QDateTime::currentDateTimeUtc().addSecs(-60)));

        CliProxyCredentialResult results[2];
        QList<QThread *> renewals;
        for (CliProxyCredentialResult &result : results) {
            renewals << QThread::create([&result, &dir] {
                result = CliProxyCredentials::loadWithRefresh(dir.path(), QStringLiteral("codex"), {});
            });
            renewals.last()->start();
        }
        QTRY_VERIFY_WITH_TIMEOUT(renewals.first()->isFinished() && renewals.last()->isFinished(), 15000);
        qDeleteAll(renewals);

        for (const CliProxyCredentialResult &result : results) {
            QVERIFY2(result.ok, qPrintable(result.error));
            QCOMPARE(result.accessToken, QStringLiteral("fresh-token"));
        }
        QCOMPARE(requests, 1);
    }

    void cliproxyExpiredAccountRefreshesAndRewritesFile()
    {
        QTcpServer server;
        QVERIFY(server.listen(QHostAddress::LocalHost));
        QByteArray requestHeaders;
        QByteArray requestBody;
        connect(&server, &QTcpServer::newConnection, this, [&] {
            QTcpSocket *socket = server.nextPendingConnection();
            const QByteArray request = readHttpRequest(socket, 1000);
            requestHeaders = request.left(request.indexOf("\r\n\r\n"));
            requestBody = request.mid(request.indexOf("\r\n\r\n") + 4);
            const QByteArray payload = QJsonDocument(QJsonObject{
                {QStringLiteral("access_token"), QStringLiteral("fresh-token")},
                {QStringLiteral("refresh_token"), QStringLiteral("rotated-refresh")},
                {QStringLiteral("expires_in"), 3600},
            }).toJson(QJsonDocument::Compact);
            socket->write("HTTP/1.1 200 OK\r\nContent-Type: application/json\r\nContent-Length: "
                          + QByteArray::number(payload.size()) + "\r\nConnection: close\r\n\r\n" + payload);
            socket->flush();
        });
        qputenv("SPEECHER_CLIPROXY_CLAUDE_TOKEN_URL",
                QStringLiteral("http://127.0.0.1:%1/v1/oauth/token").arg(server.serverPort()).toUtf8());
        const auto restoreEnv = qScopeGuard([] { qunsetenv("SPEECHER_CLIPROXY_CLAUDE_TOKEN_URL"); });

        QTemporaryDir dir;
        const QDateTime expired = QDateTime::currentDateTimeUtc().addSecs(-60);
        QVERIFY(writeCliProxyAccount(dir.path(), QStringLiteral("claude-a@example.com.json"),
                                     QStringLiteral("claude"), QStringLiteral("stale-token"), expired));
        QVERIFY(CliProxyCredentials::accountNeedsRefresh(dir.path(), QStringLiteral("claude"), {}));

        const CliProxyCredentialResult result =
            CliProxyCredentials::loadWithRefresh(dir.path(), QStringLiteral("claude"), {});
        QVERIFY2(result.ok, qPrintable(result.error));
        QCOMPARE(result.accessToken, QStringLiteral("fresh-token"));
        QVERIFY(requestBody.contains(QByteArrayLiteral("\"grant_type\":\"refresh_token\"")));
        QVERIFY2(requestHeaders.toLower().contains(QByteArrayLiteral("user-agent: axios/1.15.2")),
                 requestHeaders.constData());
        QVERIFY2(requestHeaders.toLower().contains(QByteArrayLiteral("accept: application/json, text/plain, */*")),
                 requestHeaders.constData());

        // Rotated tokens must be written back: refresh tokens rotate, and a
        // stale file would strand CLI Proxy API's copy of the account.
        QFile file(dir.path() + QStringLiteral("/claude-a@example.com.json"));
        QVERIFY(file.open(QIODevice::ReadOnly));
        const QJsonObject updated = QJsonDocument::fromJson(file.readAll()).object();
        QCOMPARE(updated.value(QStringLiteral("access_token")).toString(), QStringLiteral("fresh-token"));
        QCOMPARE(updated.value(QStringLiteral("refresh_token")).toString(), QStringLiteral("rotated-refresh"));
        for (const QString &field : {QStringLiteral("expired"), QStringLiteral("last_refresh")}) {
            const QString timestamp = updated.value(field).toString();
            QVERIFY2(QDateTime::fromString(timestamp, Qt::ISODate).isValid(), qPrintable(timestamp));
            QVERIFY2(QRegularExpression(QStringLiteral("(Z|[+-]\\d{2}:\\d{2})$"))
                         .match(timestamp)
                         .hasMatch(),
                     qPrintable(timestamp));
        }
        QVERIFY(!CliProxyCredentials::accountNeedsRefresh(dir.path(), QStringLiteral("claude"), {}));
    }

    void cliproxyAccountListing()
    {
        QTemporaryDir dir;
        const QDateTime valid = QDateTime::currentDateTimeUtc().addSecs(3600);
        QVERIFY(writeCliProxyAccount(dir.path(), QStringLiteral("claude-a@example.com.json"), QStringLiteral("claude"),
                                     QStringLiteral("claude-token-a"), valid));
        QVERIFY(writeCliProxyAccount(dir.path(), QStringLiteral("claude-b@example.com.json"), QStringLiteral("claude"),
                                     QStringLiteral("claude-token-b"), valid, true));
        QVERIFY(writeCliProxyAccount(dir.path(), QStringLiteral("codex-c@example.com.json"), QStringLiteral("codex"),
                                     QStringLiteral("codex-token-c"), valid));

        const QList<CliProxyAccount> accounts = CliProxyCredentials::listAccounts(dir.path(), QStringLiteral("claude"));
        QCOMPARE(accounts.size(), 2);
        QCOMPARE(accounts.first().fileName, QStringLiteral("claude-a@example.com.json"));
        QCOMPARE(accounts.first().label, QStringLiteral("a@example.com"));
        QVERIFY(!accounts.first().disabled);
        QVERIFY(accounts.last().disabled);
    }

    void cliproxyLoadResolvesAccounts()
    {
        QTemporaryDir dir;
        const QDateTime valid = QDateTime::currentDateTimeUtc().addSecs(3600);
        QVERIFY(writeCliProxyAccount(dir.path(), QStringLiteral("claude-a@example.com.json"), QStringLiteral("claude"),
                                     QStringLiteral("claude-token-a"), valid));
        QVERIFY(writeCliProxyAccount(dir.path(), QStringLiteral("claude-b@example.com.json"), QStringLiteral("claude"),
                                     QStringLiteral("claude-token-b"), valid));
        QVERIFY(writeCliProxyAccount(dir.path(), QStringLiteral("codex-c@example.com.json"), QStringLiteral("codex"),
                                     QStringLiteral("codex-token-c"), valid));

        const CliProxyCredentialResult ambiguous = CliProxyCredentials::load(dir.path(), QStringLiteral("claude"), QString());
        QVERIFY(!ambiguous.ok);
        QVERIFY(ambiguous.error.contains(QStringLiteral("Multiple")));

        const CliProxyCredentialResult selected =
            CliProxyCredentials::load(dir.path(), QStringLiteral("claude"), QStringLiteral("claude-b@example.com.json"));
        QVERIFY2(selected.ok, qPrintable(selected.error));
        QCOMPARE(selected.accessToken, QStringLiteral("claude-token-b"));

        const CliProxyCredentialResult single = CliProxyCredentials::load(dir.path(), QStringLiteral("codex"), QString());
        QVERIFY2(single.ok, qPrintable(single.error));
        QCOMPARE(single.accessToken, QStringLiteral("codex-token-c"));
        QCOMPARE(single.accountId, QStringLiteral("acct"));
    }

    void cliproxyLoadRejectsExpiredAndDisabled()
    {
        QTemporaryDir dir;
        QVERIFY(writeCliProxyAccount(dir.path(), QStringLiteral("claude-a@example.com.json"), QStringLiteral("claude"),
                                     QStringLiteral("old-token"), QDateTime::currentDateTimeUtc().addSecs(-60)));
        QVERIFY(writeCliProxyAccount(dir.path(), QStringLiteral("codex-c@example.com.json"), QStringLiteral("codex"),
                                     QStringLiteral("codex-token-c"), QDateTime::currentDateTimeUtc().addSecs(3600), true));

        const CliProxyCredentialResult expired = CliProxyCredentials::load(dir.path(), QStringLiteral("claude"), QString());
        QVERIFY(!expired.ok);
        QVERIFY(expired.error.contains(QStringLiteral("expired")));
        QVERIFY(!expired.error.contains(QStringLiteral("old-token")));

        const CliProxyCredentialResult disabled = CliProxyCredentials::load(dir.path(), QStringLiteral("codex"), QString());
        QVERIFY(!disabled.ok);
        QVERIFY(disabled.error.contains(QStringLiteral("disabled")));

        const CliProxyCredentialResult wrongType =
            CliProxyCredentials::load(dir.path(), QStringLiteral("codex"), QStringLiteral("claude-a@example.com.json"));
        QVERIFY(!wrongType.ok);
        QVERIFY(wrongType.error.contains(QStringLiteral("not a codex account")));

        QFile badExpiry(QDir(dir.path()).filePath(QStringLiteral("claude-bad@example.com.json")));
        QVERIFY(badExpiry.open(QIODevice::WriteOnly));
        badExpiry.write(QJsonDocument(QJsonObject{
                                          {QStringLiteral("type"), QStringLiteral("claude")},
                                          {QStringLiteral("access_token"), QStringLiteral("token")},
                                          {QStringLiteral("expired"), QStringLiteral("not-a-date")},
                                      })
                            .toJson());
        badExpiry.close();
        const CliProxyCredentialResult unparsable =
            CliProxyCredentials::load(dir.path(), QStringLiteral("claude"), QStringLiteral("claude-bad@example.com.json"));
        QVERIFY(!unparsable.ok);
        QVERIFY(unparsable.error.contains(QStringLiteral("expiry")));
    }

    void openAiAuthStatusSaysWhetherTheSignInIsReady()
    {
        const OpenAiAuthStatus missing = OpenAiAuthProvider(nullptr, OpenAiAuthMode::Settings).status();
        QCOMPARE(missing.text, QStringLiteral("Settings API key not found"));
        QVERIFY(!missing.ready);

        const OpenAiAuthStatus saved =
            OpenAiAuthProvider(nullptr, OpenAiAuthMode::Settings, {}, {}, QStringLiteral("sk-test"), {}).status();
        QCOMPARE(saved.text, QStringLiteral("Signed in"));
        QVERIFY(saved.ready);
    }

    void openAiAuthProviderCliproxyMode()
    {
        QTemporaryDir dir;
        QVERIFY(writeCliProxyAccount(dir.path(), QStringLiteral("codex-c@example.com.json"), QStringLiteral("codex"),
                                     QStringLiteral("codex-token-c"), QDateTime::currentDateTimeUtc().addSecs(3600)));

        OpenAiAuthProvider provider(nullptr, OpenAiAuthMode::Cliproxy, QString(), dir.path());
        const OpenAiAuth auth = provider.resolve();
        QVERIFY2(auth.ok, qPrintable(auth.status));
        QCOMPARE(auth.bearerToken, QStringLiteral("codex-token-c"));
        QVERIFY(auth.chatgptBackend);
        QCOMPARE(auth.endpointBase, QStringLiteral("https://chatgpt.com/backend-api/codex"));
        QCOMPARE(auth.accountId, QStringLiteral("acct"));
    }

    // Streaming reads the one ChatGPT sign-in: Speecher's own login in its
    // helper profile, the Codex CLI's, or a CLI Proxy API account. Cleanup's
    // API billing stays its own.
    void chatGptSignInChoosesTheStreamingLogin()
    {
        QTemporaryDir dir;
        const QString file = QStringLiteral("codex-a@example.com.json");
        QVERIFY(writeCliProxyAccount(dir.path(), file, QStringLiteral("codex"),
                                     QStringLiteral("proxy-token"), QDateTime::currentDateTimeUtc().addSecs(3600)));
        QVERIFY(writeCodexAuth(dir.path(), QStringLiteral("cli-token")));
        const QString profile = ChatGptProfile::path();
        QVERIFY(writeCodexAuth(profile, QStringLiteral("speecher-token")));
        QVERIFY(QFile::rename(profile + QStringLiteral("/.codex/auth.json"), profile + QStringLiteral("/auth.json")));
        const QByteArray oldPath = qgetenv("SPEECHER_TEST_CODEX_AUTH_PATH");
        const auto restore = qScopeGuard([&] {
            oldPath.isNull() ? qunsetenv("SPEECHER_TEST_CODEX_AUTH_PATH") : qputenv("SPEECHER_TEST_CODEX_AUTH_PATH", oldPath);
            QDir(profile).removeRecursively();
        });
        qputenv("SPEECHER_TEST_CODEX_AUTH_PATH", QFile::encodeName(dir.filePath(QStringLiteral(".codex/auth.json"))));

        AccountSettings accounts;
        accounts.openAiAuthMode = OpenAiAuthMode::Cliproxy;
        accounts.openAiCliproxyAccount = file;
        accounts.cliproxyOauthDir = dir.path();
        accounts.cliproxyBaseUrl = QStringLiteral("https://proxy.example");
        accounts.cliproxyApiKey = QStringLiteral("server-key");

        QCOMPARE(OpenAiAuthProvider::forChatGptSignIn(accounts).resolve().bearerToken, QStringLiteral("speecher-token"));
        accounts.chatGptSignIn = ChatGptSignIn::CodexCli;
        QCOMPARE(OpenAiAuthProvider::forChatGptSignIn(accounts).resolve().bearerToken, QStringLiteral("cli-token"));
        accounts.chatGptSignIn = ChatGptSignIn::Cliproxy;
        QCOMPARE(OpenAiAuthProvider::forChatGptSignIn(accounts).resolve().bearerToken, QStringLiteral("proxy-token"));
        QCOMPARE(OpenAiAuthProvider::forRefinement(nullptr, accounts).resolve().bearerToken,
                 QStringLiteral("server-key"));

        accounts.chatGptSignIn = ChatGptSignIn::Speecher;
        QVERIFY(QFile::remove(profile + QStringLiteral("/auth.json")));
        const OpenAiAuth signedOut = OpenAiAuthProvider::forChatGptSignIn(accounts).resolve();
        QVERIFY(!signedOut.ok);
        QCOMPARE(signedOut.status, QStringLiteral("Sign in to ChatGPT on Models to use your plan."));
    }

    // Whether a sign-in is due to renew is read where it is prepared, on the
    // worker. What the GUI thread asks answers from that read, never from the
    // credentials, which on macOS can mean the Keychain; files stand in for it
    // here. Without refresh tokens nothing renews.
    void theGuiThreadSeesASignInDueOnlyOnceAPreparationReadIt()
    {
        QTemporaryDir dir;
        const QByteArray oldCodexPath = qgetenv("SPEECHER_TEST_CODEX_AUTH_PATH");
        const auto restoreEnv = qScopeGuard([&oldCodexPath] {
            oldCodexPath.isNull() ? qunsetenv("SPEECHER_TEST_CODEX_AUTH_PATH")
                                  : qputenv("SPEECHER_TEST_CODEX_AUTH_PATH", oldCodexPath);
        });
        qputenv("SPEECHER_TEST_CODEX_AUTH_PATH", QFile::encodeName(dir.filePath(QStringLiteral("codex.json"))));
        AccountSettings accounts;
        accounts.chatGptSignIn = ChatGptSignIn::CodexCli;
        accounts.claudeCredentialsPath = dir.filePath(QStringLiteral("claude.json"));
        const auto writeSignIns = [&](const QDateTime &expiresAt) {
            QFile claude(accounts.claudeCredentialsPath);
            QFile codex(dir.filePath(QStringLiteral("codex.json")));
            QVERIFY(claude.open(QIODevice::WriteOnly | QIODevice::Truncate));
            QVERIFY(codex.open(QIODevice::WriteOnly | QIODevice::Truncate));
            claude.write(QJsonDocument(QJsonObject{{QStringLiteral("claudeAiOauth"),
                                                    QJsonObject{{QStringLiteral("accessToken"), QStringLiteral("token")},
                                                                {QStringLiteral("expiresAt"),
                                                                 double(expiresAt.toMSecsSinceEpoch())}}}})
                             .toJson());
            codex.write(QJsonDocument(QJsonObject{{QStringLiteral("auth_mode"), QStringLiteral("chatgpt")},
                                                  {QStringLiteral("tokens"),
                                                   QJsonObject{{QStringLiteral("access_token"),
                                                                jwtWithExpiry(expiresAt)}}}})
                            .toJson());
        };
        const SpeechSettings speech;
        ClaudeSpeechTranscriber claude;
        CodexSpeechTranscriber codex;
        OpenAiTranscriptRefiner openAi(nullptr);
        const auto prepareOnTheWorker = [&] {
            claude.createPrepareJob(speech, accounts)->run();
            codex.createPrepareJob(speech, accounts)->run();
        };
        const auto dueAsTheGuiThreadSees = [&] {
            return QList<bool>{claude.requiresRefresh(speech, accounts), codex.requiresRefresh(speech, accounts),
                               openAi.createRefreshJob({}, accounts)->showRefreshIndicator};
        };

        writeSignIns(QDateTime::currentDateTimeUtc().addSecs(3600));
        prepareOnTheWorker();
        writeSignIns(QDateTime::currentDateTimeUtc().addSecs(-60));
        QCOMPARE(dueAsTheGuiThreadSees(), QList<bool>(3, false));

        prepareOnTheWorker();
        QCOMPARE(dueAsTheGuiThreadSees(), (QList<bool>{true, true, false}));
    }

    void anthropicRefinerCliproxyPrepare()
    {
        QTemporaryDir dir;
        QVERIFY(writeCliProxyAccount(dir.path(), QStringLiteral("claude-a@example.com.json"), QStringLiteral("claude"),
                                     QStringLiteral("claude-token-a"), QDateTime::currentDateTimeUtc().addSecs(3600)));

        AnthropicTranscriptRefiner refiner;
        const RefinementSettings settings;
        AccountSettings accounts;
        accounts.anthropicAuthMode = AnthropicAuthMode::Cliproxy;
        accounts.cliproxyOauthDir = dir.path();
        QVERIFY(refiner.prepare(settings, accounts));
        QVERIFY(!ClaudeSpeechTranscriber().prepare({}, accounts));
    }

    // A renewal that fails leaves the sign-in due as last read, so the next
    // session renews again rather than open with the expired token.
    void aFailedCliproxyRenewalKeepsTheSignInDue()
    {
        qputenv("SPEECHER_CLIPROXY_CLAUDE_TOKEN_URL", "http://127.0.0.1:1/token");
        const auto restoreEnv = qScopeGuard([] { qunsetenv("SPEECHER_CLIPROXY_CLAUDE_TOKEN_URL"); });
        QTemporaryDir dir;
        QVERIFY(writeCliProxyAccount(dir.path(), QStringLiteral("claude-a@example.com.json"), QStringLiteral("claude"),
                                     QStringLiteral("stale-token"), QDateTime::currentDateTimeUtc().addSecs(-60)));

        ClaudeSpeechTranscriber speech;
        AccountSettings accounts;
        accounts.anthropicAuthMode = AnthropicAuthMode::Cliproxy;
        accounts.cliproxyOauthDir = dir.path();
        QVERIFY(speech.createPrepareJob({}, accounts)->run());
        QVERIFY(speech.requiresRefresh({}, accounts));
    }

    // So does an account turned away before any renewal, here a disabled one.
    void aCliproxyAccountThatFailsValidationKeepsTheSignInDue()
    {
        QTemporaryDir dir;
        QVERIFY(writeCliProxyAccount(dir.path(), QStringLiteral("claude-a@example.com.json"), QStringLiteral("claude"),
                                     QStringLiteral("stale-token"), QDateTime::currentDateTimeUtc().addSecs(-60), true));

        ClaudeSpeechTranscriber speech;
        AccountSettings accounts;
        accounts.anthropicAuthMode = AnthropicAuthMode::Cliproxy;
        accounts.cliproxyOauthDir = dir.path();
        QVERIFY(speech.createPrepareJob({}, accounts)->run());
        QVERIFY(speech.requiresRefresh({}, accounts));
    }

    // A picker keeps showing the account chosen even after its file is gone,
    // so the choice doesn't silently become "Choose…".
    void providerSignInKeepsAChosenAccountWhoseFileIsGone()
    {
        SettingsStore settings;
        settings.raw().clear();
        QTemporaryDir dir;
        settings.raw().setValue(QStringLiteral("cliproxy/oauthDir"), dir.path());
        const QDateTime valid = QDateTime::currentDateTimeUtc().addSecs(3600);
        QVERIFY(writeCliProxyAccount(dir.path(), QStringLiteral("codex-a@example.com.json"),
                                     QStringLiteral("codex"), QStringLiteral("token"), valid));
        QVERIFY(writeCliProxyAccount(dir.path(), QStringLiteral("codex-b@example.com.json"),
                                     QStringLiteral("codex"), QStringLiteral("token"),
                                     QDateTime::currentDateTimeUtc().addSecs(-60), true));
        ProviderSignIn signIn(settings);

        QList<CliProxyAccount> accounts = signIn.accounts(QStringLiteral("codex"));
        QCOMPARE(accounts.size(), 2);
        QCOMPARE(accounts.at(0).label, QStringLiteral("a@example.com"));
        QVERIFY(!accounts.at(0).expired && !accounts.at(0).disabled && !accounts.at(0).missing);
        QVERIFY(accounts.at(1).expired && accounts.at(1).disabled);

        settings.edit([](AppSettings &draft) {
            draft.accounts.openAiCliproxyAccount = QStringLiteral("codex-gone@example.com.json");
            return true;
        });
        accounts = signIn.accounts(QStringLiteral("codex"));
        QCOMPARE(accounts.size(), 3);
        QCOMPARE(accounts.last().fileName, QStringLiteral("codex-gone@example.com.json"));
        QVERIFY(accounts.last().missing);
        // The other type's choice is the Anthropic one.
        QVERIFY(signIn.accounts(QStringLiteral("claude")).isEmpty());
    }

    // What the Accounts page shows of each service, read without renewing.
    void signInChecksSayWhatEachServiceHas()
    {
        QTemporaryDir dir;
        AppSettings settings;
        AccountSettings &accounts = settings.accounts;
        accounts.cliproxyOauthDir = dir.path();
        accounts.anthropicAuthMode = AnthropicAuthMode::Cliproxy;
        accounts.openAiAuthMode = OpenAiAuthMode::Settings;

        SignInCheck cliproxy = checkSignIn(SignInService::CliProxy, settings, nullptr);
        QCOMPARE(cliproxy.state, SignInState::Missing);
        QCOMPARE(cliproxy.directory, dir.path());
        QCOMPARE(checkSignIn(SignInService::OpenAi, settings, nullptr).detail,
                 QStringLiteral("Settings API key not found"));

        // A file dictation would refuse is no sign-in, and says why.
        QFile tokenless(dir.filePath(QStringLiteral("claude-a@example.com.json")));
        QVERIFY(tokenless.open(QIODevice::WriteOnly));
        tokenless.write(R"({"type": "claude"})");
        tokenless.close();
        cliproxy = checkSignIn(SignInService::CliProxy, settings, nullptr);
        QCOMPARE(cliproxy.state, SignInState::Missing);
        QCOMPARE(cliproxy.detail, QStringLiteral("No access token in CLI Proxy API account claude-a@example.com.json"));
        QCOMPARE(CliProxyCredentials::listAccounts(dir.path(), QStringLiteral("claude")).value(0).problem, cliproxy.detail);

        // An expired token is expired, not missing: a refresh may renew it.
        QVERIFY(writeCliProxyAccount(dir.path(), QStringLiteral("claude-a@example.com.json"),
                                     QStringLiteral("claude"), QStringLiteral("token"),
                                     QDateTime::currentDateTimeUtc().addSecs(-60)));
        QCOMPARE(checkSignIn(SignInService::CliProxy, settings, nullptr).state, SignInState::Expired);
        const SignInCheck anthropic = checkSignIn(SignInService::Anthropic, settings, nullptr);
        QCOMPARE(anthropic.state, SignInState::Missing);
        QVERIFY2(anthropic.detail.contains(QStringLiteral("speech only")), qPrintable(anthropic.detail));

        QVERIFY(writeCliProxyAccount(dir.path(), QStringLiteral("claude-a@example.com.json"),
                                     QStringLiteral("claude"), QStringLiteral("token"),
                                     QDateTime::currentDateTimeUtc().addSecs(3600)));
        QCOMPARE(checkSignIn(SignInService::CliProxy, settings, nullptr).state, SignInState::SignedIn);
        QCOMPARE(checkSignIn(SignInService::Anthropic, settings, nullptr).state, SignInState::Missing);

        // Through a server, its key is the whole sign-in.
        accounts.cliproxyBaseUrl = QStringLiteral("http://127.0.0.1:8317");
        QCOMPARE(checkSignIn(SignInService::CliProxy, settings, nullptr).state, SignInState::Missing);
        accounts.cliproxyApiKey = QStringLiteral("server-key");
        cliproxy = checkSignIn(SignInService::CliProxy, settings, nullptr);
        QCOMPARE(cliproxy.state, SignInState::SignedIn);
        QCOMPARE(cliproxy.server, accounts.cliproxyBaseUrl);
        QVERIFY(!cliproxy.detail.contains(QStringLiteral("server-key")));

        QCOMPARE(checkSignIn(SignInService::Anthropic, settings, nullptr).state, SignInState::SignedIn);
    }

#ifdef Q_OS_UNIX
    void claudeCodeReportsItsOwnSignIn()
    {
        QTemporaryDir dir;
        const QString cli = dir.filePath(QStringLiteral("claude"));
        const QByteArray previous = qgetenv("SPEECHER_TEST_CLAUDE_EXECUTABLE");
        const auto restore = qScopeGuard([&] {
            previous.isNull() ? qunsetenv("SPEECHER_TEST_CLAUDE_EXECUTABLE")
                              : qputenv("SPEECHER_TEST_CLAUDE_EXECUTABLE", previous);
        });
        qputenv("SPEECHER_TEST_CLAUDE_EXECUTABLE", QFile::encodeName(cli));
        AppSettings settings;
        settings.accounts.claudeCredentialsPath = dir.filePath(QStringLiteral("credentials.json"));
        QVERIFY(writeJsonCredentials(settings.accounts.claudeCredentialsPath, QStringLiteral("voice-only"),
                                     QDateTime::currentDateTimeUtc().addSecs(3600)));
        QVERIFY(!writeFakeClaudeScript(cli, QStringLiteral(R"(echo '{"loggedIn":false}'
exit 1
)")).isEmpty());
        QCOMPARE(checkSignIn(SignInService::Anthropic, settings, nullptr).state, SignInState::Missing);
        QVERIFY(!writeFakeClaudeScript(cli, QStringLiteral(R"([ "$*" = "--safe-mode auth status --json" ] || exit 1
echo '{"loggedIn":true}'
)")).isEmpty());
        QCOMPARE(renewSignIn(SignInService::Anthropic, settings, nullptr).state, SignInState::SignedIn);
    }
#endif

    // Automatic says which sign-in it found, so Accounts can name it; a mode
    // that names its own source says none.
    void automaticSignInSaysWhereItFoundOne()
    {
        QTemporaryDir dir;
        const QByteArray oldKey = qgetenv("OPENAI_API_KEY");
        const bool hadKey = qEnvironmentVariableIsSet("OPENAI_API_KEY");
        qputenv("SPEECHER_TEST_CODEX_AUTH_PATH", QFile::encodeName(dir.filePath(QStringLiteral("missing.json"))));
        qputenv("OPENAI_API_KEY", "sk-from-env");
        const auto restore = qScopeGuard([hadKey, oldKey] {
            qunsetenv("SPEECHER_TEST_CODEX_AUTH_PATH");
            if (hadKey) {
                qputenv("OPENAI_API_KEY", oldKey);
            } else {
                qunsetenv("OPENAI_API_KEY");
            }
        });

        AppSettings settings;
        settings.accounts.openAiAuthMode = OpenAiAuthMode::Auto;
        SignInCheck check = checkSignIn(SignInService::OpenAi, settings, nullptr);
        QCOMPARE(check.state, SignInState::SignedIn);
        QCOMPARE(check.source, QStringLiteral("env"));

        settings.accounts.openAiAuthMode = OpenAiAuthMode::Env;
        check = checkSignIn(SignInService::OpenAi, settings, nullptr);
        QCOMPARE(check.state, SignInState::SignedIn);
        QVERIFY(check.source.isEmpty());
    }

    // "Sign in again" on CLI Proxy API renews the account Codex dictation
    // and Claude Voice each chose, since each renewal rotates tokens.
    // An account with no refresh token stays expired and says why.
    void renewingRenewsOnlyTheChosenAccounts()
    {
        FakeServer server;
        server.route("POST /token", httpResponse("200 OK", "application/json",
                                                 R"({"access_token": "rotated", "expires_in": 3600})"));
        qputenv("SPEECHER_CLIPROXY_CODEX_TOKEN_URL", (server.origin() + QStringLiteral("/token")).toUtf8());
        const auto restore = qScopeGuard([] { qunsetenv("SPEECHER_CLIPROXY_CODEX_TOKEN_URL"); });
        QTemporaryDir dir;
        const QDateTime expired = QDateTime::currentDateTimeUtc().addSecs(-60);
        const QString codex = QStringLiteral("codex");
        const QString chosen = QStringLiteral("codex-a@example.com.json");
        const QString other = QStringLiteral("codex-b@example.com.json");
        QVERIFY(writeCliProxyAccount(dir.path(), chosen, codex, QStringLiteral("a"), expired));
        QVERIFY(writeCliProxyAccount(dir.path(), other, codex, QStringLiteral("b"), expired));
        AppSettings settings;
        settings.accounts.cliproxyOauthDir = dir.path();
        settings.accounts.openAiCliproxyAccount = chosen;
        settings.accounts.chatGptSignIn = ChatGptSignIn::Cliproxy;

        QCOMPARE(renewSignIn(SignInService::CliProxy, settings, nullptr).state, SignInState::SignedIn);
        QCOMPARE(server.requests.size(), 1);
        QVERIFY(CliProxyCredentials::load(dir.path(), codex, chosen).ok);
        QVERIFY(CliProxyCredentials::accountNeedsRefresh(dir.path(), codex, other));

        const QString claude = QStringLiteral("claude-a@example.com.json");
        QFile noRefresh(dir.filePath(claude));
        QVERIFY(noRefresh.open(QIODevice::WriteOnly));
        noRefresh.write(QJsonDocument(QJsonObject{{QStringLiteral("type"), QStringLiteral("claude")},
                                                  {QStringLiteral("access_token"), QStringLiteral("token")},
                                                  {QStringLiteral("expired"), expired.toString(Qt::ISODate)}})
                            .toJson());
        noRefresh.close();
        settings.accounts.anthropicAuthMode = AnthropicAuthMode::Cliproxy;
        settings.accounts.anthropicCliproxyAccount = claude;
        const SignInCheck anthropic = renewSignIn(SignInService::Anthropic, settings, nullptr);
        QCOMPARE(anthropic.state, SignInState::Missing);
        QVERIFY(anthropic.detail.contains(QStringLiteral("speech only")));
    }

};

int runProviderAuthTests(int argc, char **argv)
{
    ProviderAuthTests tests;
    return runTestSuite(&tests, argc, argv);
}

#include "test_provider_auth.moc"
