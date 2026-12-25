#include "common/test_auth.h"
#include "common/test_http.h"
#include "core/ChatGptProfile.h"
#include "providers/AstraPlanTranscriber.h"
#include "providers/ChatGptAccount.h"
#include "providers/OpenAiAuthProvider.h"
#include "providers/PreparationRunner.h"
#include "providers/OpenAiTranscriptRefiner.h"

#include <QDesktopServices>
#include <QDir>
#include <QJsonArray>
#include <QJsonDocument>
#include <QProcess>
#include <QScopeGuard>
#include <QSignalSpy>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QTest>
#include <QUuid>

#include <iostream>
#include <utility>

using namespace speecher;

namespace {

const QString speecherToken = QStringLiteral("speecher-token");

// The tokens of a Codex auth.json.
QJsonObject codexTokens(const QString &path)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) return {};
    return QJsonDocument::fromJson(file.readAll()).object().value("tokens").toObject();
}

bool writeCodexLogin(const QString &path, const QString &accessToken)
{
    QFile file(path);
    const QJsonObject tokens{{"access_token", accessToken}, {"account_id", "account-" + accessToken}};
    return file.open(QIODevice::WriteOnly)
        && file.write(QJsonDocument(QJsonObject{{"tokens", tokens}}).toJson()) > 0;
}

// The same executable acts as a stdio helper, including on Windows without
// a scripting runtime. On Speecher's profile an auth.json stands in for
// Codex's browser sign-in. On an empty home of its own it takes the tokens
// of the Codex CLI login SPEECHER_TEST_CODEX_AUTH_PATH holds, and on the
// first thread with SPEECHER_TEST_REFRESH set asks for them renewed.
int serve()
{
    const QString home = qEnvironmentVariable("CODEX_HOME");
    const bool profile = home.endsWith("/astra-speech");
    if ((!profile && !QDir(home).isEmpty()) || qEnvironmentVariableIsSet("OPENAI_API_KEY")
        || qEnvironmentVariableIsSet("OPENAI_BASE_URL")) return 1;
    QFile marker(home + "/auth.json");
    const QString cliLogin = qEnvironmentVariable("SPEECHER_TEST_CODEX_AUTH_PATH");
    bool experimental = false;
    bool tokenLogin = false;
    bool refresh = qEnvironmentVariableIsSet("SPEECHER_TEST_REFRESH");
    const auto send = [](const QJsonObject &object) {
        std::cout << QJsonDocument(object).toJson(QJsonDocument::Compact).constData() << std::endl;
    };
    const auto loginMode = qgetenv("SPEECHER_TEST_LOGIN_MODE");
    const auto loginCompleted = [&](bool success) {
        send({{"method", "account/login/completed"}, {"params", QJsonObject{{"loginId", "test-id"}, {"success", success}}}});
    };
    const QJsonObject accountUpdated{{"method", "account/updated"}, {"params", QJsonObject{{"authMode", "chatgpt"}}}};
    QJsonObject delayedRead;
    bool startedLogin = false;
    bool textTurn = false;
    const bool echoAudioEffort = qEnvironmentVariableIsSet("SPEECHER_TEST_ECHO_AUDIO_EFFORT");
    bool retry = false;
    for (std::string line; std::getline(std::cin, line);) {
        const auto request = QJsonDocument::fromJson(QByteArray::fromStdString(line)).object();
        const auto method = request.value("method").toString();
        if (method == "initialized") continue;
        const auto params = request.value("params").toObject();
        QJsonObject result;
        if (method == "initialize") {
            experimental = params.value("capabilities").toObject().value("experimentalApi").toBool();
        } else if (method == "account/read") {
            if (profile ? marker.exists() : tokenLogin)
                result.insert("account", QJsonObject{{"type", "chatgpt"}, {"email", "test@example.invalid"}});
            if (startedLogin && loginMode == "delay-read") {
                delayedRead = {{"id", request.value("id")}, {"result", result}};
                send(accountUpdated);
                continue;
            }
        } else if (method == "account/login/start" && params.value("type") == "chatgptAuthTokens") {
            const QJsonObject tokens = codexTokens(cliLogin);
            if (profile || !experimental || params.value("accessToken") != tokens.value("access_token")
                || params.value("chatgptAccountId") != tokens.value("account_id")) return 10;
            tokenLogin = true;
            send({{"id", request.value("id")}, {"result", QJsonObject{{"type", "chatgptAuthTokens"}}}});
            send({{"method", "account/login/completed"}, {"params", QJsonObject{{"loginId", QJsonValue()}, {"success", true}}}});
            send({{"method", "account/updated"}, {"params", QJsonObject{{"authMode", "chatgptAuthTokens"}}}});
            continue;
        } else if (method == "account/login/start") {
            startedLogin = true;
            result = {{"loginId", "test-id"}, {"authUrl", "https://auth.openai.com/test"}};
        } else if (method == "account/login/cancel") {
            if (!startedLogin || params.value("loginId").toString() != "test-id") return 8;
            result = {{"status", marker.exists() ? "notFound" : "canceled"}};
        } else if (method == "account/logout") {
            if (!marker.remove()) return 2;
            if (!delayedRead.isEmpty()) send(delayedRead);
        } else if (method == "model/list") {
            const QJsonObject astra{{"model", "gpt-6.3-astra"}, {"inputModalities", QJsonArray{"text", "audio"}}};
            result = {{"data", QJsonArray{astra}}};
        } else if (method == "thread/start") {
            if (!params.value("ephemeral").toBool()) return 5;
            if (std::exchange(refresh, false)) {
                // The CLI renews its login meanwhile, so the answer must read it again.
                const QJsonValue previousAccount = codexTokens(cliLogin).value("account_id");
                if (!writeCodexLogin(cliLogin, "rotated-token")) return 9;
                send({{"id", "refresh"}, {"method", "account/chatgptAuthTokens/refresh"},
                      {"params", QJsonObject{{"reason", "unauthorized"}, {"previousAccountId", previousAccount}}}});
                std::getline(std::cin, line);
                const auto answer = QJsonDocument::fromJson(QByteArray::fromStdString(line)).object();
                const QJsonObject renewed = answer.value("result").toObject();
                if (answer.value("id") != "refresh" || renewed.value("accessToken") != "rotated-token"
                    || renewed.value("chatgptAccountId") != "account-rotated-token") return 9;
            }
            textTurn = params.value("model").toString() == "gpt-6-luna";
            if (textTurn) {
                if (params.value("serviceTier").toString() != (retry ? "default" : "priority")) return 6;
                if (!retry) {
                    retry = true;
                    send({{"id", request.value("id")}, {"error", QJsonObject{{"message", "Unsupported service_tier"}}}});
                    continue;
                }
                retry = false;
            }
            result = {{"thread", QJsonObject{{"id", "sample"}}}};
        } else if (method == "turn/start") {
            result = {{"turn", QJsonObject{{"id", "turn"}}}};
        } else if (method != "initialize" && method != "thread/unsubscribe") return 3;
        send({{"id", request.value("id")}, {"result", result}});
        if (method == "turn/start" && (textTurn || echoAudioEffort)) {
            const auto input = params.value("input").toArray();
            if (textTurn && (input.size() != 1 || input.first().toObject().value("type") != "text")) return 7;
            const QJsonValue reply = textTurn ? QJsonValue("    Corrected text.\n") : params.value("effort");
            QJsonObject item{{"type", "agentMessage"}, {"text", reply}};
            if (!textTurn) item.insert("phase", "final_answer");
            send({{"method", "item/completed"}, {"params", QJsonObject{
                {"threadId", "sample"}, {"turnId", "turn"}, {"item", item}}}});
            const QJsonObject turn{{"id", "turn"}, {"status", "completed"}};
            send({{"method", "turn/completed"}, {"params", QJsonObject{{"threadId", "sample"}, {"turn", turn}}}});
        }
        if (method == "account/login/start" && loginMode != "pending") {
            if (!writeCodexLogin(marker.fileName(), speecherToken)) return 4;
            if (loginMode == "delay-completion") send(accountUpdated);
            else loginCompleted(true);
        }
        if (method == "account/login/cancel" && loginMode != "delay-read") {
            loginCompleted(marker.exists());
        }
    }
    return 0;
}

// Quits, once told to on stdin, while it renews the CLI Proxy API sign-in in
// directory.
int quitWhileRenewing(int argc, char **argv)
{
    QStandardPaths::setTestModeEnabled(true);
    QCoreApplication app(argc, argv);
    AccountSettings accounts;
    accounts.chatGptSignIn = ChatGptSignIn::Cliproxy;
    accounts.cliproxyOauthDir = app.arguments().at(2);
    ChatGptAccount::instance()->check(accounts);
    std::string line;
    std::getline(std::cin, line);
    std::cout << "quitting" << std::endl;
    return 0;
}

} // namespace

class AstraPlanTests : public QObject {
    Q_OBJECT

private slots:
    void initTestCase()
    {
        QStandardPaths::setTestModeEnabled(true);
        QCoreApplication::setApplicationName("speecher-astra-" + QUuid::createUuid().toString(QUuid::Id128));
        qputenv("SPEECHER_TEST_CODEX_EXECUTABLE", QFile::encodeName(QCoreApplication::applicationFilePath()));
        qputenv("OPENAI_API_KEY", "sk-unused-test-key");
        qputenv("OPENAI_BASE_URL", "https://example.invalid");
        QDesktopServices::setUrlHandler("https", this, "browser");
    }

    void browser(const QUrl &url) { opened = url; }

    void cancelLoginBeforeBrowserCompletes()
    {
        auto *account = ChatGptAccount::instance();
        opened.clear();
        qputenv("SPEECHER_TEST_LOGIN_MODE", "pending");
        account->signIn();
        qunsetenv("SPEECHER_TEST_LOGIN_MODE");
        QTRY_COMPARE(opened, QUrl("https://auth.openai.com/test"));
        QVERIFY(account->signingIn());
        account->cancelSignIn();
        QVERIFY(!account->signingIn());
        QVERIFY(account->busy());
        QTRY_VERIFY(!account->busy());
        QVERIFY(account->error().isEmpty());
        QVERIFY(!account->signedIn());
        QVERIFY(!OpenAiAuthProvider::usesChatGptPlan({}));
        QCOMPARE(OpenAiAuthProvider::forRefinement(nullptr, {}).resolve().source, OpenAiAuthMode::Env);
    }

    void cancelLoginAfterAccountIsSaved_data()
    {
        QTest::addColumn<QByteArray>("loginMode");
        QTest::newRow("before-completion") << QByteArray("delay-completion");
        QTest::newRow("while-reading-account") << QByteArray("delay-read");
    }

    void cancelLoginAfterAccountIsSaved()
    {
        QFETCH(QByteArray, loginMode);
        auto *account = ChatGptAccount::instance();
        QSignalSpy notifications(account, &ChatGptAccount::notification);
        qputenv("SPEECHER_TEST_LOGIN_MODE", loginMode);
        account->signIn();
        qunsetenv("SPEECHER_TEST_LOGIN_MODE");
        QTRY_VERIFY(!notifications.isEmpty());
        QCOMPARE(notifications.first().first().toString(), QStringLiteral("account/updated"));
        account->cancelSignIn();
        QVERIFY(!account->signingIn());
        QTRY_VERIFY(!account->busy());
        QVERIFY2(account->error().isEmpty(), qPrintable(account->error()));
        QVERIFY(!account->signedIn());
        QVERIFY(!OpenAiAuthProvider::usesChatGptPlan({}));

        account->check({});
        QTRY_VERIFY(!account->busy());
        QVERIFY(!account->signedIn());
        QVERIFY(!OpenAiAuthProvider::usesChatGptPlan({}));
    }

    void signedOutFailsBeforeCapture()
    {
        AstraPlanTranscriber speech;
        PreparationRunner runner;
        QSignalSpy prepared(&runner, &PreparationRunner::speechPrepared);
        runner.prepareSpeech(speech.createPrepareJob({}, {}), {});
        QTRY_COMPARE(prepared.size(), 1);
        const auto failure = prepared.first().first().value<std::optional<ProviderFailure>>();
        QVERIFY(failure);
        QCOMPARE(failure->kind, ProviderFailureKind::Authentication);
        QVERIFY(!OpenAiAuthProvider::usesChatGptPlan({}));
    }

    void oneLoginCoversSpeechAndCleanupUntilSignOut()
    {
        auto *account = ChatGptAccount::instance();
        account->signIn();
        QTRY_VERIFY(!account->busy());
        QVERIFY2(account->signedIn(), qPrintable(account->error()));
        QCOMPARE(account->label(), QStringLiteral("test@example.invalid"));
        // Codex dictation streams with the same sign-in.
        QCOMPARE(OpenAiAuthProvider::forChatGptSignIn({}).resolve().bearerToken, speecherToken);

        ChatGptAccount existingAccount;
        opened.clear();
        existingAccount.signIn();
        QTRY_VERIFY(!existingAccount.busy());
        QVERIFY(existingAccount.signedIn());
        QVERIFY(opened.isEmpty());

        AstraPlanTranscriber speech;
        PreparationRunner runner;
        QSignalSpy prepared(&runner, &PreparationRunner::speechPrepared);
        runner.prepareSpeech(speech.createPrepareJob({}, {}), {});
        QTRY_COMPARE(prepared.size(), 1);
        QVERIFY(!prepared.first().first().value<std::optional<ProviderFailure>>());
        QVERIFY(OpenAiAuthProvider::usesChatGptPlan({}));
        AccountSettings explicitKey;
        explicitKey.openAiAuthMode = OpenAiAuthMode::Env;
        QVERIFY(!OpenAiAuthProvider::usesChatGptPlan(explicitKey));
        OpenAiTranscriptRefiner cleanup(nullptr);
        QSignalSpy answers(&cleanup, &TranscriptRefiner::completed);
        QSignalSpy errors(&cleanup, &TranscriptRefiner::failed);
        QVERIFY(!cleanup.createRefreshJob({}, {}));
        QVERIFY(!cleanup.prepare({}, {}));
        cleanup.refine("some text", {}, {}, {}, {});
        QTRY_COMPARE(answers.size() + errors.size(), 1);
        QCOMPARE(errors.size(), 0);
        QCOMPARE(answers.first().first().toString(), QStringLiteral("    Corrected text.\n"));

        QSignalSpy failed(&speech, &SpeechTranscriber::failed);
        speech.startAttempt(1, {}, {});
        speech.sendAudio(1, QByteArray(32000, 'a'));
        speech.finishInput(1);
        cleanup.refine("unfinished", {}, {}, {}, {});
        account->signOut();
        QCOMPARE(errors.size(), 1);
        QCOMPARE(errors.first().first().value<ProviderFailure>().kind, ProviderFailureKind::Authentication);
        QTRY_COMPARE(failed.size(), 1);
        QCOMPARE(failed.first().first().value<SpeechFailure>().kind, ProviderFailureKind::Authentication);
        QTRY_VERIFY(!account->busy());
        QVERIFY(!account->signedIn());
        QVERIFY(account->error().isEmpty());
        QVERIFY(OpenAiAuthProvider::usesChatGptPlan({}));
        QCOMPARE(OpenAiAuthProvider::forChatGptSignIn({}).resolve().status, OpenAiAuthProvider::signInMessage(ChatGptSignIn::Speecher));
        cleanup.refine("signed out", {}, {}, {}, {});
        QTRY_COMPARE(errors.size(), 2);
        QCOMPARE(errors.last().first().value<ProviderFailure>().kind, ProviderFailureKind::Authentication);
        QCOMPARE(answers.size(), 1);
    }

    void astraTurnUsesTheCleanupEffort_data()
    {
        QTest::addColumn<bool>("cleanup");
        QTest::addColumn<QString>("effort");
        QTest::addColumn<QString>("sentEffort");
        QTest::newRow("high") << true << "high" << "high";
        QTest::newRow("empty") << true << QString() << "low";
        QTest::newRow("verbatim") << false << QString() << "low";
    }

    void astraTurnUsesTheCleanupEffort()
    {
        QFETCH(bool, cleanup);
        QFETCH(QString, effort);
        QFETCH(QString, sentEffort);
        qputenv("SPEECHER_TEST_ECHO_AUDIO_EFFORT", "1");
        auto *account = ChatGptAccount::instance();
        const auto restore = qScopeGuard([account] {
            qunsetenv("SPEECHER_TEST_ECHO_AUDIO_EFFORT");
            account->signOut();
            QTRY_VERIFY(!account->busy());
        });
        account->signIn();
        QTRY_VERIFY(!account->busy());
        QVERIFY(account->signedIn());

        AstraPlanTranscriber speech;
        PreparationRunner runner;
        QSignalSpy prepared(&runner, &PreparationRunner::speechPrepared);
        runner.prepareSpeech(speech.createPrepareJob({}, {}), {});
        QTRY_COMPARE(prepared.size(), 1);
        QVERIFY(!prepared.first().first().value<std::optional<ProviderFailure>>());
        QSignalSpy transcripts(&speech, &SpeechTranscriber::attemptTranscript);
        QSignalSpy failed(&speech, &SpeechTranscriber::failed);
        SpeechAttemptOptions options;
        if (cleanup) {
            options.cleanup = SpeechCleanup{.style = QStringLiteral("balanced"), .effort = effort};
        }
        speech.startAttempt(1, {}, options);
        speech.sendAudio(1, QByteArray(32000, 'a'));
        speech.finishInput(1);

        QTRY_COMPARE(transcripts.size() + failed.size(), 1);
        QVERIFY2(failed.isEmpty(), qPrintable(failed.value(0).value(0).value<SpeechFailure>().message));
        QCOMPARE(transcripts.first().at(1).toString(), sentEffort);
    }

    // The Codex CLI's login is handed to a helper of its own, which reports
    // its account, runs cleanup and has its tokens renewed on request. The
    // browser sign-in stays Speecher's alone.
    void codexCliLoginRunsThroughTheHelperWithItsTokens()
    {
        QTemporaryDir directory;
        const QString login = directory.filePath("auth.json");
        QVERIFY(writeCodexLogin(login, "cli-token"));
        qputenv("SPEECHER_TEST_CODEX_AUTH_PATH", QFile::encodeName(login));
        auto *account = ChatGptAccount::instance();
        const auto restore = qScopeGuard([account] {
            qunsetenv("SPEECHER_TEST_CODEX_AUTH_PATH");
            qunsetenv("SPEECHER_TEST_REFRESH");
            account->check({});
            QTRY_VERIFY(!account->busy());
        });
        QVERIFY(QFile::remove(ChatGptProfile::planMarker()));
        AccountSettings accounts;
        accounts.chatGptSignIn = ChatGptSignIn::CodexCli;

        account->check(accounts);
        QTRY_VERIFY(!account->busy());
        QVERIFY2(account->signedIn(), qPrintable(account->error()));
        QCOMPARE(account->label(), QStringLiteral("test@example.invalid"));
        QVERIFY(ChatGptProfile::hasUsedPlan());
        account->signIn();
        QVERIFY(!account->busy());

        // A turn's own confirmation also keeps Automatic billing on the
        // plan, as a headless run never checks the account.
        QVERIFY(QFile::remove(ChatGptProfile::planMarker()));
        accounts.openAiAuthMode = OpenAiAuthMode::ChatGpt;
        qputenv("SPEECHER_TEST_REFRESH", "1");
        OpenAiTranscriptRefiner cleanup(nullptr);
        QSignalSpy answers(&cleanup, &TranscriptRefiner::completed);
        QSignalSpy errors(&cleanup, &TranscriptRefiner::failed);
        cleanup.refine("some text", {}, {}, {}, accounts);
        QTRY_COMPARE(answers.size() + errors.size(), 1);
        QVERIFY2(errors.isEmpty(), qPrintable(errors.value(0).value(0).value<ProviderFailure>().message));
        QCOMPARE(answers.first().first().toString(), QStringLiteral("    Corrected text.\n"));
        QVERIFY(ChatGptProfile::hasUsedPlan());

        QVERIFY(QFile::remove(login));
        account->check(accounts);
        QTRY_VERIFY(!account->busy());
        QVERIFY(!account->signedIn());
        // The reader's own reason, which says where to sign in.
        QVERIFY2(account->error().contains(QStringLiteral("codex login")), qPrintable(account->error()));
    }

    // Quitting waits for a renewal in flight and keeps the token it brings:
    // the old one may no longer renew.
    void quittingFinishesARenewal()
    {
        QTemporaryDir directory;
        const QString fileName = QStringLiteral("codex-a@example.com.json");
        QVERIFY(test::writeCliProxyAccount(directory.path(), fileName, "codex", "token",
                                           QDateTime::currentDateTimeUtc().addSecs(-60)));
        QTcpServer tokens;
        QVERIFY(tokens.listen(QHostAddress::LocalHost));
        QProcess quitting;
        auto env = QProcessEnvironment::systemEnvironment();
        env.insert("SPEECHER_CLIPROXY_CODEX_TOKEN_URL", QStringLiteral("http://127.0.0.1:%1/token").arg(tokens.serverPort()));
        quitting.setProcessEnvironment(env);
        quitting.start(QCoreApplication::applicationFilePath(), {"quit-while-renewing", directory.path()});
        QTRY_VERIFY(tokens.hasPendingConnections());
        QTcpSocket *renewal = tokens.nextPendingConnection();
        QTRY_VERIFY(test::hasWholeRequest(renewal));

        quitting.write("\n");
        QTRY_VERIFY(quitting.canReadLine());
        // Long enough for the application to be on its way out.
        QTest::qWait(200);
        renewal->write(test::httpResponse("200 OK", "application/json", R"({"access_token": "renewed", "expires_in": 3600})"));
        QTRY_COMPARE(quitting.state(), QProcess::NotRunning);
        QCOMPARE(quitting.exitStatus(), QProcess::NormalExit);
        QFile account(directory.filePath(fileName));
        QVERIFY(account.open(QIODevice::ReadOnly));
        QCOMPARE(QJsonDocument::fromJson(account.readAll()).object().value("access_token").toString(), "renewed");
    }

    void cleanupTestCase()
    {
        QDesktopServices::unsetUrlHandler("https");
        QString error;
        QVERIFY2(ChatGptAccount::deleteLocalData(&error), qPrintable(error));
    }

private:
    QUrl opened;
};

int main(int argc, char **argv)
{
    if (argc > 1 && QByteArray(argv[1]) == "app-server") return serve();
    if (argc > 2 && QByteArray(argv[1]) == "quit-while-renewing") return quitWhileRenewing(argc, argv);
    QCoreApplication app(argc, argv);
    AstraPlanTests tests;
    return QTest::qExec(&tests, argc, argv);
}

#include "test_astra_plan.moc"
