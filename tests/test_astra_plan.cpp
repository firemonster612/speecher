#include "providers/AstraPlanTranscriber.h"
#include "providers/ChatGptAccount.h"
#include "providers/PreparationRunner.h"
#include "providers/OpenAiTranscriptRefiner.h"

#include <QDesktopServices>
#include <QJsonArray>
#include <QJsonDocument>
#include <QSignalSpy>
#include <QStandardPaths>
#include <QTest>
#include <QUuid>

#include <iostream>

using namespace speecher;

namespace {

// The same executable acts as a stdio helper, including on Windows without
// a scripting runtime. A marker stands in for Codex's private sign-in.
int serve()
{
    const QString home = qEnvironmentVariable("CODEX_HOME");
    if (!home.endsWith("/astra-speech") || qEnvironmentVariableIsSet("OPENAI_API_KEY")
        || qEnvironmentVariableIsSet("OPENAI_BASE_URL")) return 1;
    QFile marker(home + "/test-account");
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
    bool retry = false;
    for (std::string line; std::getline(std::cin, line);) {
        const auto request = QJsonDocument::fromJson(QByteArray::fromStdString(line)).object();
        const auto method = request.value("method").toString();
        if (method == "initialized") continue;
        const auto params = request.value("params").toObject();
        QJsonObject result;
        if (method == "account/read") {
            if (marker.exists()) result.insert("account", QJsonObject{{"type", "chatgpt"}, {"email", "test@example.invalid"}});
            if (startedLogin && loginMode == "delay-read") {
                delayedRead = {{"id", request.value("id")}, {"result", result}};
                send(accountUpdated);
                continue;
            }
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
        if (method == "turn/start" && textTurn) {
            const auto input = params.value("input").toArray();
            if (input.size() != 1 || input.first().toObject().value("type") != "text") return 7;
            const QJsonObject item{{"type", "agentMessage"}, {"text", "    Corrected text.\n"}};
            send({{"method", "item/completed"}, {"params", QJsonObject{
                {"threadId", "sample"}, {"turnId", "turn"}, {"item", item}}}});
            const QJsonObject turn{{"id", "turn"}, {"status", "completed"}};
            send({{"method", "turn/completed"}, {"params", QJsonObject{{"threadId", "sample"}, {"turn", turn}}}});
        }
        if (method == "account/login/start" && loginMode != "pending") {
            if (!marker.open(QIODevice::WriteOnly)) return 4;
            marker.close();
            if (loginMode == "delay-completion") send(accountUpdated);
            else loginCompleted(true);
        }
        if (method == "account/login/cancel" && loginMode != "delay-read") {
            loginCompleted(marker.exists());
        }
    }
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

        account->check();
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
        cleanup.refine("signed out", {}, {}, {}, {});
        QTRY_COMPARE(errors.size(), 2);
        QCOMPARE(errors.last().first().value<ProviderFailure>().kind, ProviderFailureKind::Authentication);
        QCOMPARE(answers.size(), 1);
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
    QCoreApplication app(argc, argv);
    AstraPlanTests tests;
    return QTest::qExec(&tests, argc, argv);
}

#include "test_astra_plan.moc"
