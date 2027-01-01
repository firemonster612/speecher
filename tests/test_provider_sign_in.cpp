#include "common/test_suites.h"
#include "common/test_auth.h"
#include "common/test_http.h"

#include "core/AppSettings.h"
#include "core/ProviderReadiness.h"
#include "providers/AnthropicTranscriptRefiner.h"
#include "providers/ClaudeSpeechTranscriber.h"
#include "providers/CliProxyCredentials.h"
#include "providers/CodexSpeechTranscriber.h"
#include "providers/OpenAiTranscriptRefiner.h"
#include "providers/SignInCheck.h"

#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>
#include <QScopeGuard>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTemporaryDir>

using namespace speecher;
using namespace speecher::test;

// What a provider's sign-in is found to be before it is used, and its renewal.
class ProviderSignInTests : public QObject {
    Q_OBJECT

private slots:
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
        qputenv("SPEECHER_CLAUDE_TOKEN_URL", tokenUrl);
        qputenv("SPEECHER_CLIPROXY_CODEX_TOKEN_URL", tokenUrl);
        const auto restoreEnv = qScopeGuard([] {
            qunsetenv("SPEECHER_CLAUDE_TOKEN_URL");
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

        accounts.chatGptSignIn = SignInMethod::Cliproxy;
        accounts.cliproxyOauthDir = dir.path();
        QVERIFY(writeCliProxyAccount(dir.path(), QStringLiteral("codex-a@example.com.json"),
                                     QStringLiteral("codex"), QStringLiteral("stale-token"), expired));
        const std::optional<ProviderFailure> codex = CodexSpeechTranscriber().prepare({}, accounts);
        QVERIFY(codex);
        QCOMPARE(codex->kind, kind);
        QCOMPARE(codex->httpStatus, httpStatus);
    }

    // A failure under the ChatGPT sign-in a dictation started with says
    // nothing about the one chosen since, for speech or for cleanup.
    void aNewerChatGptSignInIsNotTheOneTurnedDown()
    {
        AccountSettings before;
        before.chatGptSignIn = SignInMethod::Cli;
        AccountSettings now = before;
        now.chatGptSignIn = SignInMethod::Speecher;
        for (const char *id : {"codex", "chatgpt-astra", "openai"}) {
            QVERIFY2(signInDescribes(QLatin1String(id), before, before), id);
            QVERIFY2(!signInDescribes(QLatin1String(id), before, now), id);
        }
    }

    void missingSignInIsUnavailable()
    {
        QTemporaryDir dir;
        AccountSettings accounts;
        accounts.chatGptSignIn = SignInMethod::Cliproxy;
        accounts.cliproxyOauthDir = dir.path();
        const std::optional<ProviderFailure> codex = CodexSpeechTranscriber().prepare({}, accounts);
        QVERIFY(codex);
        QCOMPARE(codex->kind, ProviderFailureKind::Unavailable);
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
        accounts.chatGptSignIn = SignInMethod::Cli;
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
        OpenAiTranscriptRefiner openAi;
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

    // A renewal that fails leaves the sign-in due as last read, so the next
    // session renews again rather than open with the expired token.
    void aFailedCliproxyRenewalKeepsTheSignInDue()
    {
        qputenv("SPEECHER_CLAUDE_TOKEN_URL", "http://127.0.0.1:1/token");
        const auto restoreEnv = qScopeGuard([] { qunsetenv("SPEECHER_CLAUDE_TOKEN_URL"); });
        QTemporaryDir dir;
        QVERIFY(writeCliProxyAccount(dir.path(), QStringLiteral("claude-a@example.com.json"), QStringLiteral("claude"),
                                     QStringLiteral("stale-token"), QDateTime::currentDateTimeUtc().addSecs(-60)));

        ClaudeSpeechTranscriber speech;
        AccountSettings accounts;
        accounts.claudeSignIn = SignInMethod::Cliproxy;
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
        accounts.claudeSignIn = SignInMethod::Cliproxy;
        accounts.cliproxyOauthDir = dir.path();
        QVERIFY(speech.createPrepareJob({}, accounts)->run());
        QVERIFY(speech.requiresRefresh({}, accounts));
    }

    // What the Accounts page shows of each service, read without renewing.
    void signInChecksSayWhatEachServiceHas()
    {
        QTemporaryDir dir;
        AccountSettings accounts;
        accounts.cliproxyOauthDir = dir.path();
        accounts.claudeSignIn = SignInMethod::Cliproxy;

        SignInCheck cliproxy = checkSignIn(SignInService::CliProxy, accounts);
        QCOMPARE(cliproxy.state, SignInState::Missing);
        QCOMPARE(cliproxy.directory, dir.path());

        // A file dictation would refuse is no sign-in, and says why.
        QFile tokenless(dir.filePath(QStringLiteral("claude-a@example.com.json")));
        QVERIFY(tokenless.open(QIODevice::WriteOnly));
        tokenless.write(R"({"type": "claude"})");
        tokenless.close();
        cliproxy = checkSignIn(SignInService::CliProxy, accounts);
        QCOMPARE(cliproxy.state, SignInState::Missing);
        QCOMPARE(cliproxy.detail, QStringLiteral("No access token in CLI Proxy API account claude-a@example.com.json"));
        QCOMPARE(cliproxy.files.value(QStringLiteral("claude")).value(0).problem, cliproxy.detail);

        // An expired token is expired, not missing: a refresh may renew it.
        QVERIFY(writeCliProxyAccount(dir.path(), QStringLiteral("claude-a@example.com.json"),
                                     QStringLiteral("claude"), QStringLiteral("token"),
                                     QDateTime::currentDateTimeUtc().addSecs(-60)));
        QCOMPARE(checkSignIn(SignInService::CliProxy, accounts).state, SignInState::Expired);
        // Dictation renews it, so Claude is signed in.
        QCOMPARE(checkSignIn(SignInService::Anthropic, accounts).state, SignInState::SignedIn);

        QVERIFY(writeCliProxyAccount(dir.path(), QStringLiteral("claude-a@example.com.json"),
                                     QStringLiteral("claude"), QStringLiteral("token"),
                                     QDateTime::currentDateTimeUtc().addSecs(3600)));
        QCOMPARE(checkSignIn(SignInService::CliProxy, accounts).state, SignInState::SignedIn);
        QCOMPARE(checkSignIn(SignInService::Anthropic, accounts).state, SignInState::SignedIn);
    }

    void eachClaudeSignInSaysWhatIsMissing()
    {
        QTemporaryDir dir;
        AccountSettings accounts;
        accounts.cliproxyOauthDir = dir.path();
        accounts.claudeCredentialsPath = dir.filePath(QStringLiteral("credentials.json"));
        const auto check = [&accounts](SignInMethod method) {
            accounts.claudeSignIn = method;
            return checkSignIn(SignInService::Anthropic, accounts);
        };
        QCOMPARE(check(SignInMethod::Speecher).detail, QString());
        QCOMPARE(check(SignInMethod::Cli).detail, QStringLiteral("Run claude and use /login to sign in to Claude."));
        QCOMPARE(check(SignInMethod::Cliproxy).detail,
                 QStringLiteral("No CLI Proxy API claude accounts found in %1").arg(dir.path()));
        // An expired token counts while a refresh token can renew it.
        const QDateTime expired = QDateTime::currentDateTimeUtc().addSecs(-60);
        QVERIFY(writeJsonCredentials(accounts.claudeCredentialsPath, QStringLiteral("t"), expired));
        QCOMPARE(check(SignInMethod::Cli).state, SignInState::Missing);
        QVERIFY(writeJsonCredentials(accounts.claudeCredentialsPath, QStringLiteral("t"), expired, QStringLiteral("r")));
        QCOMPARE(check(SignInMethod::Cli).state, SignInState::SignedIn);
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
        AccountSettings accounts;
        accounts.cliproxyOauthDir = dir.path();
        accounts.openAiCliproxyAccount = chosen;
        accounts.chatGptSignIn = SignInMethod::Cliproxy;

        QCOMPARE(renewSignIn(SignInService::CliProxy, accounts).state, SignInState::SignedIn);
        QCOMPARE(server.requests.size(), 1);
        QVERIFY(CliProxyCredentials::load(dir.path(), codex, chosen).ok);
        QVERIFY(CliProxyCredentials::accountNeedsRefresh(dir.path(), codex, other));

        QTemporaryDir claudeDir;
        const QString claude = QStringLiteral("claude-a@example.com.json");
        QFile noRefresh(claudeDir.filePath(claude));
        QVERIFY(noRefresh.open(QIODevice::WriteOnly));
        noRefresh.write(QJsonDocument(QJsonObject{{QStringLiteral("type"), QStringLiteral("claude")},
                                                  {QStringLiteral("access_token"), QStringLiteral("token")},
                                                  {QStringLiteral("expired"), expired.toString(Qt::ISODate)}})
                            .toJson());
        noRefresh.close();
        accounts.cliproxyOauthDir = claudeDir.path();
        accounts.anthropicCliproxyAccount = claude;
        accounts.claudeSignIn = SignInMethod::Cliproxy;
        const SignInCheck stillExpired = renewSignIn(SignInService::CliProxy, accounts);
        QCOMPARE(stillExpired.state, SignInState::Expired);
        QVERIFY(!stillExpired.detail.isEmpty());
    }

    // Claude and Gemini sign in some other way here, so their account files
    // are CLI Proxy API's alone.
    void renewingLeavesAccountsSpeecherDoesNotUse()
    {
        FakeServer server;
        const QByteArray tokenUrl = (server.origin() + QStringLiteral("/token")).toUtf8();
        qputenv("SPEECHER_CLAUDE_TOKEN_URL", tokenUrl);
        qputenv("SPEECHER_ANTIGRAVITY_TOKEN_URL", tokenUrl);
        const auto restore = qScopeGuard([] {
            qunsetenv("SPEECHER_CLAUDE_TOKEN_URL");
            qunsetenv("SPEECHER_ANTIGRAVITY_TOKEN_URL");
        });
        QTemporaryDir dir;
        const QDateTime expired = QDateTime::currentDateTimeUtc().addSecs(-60);
        QVERIFY(writeCliProxyAccount(dir.path(), QStringLiteral("claude-a.json"), QStringLiteral("claude"),
                                     QStringLiteral("a"), expired));
        // Without a refresh token a Gemini account counts as expired.
        QFile gemini(dir.filePath(QStringLiteral("antigravity-a.json")));
        QVERIFY(gemini.open(QIODevice::WriteOnly));
        gemini.write(R"({"type":"antigravity","access_token":"b","expired":"2020-01-01T00:00:00Z"})");
        gemini.close();
        AccountSettings accounts;
        accounts.cliproxyOauthDir = dir.path();
        accounts.claudeSignIn = SignInMethod::Cli;
        accounts.geminiSignIn = SignInMethod::Cli;

        const SignInCheck check = renewSignIn(SignInService::CliProxy, accounts);
        QCOMPARE(check.state, SignInState::Expired);
        QCOMPARE(check.detail, QString());
        QCOMPARE(server.requests.size(), 0);
    }
};

SPEECHER_TEST_SUITE(provider_sign_in, ProviderSignInTests)

#include "test_provider_sign_in.moc"
