#include "common/test_suites.h"
#include "common/test_auth.h"
#include "common/test_http.h"

#include "core/AppSettings.h"
#include "core/ChatGptProfile.h"
#include "providers/CliProxyCredentials.h"
#include "providers/CodexCredentialStorage.h"
#include "providers/OpenAiAuthProvider.h"

#include <QDir>
#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>
#include <QScopeGuard>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTemporaryDir>

// Last, as on Windows it brings in windows.h and its macros.
#include "common/native_credentials.h"

using namespace speecher;
using namespace speecher::test;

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
};

SPEECHER_TEST_SUITE(openai_auth, OpenAiAuthTests)

#include "test_openai_auth.moc"
