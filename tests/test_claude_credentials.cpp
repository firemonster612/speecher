#include "common/test_suites.h"
#include "common/test_auth.h"
#include "common/test_http.h"

#include "providers/ClaudeCredentialStorage.h"
#include "providers/ClaudeCredentials.h"

#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QScopeGuard>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTemporaryDir>

#include <future>

// Last, as on Windows it brings in windows.h and its macros.
#include "common/native_credentials.h"

using namespace speecher;
using namespace speecher::test;

class ClaudeCredentialTests : public QObject {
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
};

SPEECHER_TEST_SUITE(claude_credentials, ClaudeCredentialTests)

#include "test_claude_credentials.moc"
