#include "common/test_suites.h"
#include "common/test_auth.h"
#include "common/test_http.h"

#include "core/AppSettings.h"
#include "providers/AnthropicAuthProvider.h"
#include "providers/BrowserSignIn.h"
#include "providers/ClaudeCredentialStorage.h"
#include "providers/ClaudeCredentials.h"
#include "providers/CredentialLocks.h"

#include <QCryptographicHash>
#include <QDesktopServices>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QScopeGuard>
#include <QTemporaryDir>
#include <QUrlQuery>

#include <chrono>
#include <filesystem>
#include <future>

// Last, as on Windows it brings in windows.h and its macros.
#include "common/native_credentials.h"

using namespace speecher;
using namespace speecher::test;

namespace {

QJsonObject readJson(const QString &path)
{
    QFile file(path);
    return file.open(QIODevice::ReadOnly) ? QJsonDocument::fromJson(file.readAll()).object() : QJsonObject();
}

qint64 msFromNow(int seconds) { return QDateTime::currentMSecsSinceEpoch() + seconds * 1000LL; }

// A Claude Code sign-in with things Speecher has no use for.
QJsonObject signIn(int secondsLeft, const QJsonArray &scopes = {"user:inference", "user:profile"})
{
    return {{"mcpOAuth", QJsonObject{{"server", "kept"}}},
            {"claudeAiOauth", QJsonObject{{"accessToken", "old-access"}, {"refreshToken", "old-refresh"},
                                          {"expiresAt", msFromNow(secondsLeft)}, {"refreshTokenExpiresAt", 1},
                                          {"scopes", scopes}, {"subscriptionType", "max"},
                                          {"rateLimitTier", "default_claude_max_20x"}}}};
}

// Anthropic's token endpoint, and a config directory for Claude Code.
struct Anthropic {
    explicit Anthropic(const QByteArray &body = R"({"access_token":"new-access","refresh_token":"new-refresh","expires_in":28800})",
                       const QByteArray &status = "200 OK")
    {
        server.route("POST /token", httpResponse(status, "application/json", body));
        qputenv("SPEECHER_CLAUDE_TOKEN_URL", (server.origin() + "/token").toUtf8());
        QDir(home.path()).mkdir(QStringLiteral("claude"));
    }
    ~Anthropic() { qunsetenv("SPEECHER_CLAUDE_TOKEN_URL"); }
    bool write(const QJsonObject &document) const
    {
        QFile file(path);
        return file.open(QIODevice::WriteOnly) && file.write(QJsonDocument(document).toJson()) > 0;
    }

    FakeServer server;
    QTemporaryDir home;
    const QString directory = home.filePath(QStringLiteral("claude"));
    const QString path = directory + QStringLiteral("/.credentials.json");
};

const QString codeScope = QStringLiteral(
    "user:profile user:inference user:sessions:claude_code user:mcp_servers user:file_upload user:plugins");

} // namespace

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
        QTemporaryDir config;
        DummyClaudeKeychain keychain(config.path().toUtf8(), serviceFor(config.path()),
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
        QCOMPARE(storage.read(), initial);
        const QByteArray rotated = " {\"token\":\"dummy rotated " + QByteArray(100, 'x') + "\",\"unknown\":\"café 🎙\"} \n";
        QVERIFY2(storage.write(rotated, &error), qPrintable(error));
        QCOMPARE(storage.read(), rotated);
        QCOMPARE(keychain.read(), rotated);
        // Refresh must not grant the calling build access or replace the item.
        QCOMPARE(nativeReadStatus(), denied);
        QVERIFY(!QFile::exists(keychain.path()));

        SecKeychainItemRef item = nullptr;
        QCOMPARE(SecKeychainFindGenericPassword(nullptr, keychain.service.size(), keychain.service.constData(),
                                                keychain.account.size(), keychain.account.constData(),
                                                nullptr, nullptr, &item), errSecSuccess);
        QCOMPARE(SecKeychainItemDelete(item), errSecSuccess);
        CFRelease(item);
        // The Keychain turns the entry down, so the file takes it.
        QVERIFY(storage.read().isEmpty());
        QVERIFY2(storage.write(rotated, &error), qPrintable(error));
        QFile file(keychain.path());
        QVERIFY(file.open(QIODevice::ReadOnly));
        QCOMPARE(file.readAll(), rotated);
        QCOMPARE(file.permissions() & (QFile::ReadGroup | QFile::ReadOther), QFile::Permissions());
    }

    // Past what security reads from stdin, as Claude Code's own entries go.
    void aLargeKeychainEntryRenews()
    {
        Anthropic anthropic;
        DummyClaudeKeychain keychain(anthropic.directory.toUtf8(), serviceFor(anthropic.directory));
        QJsonObject document = signIn(-60);
        document.insert("padding", QString(6000, QLatin1Char('x')));
        QVERIFY(keychain.write(QJsonDocument(document).toJson()));
        const ClaudeCredentialResult renewed = ClaudeCredentials::load(keychain.path(), true);
        QVERIFY2(renewed.ok, qPrintable(renewed.error));
        const QJsonObject saved = QJsonDocument::fromJson(keychain.read()).object();
        QCOMPARE(saved["claudeAiOauth"]["accessToken"], "new-access");
        QCOMPARE(saved["padding"].toString().size(), 6000);
    }

    void anUnreadableKeychainEntryLeavesTheFile()
    {
        QTemporaryDir home;
        // Claude Code names the entry for the directory in NFC.
        const QString typed = home.filePath(QString::fromUtf8("cafe\u0301"));
        QVERIFY(QDir().mkpath(typed));
        DummyClaudeKeychain keychain(typed.toUtf8(), serviceFor(typed.normalized(QString::NormalizationForm_C)));
        QVERIFY(writeJsonCredentials(keychain.path(), QStringLiteral("file-token"),
                                     QDateTime::currentDateTimeUtc().addSecs(3600)));
        QCOMPARE(ClaudeCredentials::load(keychain.path()).accessToken, QStringLiteral("file-token"));
        QVERIFY(keychain.write("not JSON"));
        QCOMPARE(ClaudeCredentials::load(keychain.path()).accessToken, QStringLiteral("file-token"));
        QVERIFY(keychain.write(QJsonDocument(signIn(3600)).toJson()));
        QCOMPARE(ClaudeCredentials::load(keychain.path()).accessToken, QStringLiteral("old-access"));
        // A stored ~/.claude path still names that sign-in; another file doesn't.
        QCOMPARE(ClaudeCredentials::load(QDir::homePath() + QStringLiteral("/.claude/.credentials.json")).accessToken,
                 QStringLiteral("old-access"));
        const QString explicitPath = home.filePath(QStringLiteral("explicit.json"));
        QVERIFY(writeJsonCredentials(explicitPath, QStringLiteral("explicit-token"),
                                     QDateTime::currentDateTimeUtc().addSecs(3600)));
        QCOMPARE(ClaudeCredentials::load(explicitPath).accessToken, QStringLiteral("explicit-token"));
    }
#endif

    void aSignInRenewsAsClaudeCodeDoes()
    {
        Anthropic anthropic;
        // Four minutes left is within Claude Code's five.
        QVERIFY(anthropic.write(signIn(240)));
        const ClaudeCredentialResult renewed = ClaudeCredentials::load(anthropic.path, true);
        QVERIFY2(renewed.ok, qPrintable(renewed.error));
        QCOMPARE(renewed.accessToken, "new-access");

        QCOMPARE(anthropic.server.requests.size(), 1);
        const QByteArray headers = headersOf(anthropic.server.requests.first());
        // Anthropic answers Qt's own user agent with a 429.
        QVERIFY(headers.contains("user-agent: axios/1.15.2"));
        QVERIFY(headers.contains("accept: application/json, text/plain, */*"));
        QCOMPARE(anthropic.server.jsonBody(0),
                 (QJsonObject{{"grant_type", "refresh_token"}, {"refresh_token", "old-refresh"},
                              {"client_id", "9d1c250a-e61b-44d9-88ed-5944d1962f5e"}, {"scope", codeScope}}));

        const QJsonObject saved = readJson(anthropic.path);
        QCOMPARE(saved["mcpOAuth"]["server"], "kept");
        const QJsonObject oauth = saved["claudeAiOauth"].toObject();
        QCOMPARE(oauth["accessToken"], "new-access");
        QCOMPARE(oauth["refreshToken"], "new-refresh");
        QVERIFY(oauth["expiresAt"].toInteger() > msFromNow(28700));
        QCOMPARE(oauth["subscriptionType"], "max");
        QCOMPARE(oauth["rateLimitTier"], "default_claude_max_20x");
        QVERIFY(!oauth.contains("refreshTokenExpiresAt"));
#ifdef Q_OS_UNIX
        QCOMPARE(QFile::permissions(anthropic.path) & (QFile::ReadGroup | QFile::ReadOther), QFile::Permissions());
#endif
        QCOMPARE(QDir(anthropic.directory).entryList(QDir::AllEntries | QDir::Hidden | QDir::NoDotAndDotDot),
                 QStringList{".credentials.json"});
        QVERIFY(!QFile::exists(anthropic.directory + ".lock"));
    }

    void aTokenWithTimeLeftIsUsedAsItIs()
    {
        Anthropic anthropic;
        QVERIFY(anthropic.write(signIn(360)));
        QCOMPARE(ClaudeCredentials::load(anthropic.path, true).accessToken, "old-access");
        // One that never says it ends.
        QVERIFY(anthropic.write(QJsonObject{{"claudeAiOauth", QJsonObject{{"accessToken", "endless"}, {"refreshToken", "r"}}}}));
        QCOMPARE(ClaudeCredentials::load(anthropic.path, true).accessToken, "endless");
        QVERIFY(anthropic.server.requests.isEmpty());
    }

    void aSignInThatCannotRunModelsKeepsItsScopes()
    {
        Anthropic anthropic;
        QVERIFY(anthropic.write(signIn(-60, {"user:profile"})));
        QVERIFY(ClaudeCredentials::load(anthropic.path, true).ok);
        QCOMPARE(anthropic.server.jsonBody(0)["scope"], "user:profile");
    }

    void aFailedRenewalUsesWhatIsLeft()
    {
        Anthropic anthropic(R"({"error":"invalid_grant","error_description":"old-refresh was rejected"})", "400 Bad Request");
        QVERIFY(anthropic.write(signIn(240)));
        QCOMPARE(ClaudeCredentials::load(anthropic.path, true).accessToken, "old-access");
        QVERIFY(anthropic.write(signIn(-60)));
        const ClaudeCredentialResult expired = ClaudeCredentials::load(anthropic.path, true);
        QVERIFY(!expired.ok);
        QCOMPARE(expired.kind, ProviderFailureKind::Authentication);
        QCOMPARE(expired.error, "Run claude and use /login to sign in to Claude.");
        QCOMPARE(readJson(anthropic.path).value("claudeAiOauth")["refreshToken"], "old-refresh");
    }

    void aSignedOutFileSaysHowToSignIn()
    {
        Anthropic anthropic;
        QCOMPARE(ClaudeCredentials::load(anthropic.path, true).error, "Run claude and use /login to sign in to Claude.");
        QVERIFY(anthropic.write({{"claudeAiOauth", QJsonObject{{"accessToken", ""}, {"refreshToken", ""}, {"expiresAt", 0}}}}));
        QCOMPARE(ClaudeCredentials::load(anthropic.path, true).error, "Run claude and use /login to sign in to Claude.");
        QVERIFY(anthropic.server.requests.isEmpty());
    }

    void claudeCodesEnvironmentComesFirst()
    {
        Anthropic anthropic;
        QVERIFY(anthropic.write(signIn(-60)));
        const auto restore = qScopeGuard([] {
            qunsetenv("CLAUDE_CODE_OAUTH_TOKEN");
            qunsetenv("CLAUDE_CODE_OAUTH_CLIENT_ID");
        });
        qputenv("CLAUDE_CODE_OAUTH_TOKEN", "from-the-environment");
        QCOMPARE(ClaudeCredentials::load(anthropic.path, true).accessToken, "from-the-environment");
        // Speecher's own sign-in isn't Claude Code's.
        QVERIFY(!ClaudeCredentials::load(ClaudeCredentials::ownPath()).ok);
        qunsetenv("CLAUDE_CODE_OAUTH_TOKEN");
        qputenv("CLAUDE_CODE_OAUTH_CLIENT_ID", "another-client");
        QVERIFY(ClaudeCredentials::load(anthropic.path, true).ok);
        QCOMPARE(anthropic.server.jsonBody(0)["client_id"], "another-client");
    }

    // Claude Code 2.1.358 holds both while it renews, older versions the second.
    void aRenewalWaitsForClaudeCodes_data()
    {
        QTest::addColumn<QString>("lock");
        QTest::newRow("current") << "/.oauth_refresh.lock";
        QTest::newRow("older") << ".lock";
    }

    void aRenewalWaitsForClaudeCodes()
    {
        QFETCH(QString, lock);
        Anthropic anthropic;
        QVERIFY(anthropic.write(signIn(-60)));
        QVERIFY(QDir().mkdir(anthropic.directory + lock));
        auto renewal = std::async(std::launch::async, [&] { return ClaudeCredentials::load(anthropic.path, true); });
        QTest::qWait(300);
        QVERIFY(anthropic.server.requests.isEmpty());
        // Claude Code saves its new tokens, then lets go.
        QJsonObject renewed = signIn(3600);
        renewed["claudeAiOauth"] = QJsonObject{{"accessToken", "claude-codes"}, {"refreshToken", "r"}, {"expiresAt", msFromNow(3600)}};
        QVERIFY(anthropic.write(renewed));
        QVERIFY(QDir().rmdir(anthropic.directory + lock));
        QCOMPARE(renewal.get().accessToken, "claude-codes");
        QVERIFY(anthropic.server.requests.isEmpty());
    }

    void anAbandonedLockIsTaken()
    {
        Anthropic anthropic;
        QVERIFY(anthropic.write(signIn(-60)));
        const QString lock = anthropic.directory + "/.oauth_refresh.lock";
        QVERIFY(QDir().mkdir(lock));
        std::filesystem::last_write_time(QFileInfo(lock).filesystemFilePath(),
                                         std::filesystem::file_time_type::clock::now() - std::chrono::seconds(30));
        QCOMPARE(ClaudeCredentials::load(anthropic.path, true).accessToken, "new-access");
        QVERIFY(!QFile::exists(lock));
    }

    // Claude Code makes its directory before it locks it, and gives up on a
    // lock that can't be made rather than wait for it.
    void aLockWaitsOnlyForItsHolder()
    {
        QTemporaryDir home;
        const QString lock = home.filePath(QStringLiteral("claude/.oauth_refresh.lock"));
        {
            DirectoryLock inNewDirectory({lock});
            QVERIFY(inNewDirectory.lock(0));
            QVERIFY(QFileInfo(lock).isDir());
        }
        QVERIFY(!QFile::exists(lock));

        QFile file(home.filePath(QStringLiteral("file")));
        QVERIFY(file.open(QIODevice::WriteOnly));
        QElapsedTimer timer;
        timer.start();
        QVERIFY(!DirectoryLock({file.fileName() + QStringLiteral("/.lock")}).lock(3000));
        QVERIFY2(timer.elapsed() < 2000, qPrintable(QString::number(timer.elapsed())));
    }

    void aRenewalNeverReplacesANewerSignIn()
    {
        Anthropic anthropic;
        QVERIFY(anthropic.write(signIn(-60)));
        QTcpServer server;
        QVERIFY(server.listen(QHostAddress::LocalHost));
        qputenv("SPEECHER_CLAUDE_TOKEN_URL", QStringLiteral("http://127.0.0.1:%1/token").arg(server.serverPort()).toUtf8());
        connect(&server, &QTcpServer::newConnection, this, [&] {
            QTcpSocket *socket = server.nextPendingConnection();
            if (!isRequestFor(readHttpRequest(socket, 1000), server.serverPort())) return;
            QJsonObject newer = signIn(3600);
            newer["claudeAiOauth"] = QJsonObject{{"accessToken", "newer"}, {"refreshToken", "newer-refresh"},
                                                 {"expiresAt", msFromNow(3600)}};
            QVERIFY(anthropic.write(newer));
            socket->write(httpResponse("200 OK", "application/json",
                                       R"({"access_token":"stale","refresh_token":"stale-refresh","expires_in":3600})"));
            socket->disconnectFromHost();
        });
        QCOMPARE(ClaudeCredentials::load(anthropic.path, true).accessToken, "newer");
        QCOMPARE(readJson(anthropic.path).value("claudeAiOauth")["refreshToken"], "newer-refresh");
    }

    void theBrowserSignsInAndOut()
    {
        Anthropic anthropic(R"({"access_token":"own-access","refresh_token":"own-refresh","expires_in":28800,
                                "scope":"user:inference user:profile"})");
        m_opened.clear();
        QDesktopServices::setUrlHandler(QStringLiteral("https"), this, "openUrl");
        const auto restore = qScopeGuard([] { QDesktopServices::unsetUrlHandler(QStringLiteral("https")); });
        AccountSettings accounts;
        accounts.claudeSignIn = SignInMethod::Speecher;
        QCOMPARE(AnthropicAuthProvider(accounts).resolve(false).error, "Sign in to Claude on Models.");

        BrowserSignIn &account = *BrowserSignIn::claude();
        account.signIn();
        QVERIFY2(account.signingIn(), qPrintable(account.error()));
        const QUrlQuery asked(m_opened);
        const auto value = [&asked](const char *name) { return asked.queryItemValue(QLatin1String(name), QUrl::FullyDecoded); };
        const int port = QUrl(value("redirect_uri")).port();
        QCOMPARE(m_opened.toString(QUrl::FullyEncoded),
                 QStringLiteral("https://claude.com/cai/oauth/authorize?code=true"
                                "&client_id=9d1c250a-e61b-44d9-88ed-5944d1962f5e&response_type=code"
                                "&redirect_uri=http%3A%2F%2Flocalhost%3A%1%2Fcallback"
                                "&scope=org%3Acreate_api_key%20user%3Aprofile%20user%3Ainference%20user%3Asessions%3Aclaude_code"
                                "%20user%3Amcp_servers%20user%3Afile_upload&code_challenge=")
                         .replace(QStringLiteral("%1"), QString::number(port))
                     + value("code_challenge") + "&code_challenge_method=S256&state=" + value("state"));

        const QUrl redirect(value("redirect_uri"));
        QCOMPARE(visitCallback(redirect, "code=stolen&state=someone-elses"), "HTTP/1.1 400 Bad Request");
        QCOMPARE(visitCallback(redirect, "code=the-code&state=" + value("state").toLatin1()), "HTTP/1.1 200 OK");
        QTRY_VERIFY(!account.signingIn());
        QCOMPARE(account.error(), QString());

        QJsonObject exchange = anthropic.server.jsonBody(0);
        const QByteArray verifier = exchange.take("code_verifier").toString().toLatin1();
        QCOMPARE(QString::fromLatin1(QCryptographicHash::hash(verifier, QCryptographicHash::Sha256)
                                         .toBase64(QByteArray::Base64UrlEncoding | QByteArray::OmitTrailingEquals)),
                 value("code_challenge"));
        QCOMPARE(exchange, (QJsonObject{{"grant_type", "authorization_code"}, {"code", "the-code"},
                                        {"redirect_uri", QStringLiteral("http://localhost:%1/callback").arg(port)},
                                        {"client_id", "9d1c250a-e61b-44d9-88ed-5944d1962f5e"}, {"state", value("state")}}));

        QCOMPARE(AnthropicAuthProvider(accounts).resolve(false).accessToken, "own-access");
        const QString path = ClaudeCredentials::ownPath();
        QJsonObject saved = readJson(path);
        QJsonObject oauth = saved["claudeAiOauth"].toObject();
        QCOMPARE(oauth["scopes"].toArray(), (QJsonArray{"user:inference", "user:profile"}));
#ifdef Q_OS_UNIX
        QCOMPARE(QFile::permissions(path) & (QFile::ReadGroup | QFile::ReadOther), QFile::Permissions());
#endif
        // It renews like Claude Code's, with the scopes it signed in with.
        oauth["expiresAt"] = msFromNow(-60);
        saved["claudeAiOauth"] = oauth;
        QFile file(path);
        QVERIFY(file.open(QIODevice::WriteOnly) && file.write(QJsonDocument(saved).toJson()) > 0);
        file.close();
        QVERIFY(AnthropicAuthProvider(accounts).resolve(true).ok);
        QCOMPARE(anthropic.server.jsonBody(1)["scope"],
                 "user:profile user:inference user:sessions:claude_code user:mcp_servers user:file_upload");
        account.signOut();
        QVERIFY(!AnthropicAuthProvider(accounts).resolve(false).ok);
    }

    // Canceled while Anthropic answers, it leaves the sign-in saved since.
    void aCanceledBrowserSignInSavesNothing()
    {
        QTcpServer server;
        QVERIFY(server.listen(QHostAddress::LocalHost));
        qputenv("SPEECHER_CLAUDE_TOKEN_URL", QStringLiteral("http://127.0.0.1:%1/token").arg(server.serverPort()).toUtf8());
        QDesktopServices::setUrlHandler(QStringLiteral("https"), this, "openUrl");
        const QString path = ClaudeCredentials::ownPath();
        const auto restore = qScopeGuard([path] {
            qunsetenv("SPEECHER_CLAUDE_TOKEN_URL");
            QDesktopServices::unsetUrlHandler(QStringLiteral("https"));
            QFile::remove(path);
        });
        QPointer<QTcpSocket> exchange;
        connect(&server, &QTcpServer::newConnection, this, [&] {
            QTcpSocket *socket = server.nextPendingConnection();
            if (isRequestFor(readHttpRequest(socket, 1000), server.serverPort())) exchange = socket;
        });

        BrowserSignIn &account = *BrowserSignIn::claude();
        account.signIn();
        QVERIFY2(account.signingIn(), qPrintable(account.error()));
        const QUrlQuery canceled(m_opened);
        QTcpSocket late;
        late.connectToHost(QHostAddress::LocalHost,
                           quint16(QUrl(canceled.queryItemValue("redirect_uri", QUrl::FullyDecoded)).port()));
        QTRY_COMPARE(late.state(), QAbstractSocket::ConnectedState);
        QCoreApplication::processEvents();
        account.cancelSignIn();
        late.write("GET /callback?code=late&state=" + canceled.queryItemValue("state").toLatin1() + " HTTP/1.1\r\n\r\n");
        QTRY_VERIFY(late.canReadLine());
        QCOMPARE(late.readLine(), "HTTP/1.1 400 Bad Request\r\n");

        account.signIn();
        const QUrlQuery asked(m_opened);
        QTcpSocket browser;
        browser.connectToHost(QHostAddress::LocalHost,
                              quint16(QUrl(asked.queryItemValue(QStringLiteral("redirect_uri"), QUrl::FullyDecoded)).port()));
        browser.write("GET /callback?code=the-code&state=" + asked.queryItemValue(QStringLiteral("state")).toLatin1()
                      + " HTTP/1.1\r\nHost: localhost\r\n\r\n");
        QTRY_VERIFY(exchange);
        account.cancelSignIn();
        QVERIFY(!account.signingIn());

        QDir().mkpath(QFileInfo(path).path());
        QFile newer(path);
        QVERIFY(newer.open(QIODevice::WriteOnly) && newer.write(QJsonDocument(signIn(3600)).toJson()) > 0);
        newer.close();
        exchange->write(httpResponse("200 OK", "application/json",
                                     R"({"access_token":"canceled","refresh_token":"canceled","expires_in":3600})"));
        exchange->disconnectFromHost();
        QTest::qWait(500);
        QCOMPARE(readJson(path).value("claudeAiOauth")["accessToken"], "old-access");
        QCOMPARE(account.error(), QString());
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

    void openUrl(const QUrl &url) { m_opened = url; }

private:
#ifdef Q_OS_MACOS
    static QByteArray serviceFor(const QString &directory)
    {
        return "Claude Code-credentials-" + QCryptographicHash::hash(directory.toUtf8(), QCryptographicHash::Sha256).toHex().left(8);
    }
#endif
    QUrl m_opened;
};

SPEECHER_TEST_SUITE(claude_credentials, ClaudeCredentialTests)

#include "test_claude_credentials.moc"
