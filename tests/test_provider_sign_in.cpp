#include "common/test_suites.h"
#include "common/test_auth.h"
#include "common/test_http.h"

#include "core/AppSettings.h"
#include "core/SettingsStore.h"
#include "providers/AnthropicTranscriptRefiner.h"
#include "providers/ClaudeSpeechTranscriber.h"
#include "providers/CliProxyCredentials.h"
#include "providers/CodexSpeechTranscriber.h"
#include "providers/OpenAiTranscriptRefiner.h"
#include "providers/ProviderSignIn.h"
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

SPEECHER_TEST_SUITE(provider_sign_in, ProviderSignInTests)

#include "test_provider_sign_in.moc"
