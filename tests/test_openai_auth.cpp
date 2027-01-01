#include "common/test_suites.h"
#include "common/test_auth.h"
#include "common/test_http.h"

#include "core/AppSettings.h"
#include "core/ChatGptProfile.h"
#include "providers/CodexAppServer.h"
#include "providers/CodexCredentialStorage.h"
#include "providers/CodexGrant.h"
#include "providers/CredentialLocks.h"
#include "providers/OpenAiAuthProvider.h"

#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>
#include <QScopeGuard>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTemporaryDir>
#include <QTimer>

// Last, as on Windows it brings in windows.h and its macros.
#include "common/native_credentials.h"

using namespace speecher;
using namespace speecher::test;

const AccountSettings codexCli = [] {
    AccountSettings accounts;
    accounts.chatGptSignIn = SignInMethod::Cli;
    return accounts;
}();

class OpenAiAuthTests : public QObject {
    Q_OBJECT

private slots:
#ifdef Q_OS_MACOS
    void keychainWriteRejectsCommandControlCharacters()
    {
        for (const char control : {'\0', '\r', '\n'}) {
            QString error;
            QVERIFY(!canWriteNativeCredential("Codex Auth", QByteArray("cli|dummy") + control, "{}", &error));
            QVERIFY(!error.isEmpty());
        }
    }

    void onlyCodexRenewsItsKeychainLogin()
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
        // A Codex that renews nothing.
        const QByteArray codex = qgetenv("SPEECHER_TEST_CODEX_EXECUTABLE");
        const auto restoreCodex = qScopeGuard([&] {
            codex.isNull() ? qunsetenv("SPEECHER_TEST_CODEX_EXECUTABLE") : qputenv("SPEECHER_TEST_CODEX_EXECUTABLE", codex);
        });
        qputenv("SPEECHER_TEST_CODEX_EXECUTABLE", "/usr/bin/true");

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
        const QByteArray previousUrl = qgetenv("CODEX_REFRESH_TOKEN_URL_OVERRIDE");
        const auto restore = qScopeGuard([&] {
            previousUrl.isNull() ? qunsetenv("CODEX_REFRESH_TOKEN_URL_OVERRIDE") : qputenv("CODEX_REFRESH_TOKEN_URL_OVERRIDE", previousUrl);
        });
        qputenv("CODEX_REFRESH_TOKEN_URL_OVERRIDE", QStringLiteral("http://127.0.0.1:%1/token").arg(server.serverPort()).toUtf8());
        const OpenAiAuth auth = OpenAiAuthProvider(codexCli).resolve();
        QVERIFY(!auth.ok);
        QCOMPARE(requests, 0);
        QVERIFY2(auth.status.contains(QStringLiteral("codex login")), qPrintable(auth.status));
        QCOMPARE(storage.read(&error), document);
    }
#endif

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
        OpenAiAuthProvider provider(codexCli);
        QVERIFY(provider.resolve(false).bearerToken == QStringLiteral("home-token"));
        qputenv("SPEECHER_TEST_CODEX_AUTH_PATH", QFile::encodeName(dir.filePath(QStringLiteral("missing.json"))));
        QVERIFY(!provider.resolve(false).ok);
#ifndef Q_OS_WIN
        // On Windows qputenv(empty) unsets the variable instead.
        qputenv("SPEECHER_TEST_CODEX_AUTH_PATH", QByteArray{});
        QVERIFY(!provider.resolve(false).ok);
#endif
    }

    void codexLoginComesFromTheStoreItsConfigNames()
    {
        if (!DummyCodexNative::available()) QSKIP("No keyring of its own.");
        DummyCodexNative native;
        QVERIFY(native.write(R"({"auth_mode":"chatgpt","tokens":{"access_token":"native-é-🎙","account_id":"native-account"}})"));
        QFile file(native.authPath());
        QVERIFY(file.open(QIODevice::WriteOnly));
        file.write(R"({"tokens":{"access_token":"file-token"}})");
        file.close();
        const OpenAiAuthProvider provider(codexCli);
        QCOMPARE(provider.resolve(false).bearerToken, QStringLiteral("native-é-🎙"));
        native.useStore("auto");
        QCOMPARE(provider.resolve(false).bearerToken, QStringLiteral("native-é-🎙"));
        native.useStore("file");
        QCOMPARE(provider.resolve(false).bearerToken, QStringLiteral("file-token"));

        native.remove();
        native.useStore("auto");
        QCOMPARE(provider.resolve(false).bearerToken, QStringLiteral("file-token"));
        native.useStore("keyring");
        QVERIFY(!provider.resolve(false).ok);

        // Explicit test paths cannot use the native entry, even when absent.
        QVERIFY(native.write(R"({"tokens":{"access_token":"native"}})"));
        qputenv("SPEECHER_TEST_CODEX_AUTH_PATH", QFile::encodeName(native.directory.filePath(QStringLiteral("missing"))));
        QVERIFY(!provider.resolve(false).ok);
    }

    void codexConfigChoosesTheStore_data()
    {
        QTest::addColumn<QByteArray>("config");
        QTest::addColumn<QString>("token");
        QTest::addColumn<QString>("problem");
        const QString file = QStringLiteral("file-token");
        QTest::newRow("unset") << QByteArray("model = \"gpt-6-luna\"\n") << file << QString();
        QTest::newRow("file") << QByteArray("cli_auth_credentials_store = \"file\" # here\n") << file << QString();
        QTest::newRow("another table's key")
            << QByteArray("[profiles.a]\ncli_auth_credentials_store = \"ephemeral\"\n") << file << QString();
        QTest::newRow("quoted in a text")
            << QByteArray("instructions = \"\"\"\ncli_auth_credentials_store = \"ephemeral\"\n\"\"\"\n") << file << QString();
        QTest::newRow("ephemeral") << QByteArray("cli_auth_credentials_store = 'ephemeral'\n")
                                   << QString() << QStringLiteral("forget its sign-in");
        QTest::newRow("quoted key") << QByteArray("\"cli_auth_credentials_store\" = \"ephemeral\"\n")
                                    << QString() << QStringLiteral("forget its sign-in");
        QTest::newRow("literal key") << QByteArray("'cli_auth_credentials_store' = \"ephemeral\"\n")
                                     << QString() << QStringLiteral("forget its sign-in");
        QTest::newRow("encrypted")
            << QByteArray("cli_auth_credentials_store = \"keyring\"\r\n\r\n[features]\r\nsecret_auth_storage = true\r\n")
            << QString() << QStringLiteral("encrypts its sign-in");
        // Codex deletes the file once it has encrypted the login.
        QTest::newRow("encrypted or file")
            << QByteArray("cli_auth_credentials_store = \"auto\"\n[features]\nsecret_auth_storage = true\n") << file << QString();
    }

    void codexConfigChoosesTheStore()
    {
        QFETCH(QByteArray, config);
        QFETCH(QString, token);
        QFETCH(QString, problem);
        QTemporaryDir home;
        for (const auto &[name, bytes] : {std::pair("auth.json", QByteArray(R"({"tokens":{"access_token":"file-token"}})")),
                                         std::pair("config.toml", config)}) {
            QFile file(home.filePath(QString::fromLatin1(name)));
            QVERIFY(file.open(QIODevice::WriteOnly) && file.write(bytes) == bytes.size());
        }
        const QByteArray previous = qgetenv("CODEX_HOME");
        const auto restore = qScopeGuard([&] { qputenv("CODEX_HOME", previous); });
        qputenv("CODEX_HOME", QFile::encodeName(home.path()));
        const OpenAiAuth auth = OpenAiAuthProvider(codexCli).resolve(false);
        QCOMPARE(auth.bearerToken, token);
        QVERIFY2(problem.isEmpty() || auth.status.contains(problem), qPrintable(auth.status));
    }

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
#ifndef Q_OS_MACOS
            // Only Codex writes its Keychain entry.
            if (DummyCodexNative::available()) {
                QTest::newRow(qPrintable(QStringLiteral("native-") + change)) << true << change;
            }
#endif
        }
    }

    void codexRefreshKeepsStoreAndConcurrentLogin()
    {
        QFETCH(bool, nativeStore);
        QFETCH(QString, concurrentChange);
        QTemporaryDir directory;
        std::unique_ptr<DummyCodexNative> native;
        if (nativeStore) native = std::make_unique<DummyCodexNative>();
        const QByteArray previousPath = qgetenv("SPEECHER_TEST_CODEX_AUTH_PATH");
        const QByteArray previousUrl = qgetenv("CODEX_REFRESH_TOKEN_URL_OVERRIDE");
        const auto restore = qScopeGuard([&] {
            previousPath.isNull() ? qunsetenv("SPEECHER_TEST_CODEX_AUTH_PATH") : qputenv("SPEECHER_TEST_CODEX_AUTH_PATH", previousPath);
            previousUrl.isNull() ? qunsetenv("CODEX_REFRESH_TOKEN_URL_OVERRIDE") : qputenv("CODEX_REFRESH_TOKEN_URL_OVERRIDE", previousUrl);
        });
        const QString path = directory.filePath(QStringLiteral("auth.json"));
        if (!nativeStore) qputenv("SPEECHER_TEST_CODEX_AUTH_PATH", QFile::encodeName(path));
        const auto write = [&](const QByteArray &bytes) {
            if (native) return native->write(bytes);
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
                if (native) native->remove();
                else
                    QVERIFY(QFile::remove(path));
            }
            if (native) {
                // A file appearing during a native refresh cannot redirect its
                // rotated tokens or the result of this resolution.
                QFile file(native->authPath());
                QVERIFY(file.open(QIODevice::WriteOnly));
                file.write(R"({"tokens":{"access_token":"other-store"}})");
            }
            const QByteArray payload = R"({"access_token":"refreshed","refresh_token":"rotated"})";
            socket->write("HTTP/1.1 200 OK\r\nContent-Length: " + QByteArray::number(payload.size())
                          + "\r\nConnection: close\r\n\r\n" + payload);
            socket->flush();
        });
        qputenv("CODEX_REFRESH_TOKEN_URL_OVERRIDE", QStringLiteral("http://127.0.0.1:%1/token").arg(server.serverPort()).toUtf8());
        const OpenAiAuth auth = OpenAiAuthProvider(codexCli).resolve();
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
        if (native) {
            QFile file(native->authPath());
            QVERIFY(file.open(QIODevice::ReadOnly));
            QCOMPARE(file.readAll(), QByteArray(R"({"tokens":{"access_token":"other-store"}})"));
        }
    }

    void codexOauthRefreshesExpiredToken()
    {
        QTemporaryDir dir;
        QVERIFY(writeCodexAuth(dir.path(), jwtWithExpiry(QDateTime::currentDateTimeUtc().addSecs(-60))));

        QTcpServer server;
        QVERIFY(server.listen(QHostAddress::LocalHost));
        QByteArray requestHeaders;
        QByteArray requestBody;
        connect(&server, &QTcpServer::newConnection, this, [&] {
            QTcpSocket *socket = server.nextPendingConnection();
            const QByteArray request = readHttpRequest(socket, 1000);
            requestHeaders = headersOf(request);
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
        qputenv("CODEX_REFRESH_TOKEN_URL_OVERRIDE",
                QStringLiteral("http://127.0.0.1:%1/oauth/token").arg(server.serverPort()).toUtf8());
        const auto cleanup = qScopeGuard([] {
            qunsetenv("SPEECHER_TEST_CODEX_AUTH_PATH");
            qunsetenv("CODEX_REFRESH_TOKEN_URL_OVERRIDE");
        });

        OpenAiAuthProvider provider(codexCli);
        QCOMPARE(provider.resolve(false).status, QStringLiteral("Codex OAuth token expired"));
        const OpenAiAuth auth = provider.resolve();
        QVERIFY2(auth.ok, qPrintable(auth.status));
        QCOMPARE(auth.bearerToken, QStringLiteral("REFRESHED_TOKEN"));
        QVERIFY(provider.resolve(false).ok);

        QCOMPARE(requestBody, QByteArray(R"({"client_id":"app_EMoamEEZ73f0CkXaXp7hrann","grant_type":"refresh_token",)"
                                         R"("refresh_reason":"proactive_expiry","refresh_token":"codex-refresh-token"})"));
        QVERIFY(requestHeaders.contains("\r\ncontent-type: application/json"));
        QVERIFY(requestHeaders.contains("\r\noriginator: codex_cli_rs"));
        QVERIFY(requestHeaders.contains("\r\nuser-agent: codex_cli_rs/"));

        // Rotated tokens land back in ~/.codex/auth.json.
        QFile file(dir.filePath(QStringLiteral(".codex/auth.json")));
        QVERIFY(file.open(QIODevice::ReadOnly));
        const QJsonObject tokens =
            QJsonDocument::fromJson(file.readAll()).object().value(QStringLiteral("tokens")).toObject();
        QCOMPARE(tokens.value(QStringLiteral("refresh_token")).toString(), QStringLiteral("rotated-codex-refresh"));
        QCOMPARE(tokens.value(QStringLiteral("id_token")).toString(), QStringLiteral("new-id-token"));
    }

    void codexRenewsWhenCodexWould_data()
    {
        QTest::addColumn<QString>("token");
        QTest::addColumn<int>("daysSinceRefresh");
        QTest::addColumn<QString>("reason");
        const QDateTime now = QDateTime::currentDateTimeUtc();
        QTest::newRow("four minutes left") << jwtWithExpiry(now.addSecs(4 * 60)) << 0 << "proactive_expiry";
        QTest::newRow("six minutes left") << jwtWithExpiry(now.addSecs(6 * 60)) << 30 << "";
        QTest::newRow("no expiry, nine days") << "opaque" << 9 << "scheduled";
        QTest::newRow("no expiry, seven days") << "opaque" << 7 << "";
    }

    void codexRenewsWhenCodexWould()
    {
        QFETCH(QString, token);
        QFETCH(int, daysSinceRefresh);
        QFETCH(QString, reason);
        // Codex writes nanoseconds.
        const QString refreshed = QDateTime::currentDateTimeUtc().addDays(-daysSinceRefresh)
                                      .toString(QStringLiteral("yyyy-MM-ddTHH:mm:ss.'123456789Z'"));
        const QJsonObject tokens{{QStringLiteral("access_token"), token}};
        QCOMPARE(codexRenewalReason({{QStringLiteral("tokens"), tokens}, {QStringLiteral("last_refresh"), refreshed}}), reason);
    }

    // The grant goes back to the issuer and client the login came from, and
    // the login keeps saying so unless an override sent it elsewhere.
    void codexRenewsWithTheLoginsOwnIssuer_data()
    {
        QTest::addColumn<bool>("overridden");
        QTest::newRow("issuer") << false;
        QTest::newRow("override") << true;
    }

    void codexRenewsWithTheLoginsOwnIssuer()
    {
        QFETCH(bool, overridden);
        QTcpServer server;
        QVERIFY(server.listen(QHostAddress::LocalHost));
        QByteArray request;
        connect(&server, &QTcpServer::newConnection, this, [&] {
            QTcpSocket *socket = server.nextPendingConnection();
            request = readHttpRequest(socket, 1000);
            socket->write(httpResponse("200 OK", "application/json", R"({"access_token":"renewed"})"));
            socket->flush();
        });
        const QString origin = QStringLiteral("http://127.0.0.1:%1").arg(server.serverPort());
        if (overridden) qputenv("CODEX_REFRESH_TOKEN_URL_OVERRIDE", (origin + QStringLiteral("/elsewhere")).toUtf8());
        const auto restore = qScopeGuard([] { qunsetenv("CODEX_REFRESH_TOKEN_URL_OVERRIDE"); });
        const QJsonObject provenance{{QStringLiteral("issuer"), origin + QLatin1Char('/')},
                                     {QStringLiteral("client_id"), QStringLiteral("app_other")}};
        const QJsonObject tokens{{QStringLiteral("refresh_token"), QStringLiteral("dummy")},
                                 {QStringLiteral("oauth_provenance"), provenance}};
        QVERIFY(refreshCodexToken(tokens, QStringLiteral("scheduled"), 2000).ok);
        QVERIFY(request.startsWith(overridden ? "POST /elsewhere " : "POST /oauth/token "));
        QVERIFY(request.contains(R"("client_id":"app_other")"));
        QCOMPARE(renewedCodexProvenance(tokens).toObject(), overridden ? QJsonObject() : provenance);
    }

    void codexLoginClientIdOverrideRenews()
    {
        QTcpServer server;
        QVERIFY(server.listen(QHostAddress::LocalHost));
        QByteArray request;
        connect(&server, &QTcpServer::newConnection, this, [&] {
            QTcpSocket *socket = server.nextPendingConnection();
            request = readHttpRequest(socket, 1000);
            socket->write(httpResponse("200 OK", "application/json", R"({"access_token":"renewed"})"));
            socket->flush();
        });
        qputenv("CODEX_REFRESH_TOKEN_URL_OVERRIDE", QStringLiteral("http://127.0.0.1:%1/token").arg(server.serverPort()).toUtf8());
        qputenv("CODEX_APP_SERVER_LOGIN_CLIENT_ID", "app_mine");
        const auto restore = qScopeGuard([] {
            qunsetenv("CODEX_REFRESH_TOKEN_URL_OVERRIDE");
            qunsetenv("CODEX_APP_SERVER_LOGIN_CLIENT_ID");
        });
        QVERIFY(refreshCodexToken({{QStringLiteral("refresh_token"), QStringLiteral("dummy")}}, QStringLiteral("scheduled"), 2000).ok);
        QVERIFY(request.contains(R"("client_id":"app_mine")"));
    }

    // Codex holds its lock only while it saves. Speecher's request doesn't
    // wait for that, its save does, and the lock file stays for the others.
    void codexLockGuardsOnlyTheSave()
    {
        QTemporaryDir dir;
        QVERIFY(writeCodexAuth(dir.path(), jwtWithExpiry(QDateTime::currentDateTimeUtc().addSecs(-60))));
        const QString path = dir.filePath(QStringLiteral(".codex/auth.json"));
        auto codex = std::make_unique<FileLock>(path + QStringLiteral(".lock"));
        QVERIFY(codex->lock(0));
        QTcpServer server;
        QVERIFY(server.listen(QHostAddress::LocalHost));
        bool askedWhileLocked = false;
        bool savedWhileLocked = false;
        connect(&server, &QTcpServer::newConnection, this, [&] {
            QTcpSocket *socket = server.nextPendingConnection();
            readHttpRequest(socket, 1000);
            askedWhileLocked = codex != nullptr;
            socket->write(httpResponse("200 OK", "application/json", R"({"access_token":"renewed","refresh_token":"rotated"})"));
            socket->flush();
            QTimer::singleShot(500, this, [&] {
                savedWhileLocked = OpenAiAuthProvider(codexCli).resolve(false).ok;
                codex.reset();
            });
        });
        qputenv("SPEECHER_TEST_CODEX_AUTH_PATH", QFile::encodeName(path));
        qputenv("CODEX_REFRESH_TOKEN_URL_OVERRIDE", QStringLiteral("http://127.0.0.1:%1/token").arg(server.serverPort()).toUtf8());
        const auto restore = qScopeGuard([] {
            qunsetenv("SPEECHER_TEST_CODEX_AUTH_PATH");
            qunsetenv("CODEX_REFRESH_TOKEN_URL_OVERRIDE");
        });
        const OpenAiAuth auth = OpenAiAuthProvider(codexCli).resolve();
        QVERIFY2(auth.ok, qPrintable(auth.status));
        QCOMPARE(auth.bearerToken, QStringLiteral("renewed"));
        QVERIFY(askedWhileLocked);
        QVERIFY(!savedWhileLocked);
        QVERIFY(QFile::exists(path + QStringLiteral(".lock")));
    }

    // Renewing early may fail while the token still works.
    void codexTokenOutlivesAFailedEarlyRenewal()
    {
        QTemporaryDir dir;
        const QString token = jwtWithExpiry(QDateTime::currentDateTimeUtc().addSecs(120));
        QVERIFY(writeCodexAuth(dir.path(), token));
        qputenv("SPEECHER_TEST_CODEX_AUTH_PATH", QFile::encodeName(dir.filePath(QStringLiteral(".codex/auth.json"))));
        qputenv("CODEX_REFRESH_TOKEN_URL_OVERRIDE", "none:");
        const auto restore = qScopeGuard([] {
            qunsetenv("SPEECHER_TEST_CODEX_AUTH_PATH");
            qunsetenv("CODEX_REFRESH_TOKEN_URL_OVERRIDE");
        });
        QCOMPARE(OpenAiAuthProvider(codexCli).resolve().bearerToken, token);
    }

#ifndef Q_OS_WIN
    void installedCodexIsAskedToRenew()
    {
        QTemporaryDir dir;
        const QString log = dir.filePath(QStringLiteral("log"));
        const QString codex = writeFakeClaudeScript(dir.filePath(QStringLiteral("codex")),
            QStringLiteral("for i in 1 2 3; do read -r line; echo \"$line\" >> '%1'; done\n"
                           "echo '{\"id\":1,\"result\":{}}'\necho '{\"method\":\"account/updated\"}'\n"
                           "echo '{\"id\":2,\"result\":{}}'\nread -r line\n").arg(log));
        const QByteArray previous = qgetenv("SPEECHER_TEST_CODEX_EXECUTABLE");
        const auto restore = qScopeGuard([&] {
            previous.isNull() ? qunsetenv("SPEECHER_TEST_CODEX_EXECUTABLE") : qputenv("SPEECHER_TEST_CODEX_EXECUTABLE", previous);
        });
        qputenv("SPEECHER_TEST_CODEX_EXECUTABLE", QFile::encodeName(codex));
        QVERIFY(CodexAppServer::renewInstalledLogin(5000));
        QFile asked(log);
        QVERIFY(asked.open(QIODevice::ReadOnly));
        QVERIFY(asked.readAll().endsWith("{\"id\":2,\"method\":\"account/read\",\"params\":{\"refreshToken\":true}}\n"));
        qputenv("SPEECHER_TEST_CODEX_EXECUTABLE", "/usr/bin/false");
        QVERIFY(!CodexAppServer::renewInstalledLogin(5000));
    }
#endif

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
        qputenv("CODEX_REFRESH_TOKEN_URL_OVERRIDE",
                QStringLiteral("http://127.0.0.1:%1/oauth/token").arg(server.serverPort()).toUtf8());
        const auto cleanup = qScopeGuard([] {
            qunsetenv("SPEECHER_TEST_CODEX_AUTH_PATH");
            qunsetenv("CODEX_REFRESH_TOKEN_URL_OVERRIDE");
        });

        OpenAiAuthProvider provider(codexCli);
        const OpenAiAuth auth = provider.resolve();
        QVERIFY(!auth.ok);
        QVERIFY2(auth.status.contains(QStringLiteral("invalid_grant")), qPrintable(auth.status));
    }

    void openAiAuthProviderCliproxyMode()
    {
        QTemporaryDir dir;
        QVERIFY(writeCliProxyAccount(dir.path(), QStringLiteral("codex-c@example.com.json"), QStringLiteral("codex"),
                                     QStringLiteral("codex-token-c"), QDateTime::currentDateTimeUtc().addSecs(3600)));

        AccountSettings accounts;
        accounts.chatGptSignIn = SignInMethod::Cliproxy;
        accounts.cliproxyOauthDir = dir.path();
        const OpenAiAuth auth = OpenAiAuthProvider(accounts).resolve();
        QVERIFY2(auth.ok, qPrintable(auth.status));
        QCOMPARE(auth.bearerToken, QStringLiteral("codex-token-c"));
        QCOMPARE(auth.accountId, QStringLiteral("acct"));
    }

    // Streaming reads the one ChatGPT sign-in: Speecher's own login in its
    // helper profile, the Codex CLI's, or a CLI Proxy API account.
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
        accounts.openAiCliproxyAccount = file;
        accounts.cliproxyOauthDir = dir.path();

        QCOMPARE(OpenAiAuthProvider(accounts).resolve().bearerToken, QStringLiteral("speecher-token"));
        accounts.chatGptSignIn = SignInMethod::Cli;
        QCOMPARE(OpenAiAuthProvider(accounts).resolve().bearerToken, QStringLiteral("cli-token"));
        accounts.chatGptSignIn = SignInMethod::Cliproxy;
        QCOMPARE(OpenAiAuthProvider(accounts).resolve().bearerToken, QStringLiteral("proxy-token"));

        accounts.chatGptSignIn = SignInMethod::Speecher;
        QVERIFY(QFile::remove(profile + QStringLiteral("/auth.json")));
        const OpenAiAuth signedOut = OpenAiAuthProvider(accounts).resolve();
        QVERIFY(!signedOut.ok);
        QCOMPARE(signedOut.status, QStringLiteral("Sign in to ChatGPT on Models to use your plan."));
    }
};

SPEECHER_TEST_SUITE(openai_auth, OpenAiAuthTests)

#include "test_openai_auth.moc"
