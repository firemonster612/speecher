#include "common/test_prelude.h"
#include "common/test_auth.h"
#include "common/test_http.h"
#include "providers/OpenAiTranscriptRefiner.h"

#include <QScopeGuard>

using namespace speecher::test;

class RefinerAuthTests : public QObject {
    Q_OBJECT

private slots:
    void refinersUseRemoteCliproxyServerWhenBaseUrlSet_data()
    {
        QTest::addColumn<QString>("path");
        QTest::newRow("origin") << QString();
        QTest::newRow("api-base") << QStringLiteral("/v1");
    }

    void refinersUseRemoteCliproxyServerWhenBaseUrlSet()
    {
        QFETCH(QString, path);
        FakeServer claudeServer;
        FakeServer codexServer;
        const RefinementSettings settings;
        const RefinementContext context;

        // No local account files anywhere near these paths: remote mode must not need them.
        AccountSettings accounts;
        accounts.cliproxyApiKey = QStringLiteral("proxy-key");
        accounts.cliproxyOauthDir = QStringLiteral("/nonexistent/cliproxy/oauth");

        accounts.cliproxyBaseUrl = claudeServer.origin() + path;
        accounts.anthropicAuthMode = AnthropicAuthMode::Cliproxy;
        AnthropicTranscriptRefiner anthropic;
        anthropic.refine(QStringLiteral("hello there"), {}, context, settings, accounts);
        QTRY_VERIFY_WITH_TIMEOUT(!claudeServer.requests.isEmpty(), 2000);
        anthropic.cancel();
        QVERIFY(claudeServer.requests.first().startsWith("POST /v1/messages"));
        QVERIFY(headersOf(claudeServer.requests.first()).contains("authorization: bearer proxy-key"));

        accounts.cliproxyBaseUrl = codexServer.origin() + path;
        accounts.openAiAuthMode = OpenAiAuthMode::Cliproxy;
        OpenAiTranscriptRefiner openAi(nullptr);
        openAi.refine(QStringLiteral("hello there"), {}, context, settings, accounts);
        QTRY_VERIFY_WITH_TIMEOUT(!codexServer.requests.isEmpty(), 2000);
        openAi.cancel();
        QVERIFY(codexServer.requests.first().startsWith("POST /v1/responses"));
        QVERIFY(headersOf(codexServer.requests.first()).contains("authorization: bearer proxy-key"));
    }

    void openAiRefinementIgnoresLocalProxyTokens()
    {
        QTemporaryDir dir;
        const QString file = QStringLiteral("codex-selected@example.com.json");
        QVERIFY(writeCliProxyAccount(dir.path(), file, QStringLiteral("codex"), QStringLiteral("speech-token"),
                                     QDateTime::currentDateTimeUtc().addSecs(3600)));
        AccountSettings accounts;
        accounts.openAiAuthMode = OpenAiAuthMode::Cliproxy;
        accounts.openAiCliproxyAccount = file;
        accounts.cliproxyOauthDir = dir.path();
        QVERIFY(OpenAiAuthProvider::usesChatGptPlan(accounts));
        const auto auth = OpenAiAuthProvider::forRefinement(nullptr, accounts).resolve();
        QVERIFY(!auth.ok);
        QVERIFY(auth.bearerToken.isEmpty());
    }

    void openAiRefreshJobHandsOverTheSelectedKey()
    {
        const QByteArray previousKey = qgetenv("OPENAI_API_KEY");
        const auto restore = qScopeGuard([&] {
            previousKey.isNull() ? qunsetenv("OPENAI_API_KEY") : qputenv("OPENAI_API_KEY", previousKey);
        });
        qputenv("OPENAI_API_KEY", "sk-fake");
        OpenAiTranscriptRefiner refiner(nullptr);
        const auto job = refiner.createRefreshJob({}, {});
        QVERIFY(job);
        const auto failure = job->run();
        QVERIFY(!failure);
        job->apply(failure);
        qunsetenv("OPENAI_API_KEY");
        QVERIFY(!refiner.prepare({}, {}));

        // A later preparation must not reuse what a previous job handed over.
        job->apply(failure);
        AccountSettings accounts;
        accounts.openAiAuthMode = OpenAiAuthMode::Env;
        QVERIFY(!refiner.createRefreshJob({}, accounts));
        QVERIFY(refiner.prepare({}, accounts));
    }

    void remoteCliproxyWithoutKeyFailsWithClearMessage()
    {
        RefinementSettings settings;
        AccountSettings accounts;
        accounts.cliproxyBaseUrl = QStringLiteral("http://127.0.0.1:1");
        accounts.anthropicAuthMode = AnthropicAuthMode::Cliproxy;
        RefinementContext context;

        AnthropicTranscriptRefiner refiner;
        QSignalSpy failed(&refiner, &TranscriptRefiner::failed);
        refiner.refine(QStringLiteral("hello"), {}, context, settings, accounts);
        QTRY_COMPARE_WITH_TIMEOUT(failed.count(), 1, 1000);
        QVERIFY(failed.first().first().value<ProviderFailure>().message.contains(QStringLiteral("cliproxy/apiKey")));
    }
};

SPEECHER_TEST_SUITE(refiner_auth, RefinerAuthTests)

#include "test_refiner_auth.moc"
