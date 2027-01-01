#include "common/test_prelude.h"
#include "common/test_auth.h"
#include "common/test_http.h"
#include "providers/AnthropicTranscriptRefiner.h"
#include "providers/ScreenCorrections.h"

#include <QProcessEnvironment>

using namespace speecher::test;

#ifdef Q_OS_UNIX
namespace {

// A signed-in Claude Code that runs script, or can't start without one, and
// an Anthropic that answers "Direct.".
struct ClaudeFixture {
    explicit ClaudeFixture(const QString &script)
    {
        server.route("POST /v1/messages", httpResponse("200 OK", "text/event-stream",
            "event: content_block_delta\r\n"
            "data: {\"type\":\"content_block_delta\",\"delta\":{\"type\":\"text_delta\",\"text\":\"Direct.\"}}\r\n\r\n"
            "event: message_stop\r\ndata: {\"type\":\"message_stop\"}\r\n\r\n"));
        writeFakeClaudeScript(cli, QStringLiteral("[ \"$1\" = --version ] && echo 2.1.358 && exit\necho run >> \"$0.runs\"\n")
                                       + script);
        if (script.isEmpty()) {
            QFile broken(cli);
            QVERIFY(broken.open(QIODevice::WriteOnly) && broken.write("#!/nowhere/sh\n") > 0);
        }
        qputenv("SPEECHER_TEST_CLAUDE_EXECUTABLE", QFile::encodeName(cli));
        accounts.claudeCredentialsPath = dir.filePath(QStringLiteral("credentials.json"));
        QVERIFY(writeJsonCredentials(accounts.claudeCredentialsPath, QStringLiteral("plan-token"),
                                     QDateTime::currentDateTimeUtc().addSecs(3600)));
        settings.anthropicEndpointBase = server.origin() + QStringLiteral("/v1");
    }
    ~ClaudeFixture()
    {
        previous.isNull() ? qunsetenv("SPEECHER_TEST_CLAUDE_EXECUTABLE")
                          : qputenv("SPEECHER_TEST_CLAUDE_EXECUTABLE", previous);
    }
    // How often it started.
    qsizetype runs() const
    {
        QFile file(cli + QStringLiteral(".runs"));
        return file.open(QIODevice::ReadOnly) ? file.readAll().count('\n') : 0;
    }

    const QByteArray previous = qgetenv("SPEECHER_TEST_CLAUDE_EXECUTABLE");
    QTemporaryDir dir;
    const QString cli = dir.filePath(QStringLiteral("claude"));
    FakeServer server;
    AccountSettings accounts;
    RefinementSettings settings;
};

} // namespace
#endif

class AnthropicRefinerTests : public QObject {
    Q_OBJECT

private slots:
    void aSelectionEditSendsTheDocument()
    {
        FakeServer server;
        server.route("POST /v1/messages", httpResponse("200 OK", "text/event-stream",
                                                       "event: content_block_delta\r\n"
                                                       "data: {\"type\":\"content_block_delta\",\"delta\":{\"type\":\"text_delta\",\"text\":\"edited\"}}\r\n\r\n"
                                                       "event: message_stop\r\n"
                                                       "data: {\"type\":\"message_stop\"}\r\n\r\n"));

        AnthropicApiRefiner refiner;
        QSignalSpy completed(&refiner, &AnthropicApiRefiner::completed);
        QSignalSpy failed(&refiner, &AnthropicApiRefiner::failed);

        const QString rawTranscript = QStringLiteral("Make this much longer and more formal");
        RefinementContext context;
        context.editSelection = true;
        context.includeNearbyText = true;
        context.writingProfile = WritingProfile::Work;
        context.tone = QStringLiteral("formal");
        context.target.applicationName = QStringLiteral("T3 Code");
        context.target.category = AppCategory::CodeEditor;
        context.target.role = QStringLiteral("text");
        context.target.setNearbyText(QStringLiteral("Unrelated project updateUnrelated issue status"), 24, 24);
        context.target.selectedText = QStringLiteral("Dear Benjamin, the ostriches are well, but please remove the cockroaches from the ceiling.");
        context.target.selectionStart = 0;
        context.target.selectionEnd = context.target.selectedText.size();
        context.screenshotData = QByteArrayLiteral("png-bytes");
        context.screenshotMediaType = QStringLiteral("image/png");
        context.bindingVocabulary = QStringList{QStringLiteral("my email")};
        refiner.refine(rawTranscript,
                       QStringList{QStringLiteral("Qt")},
                       QStringLiteral("test-token"),
                       server.origin() + QStringLiteral("/v1/"),
                       QStringLiteral("claude-sonnet-5"),
                       QStringLiteral("low"),
                       false,
                       QStringLiteral("balanced"),
                       context);

        QTRY_COMPARE_WITH_TIMEOUT(completed.size(), 1, 2000);
        QCOMPARE(completed.first().first().toString(), QStringLiteral("edited"));
        QCOMPARE(failed.size(), 0);

        const QJsonObject body = server.jsonBody(0);
        QCOMPARE(body.value(QStringLiteral("model")).toString(), QStringLiteral("claude-sonnet-5"));
        // Room for a long selection edit and the thinking before it.
        QCOMPARE(body.value(QStringLiteral("max_tokens")).toInt(), 16384);
        QCOMPARE(body.value(QStringLiteral("thinking")).toObject().value(QStringLiteral("type")).toString(), QStringLiteral("adaptive"));
        QCOMPARE(body.value(QStringLiteral("thinking")).toObject().value(QStringLiteral("display")).toString(), QStringLiteral("omitted"));
        QCOMPARE(body.value(QStringLiteral("output_config")).toObject().value(QStringLiteral("effort")).toString(), QStringLiteral("low"));
        QCOMPARE(body.value(QStringLiteral("stream")).toBool(), true);
        QVERIFY(!body.contains(QStringLiteral("speed")));

        const QString system = body["system"][1]["text"].toString();
        QVERIFY(system.startsWith(QStringLiteral("You edit a document by voice.")));
        QVERIFY(!system.contains(QStringLiteral("You clean up dictation.")));
        QVERIFY(system.contains(QStringLiteral("\"writing_profile\":\"work\"")));
        QVERIFY(system.contains(QStringLiteral("\"application_name\":\"T3 Code\"")));
        QVERIFY(system.contains(QStringLiteral("\"text_before_caret\":\"Unrelated project update\"")));
        QVERIFY(!system.contains(context.target.selectedText));

        const QJsonArray messages = body.value(QStringLiteral("messages")).toArray();
        QCOMPARE(messages.size(), 1);
        const QJsonObject user = messages.at(0).toObject();
        QCOMPARE(user.value(QStringLiteral("role")).toString(), QStringLiteral("user"));
        const QString content = user.value(QStringLiteral("content")).toString();
        QVERIFY(content.contains(rawTranscript));
        QVERIFY(content.contains(context.target.selectedText));
        QVERIFY(content.contains(QStringLiteral("selected_document")));
        QVERIFY(content.contains(QStringLiteral("spoken_editing_instructions")));
        QVERIFY(content.contains(QStringLiteral("\"preferred_vocabulary\":[\"Qt\"]")));
        QVERIFY(content.contains(QStringLiteral("\"binding_aliases\":[\"my email\"]")));
    }

    void anthropicApiRefinerSendsTheNearestEffortTheModelTakes_data()
    {
        QTest::addColumn<QString>("model");
        QTest::addColumn<QString>("effort");
        QTest::addColumn<bool>("thinking");
        QTest::newRow("Haiku 5.5 takes extra high") << "claude-haiku-5-5" << "xhigh" << true;
        QTest::newRow("Opus 4.6 tops out at max") << "claude-opus-4-6" << "max" << true;
        // Adaptive thinking starts with the 4.6 models.
        QTest::newRow("Opus 4.5 tops out at high, without thinking") << "claude-opus-4-5" << "high" << false;
        QTest::newRow("a model not known to take one gets none") << "claude-sonnet-4-5" << "" << false;
    }

    void anthropicApiRefinerSendsTheNearestEffortTheModelTakes()
    {
        QFETCH(QString, model);
        QFETCH(QString, effort);
        QFETCH(bool, thinking);
        FakeServer server;
        AnthropicApiRefiner refiner;
        refiner.refine(QStringLiteral("please clean this up"), {}, QStringLiteral("test-token"),
                       server.origin() + QStringLiteral("/v1/"), model,
                       QStringLiteral("xhigh"), false, QStringLiteral("balanced"), {});

        QTRY_COMPARE_WITH_TIMEOUT(server.requests.size(), 1, 2000);
        const QJsonObject body = server.jsonBody(0);
        QCOMPARE(body.value(QStringLiteral("output_config")).toObject().value(QStringLiteral("effort")).toString(),
                 effort);
        QCOMPARE(body.contains(QStringLiteral("output_config")), !effort.isEmpty());
        QCOMPARE(body.contains(QStringLiteral("thinking")), thinking);
    }

    void anthropicApiRefinerOmitsFastModeForUnsupportedModels()
    {
        FakeServer server;
        AnthropicApiRefiner refiner;
        refiner.refine(QStringLiteral("hello"), {}, QStringLiteral("token"),
                       server.origin() + QStringLiteral("/v1"),
                       QStringLiteral("claude-sonnet-5"), QStringLiteral("low"), true,
                       QStringLiteral("balanced"), {});

        QTRY_COMPARE_WITH_TIMEOUT(server.requests.size(), 1, 2000);
        QVERIFY(!headersOf(server.requests.first()).contains("fast-mode-2026-02-01"));
        QVERIFY(!server.jsonBody(0).contains(QStringLiteral("speed")));
    }

    // Cleanup with a plan's token, as Claude Code asks Anthropic, where Claude
    // Code isn't there to ask.
    void claudeCleansUpWithTheSignIn()
    {
        FakeServer server;
        const QByteArray answer = httpResponse("200 OK", "text/event-stream",
            "event: content_block_delta\r\n"
            "data: {\"type\":\"content_block_delta\",\"delta\":{\"type\":\"text_delta\",\"text\":\"Send it.\"}}\r\n\r\n"
            "event: message_stop\r\ndata: {\"type\":\"message_stop\"}\r\n\r\n");
        server.route("POST /v1/messages", answer);
        QTemporaryDir dir;
        AccountSettings accounts;
        accounts.claudeCredentialsPath = dir.filePath(QStringLiteral("credentials.json"));
        QVERIFY(writeJsonCredentials(accounts.claudeCredentialsPath, QStringLiteral("plan-token"),
                                     QDateTime::currentDateTimeUtc().addSecs(3600)));
        const QByteArray previous = qgetenv("SPEECHER_TEST_CLAUDE_EXECUTABLE");
        const auto restore = qScopeGuard([&previous] {
            previous.isNull() ? qunsetenv("SPEECHER_TEST_CLAUDE_EXECUTABLE")
                              : qputenv("SPEECHER_TEST_CLAUDE_EXECUTABLE", previous);
            qunsetenv("SPEECHER_TEST_CLAUDE_INSTALLED");
        });
        qputenv("SPEECHER_TEST_CLAUDE_INSTALLED", "0");
        // Its version is in its name, so nothing runs it.
        qputenv("SPEECHER_TEST_CLAUDE_EXECUTABLE", "/nowhere/2.1.358");
        RefinementSettings settings;
        settings.anthropicEndpointBase = server.origin() + QStringLiteral("/v1");
        settings.services.choice(QStringLiteral("anthropic")) = {.service = QStringLiteral("anthropic"),
                                                                 .model = QStringLiteral("claude-opus-5-5"),
                                                                 .effort = QStringLiteral("low"),
                                                                 .speed = QStringLiteral("fast")};

        AnthropicTranscriptRefiner refiner;
        QSignalSpy completed(&refiner, &TranscriptRefiner::completed);
        QVERIFY(refiner.prepare(settings, accounts));
        auto job = refiner.createRefreshJob(settings, accounts);
        QVERIFY(job);
        job->apply(job->run());
        QVERIFY(!refiner.prepare(settings, accounts));
        refiner.refine(QStringLiteral("um send it"), {}, {}, settings, accounts);
        QTRY_COMPARE(completed.count(), 1);
        QCOMPARE(completed.first().first().toString(), "Send it.");

        const QByteArray headers = headersOf(server.requests.first()) + "\r\n";
        for (const char *header : {"authorization: bearer plan-token", "anthropic-version: 2023-06-01",
                                   "anthropic-beta: claude-code-20250219,oauth-2025-04-20,fast-mode-2026-02-01",
                                   "user-agent: claude-cli/2.1.358 (external, cli)", "x-app: cli"}) {
            QVERIFY2(headers.contains(QByteArray("\r\n") + header + "\r\n"), headers.constData());
        }
        QVERIFY(!headers.contains("x-api-key"));
        const QJsonObject body = server.jsonBody(0);
        QCOMPARE(body["model"], "claude-opus-5-5");
        QCOMPARE(body["speed"], "fast");
        QCOMPARE(body["output_config"]["effort"], "low");
        QCOMPARE(body["system"].toArray().size(), 2);
        QCOMPARE(body["system"][0].toObject(),
                 (QJsonObject{{"type", "text"}, {"text", "You are Claude Code, Anthropic's official CLI for Claude."}}));
        QVERIFY(body["system"][1]["text"].toString().startsWith("You clean up dictation."));
        QVERIFY(body["messages"][0]["content"].toString().contains("um send it"));

        // Screen learning sends its own rules and the frames.
        RefinementContext learning;
        learning.learningFrames = {"first", "middle", "last"};
        refiner.refine(QStringLiteral("Open speaker"), {QStringLiteral("Speecher")}, learning, settings, accounts);
        QTRY_COMPARE(completed.count(), 2);
        const QJsonObject learned = server.jsonBody(1);
        QCOMPARE(learned["system"][1]["text"].toString(), screenCorrectionSystemPrompt());
        QCOMPARE(learned["messages"][0]["content"][1]["source"].toObject(),
                 (QJsonObject{{"type", "base64"}, {"media_type", "image/jpeg"}, {"data", "Zmlyc3Q="}}));

        // A CLI Proxy API account goes the same way.
        QVERIFY(writeCliProxyAccount(dir.path(), QStringLiteral("claude-a@example.com.json"), QStringLiteral("claude"),
                                     QStringLiteral("account-token"), QDateTime::currentDateTimeUtc().addSecs(3600)));
        accounts.claudeSignIn = SignInMethod::Cliproxy;
        accounts.cliproxyOauthDir = dir.path();
        job = refiner.createRefreshJob(settings, accounts);
        job->apply(job->run());
        refiner.refine(QStringLiteral("um send it"), {}, {}, settings, accounts);
        QTRY_COMPARE(completed.count(), 3);
        QVERIFY(headersOf(server.requests.last()).contains("authorization: bearer account-token"));
    }

#ifdef Q_OS_UNIX
    void claudeCodeStartsEarlyAndIsolatesEachTranscript()
    {
        QTemporaryDir dir;
        const QString cli = writeFakeClaudeScript(dir.filePath(QStringLiteral("claude")), QStringLiteral(R"sh(
[ "$ANTHROPIC_API_KEY$ANTHROPIC_BASE_URL$CLAUDE_CODE_OAUTH_TOKEN" = unused-fixture ] || exit 1
echo "$$ $*" >> "$0.starts"
IFS= read -r line || exit 1
printf '%s\n' "$line" >> "$0.prompts"
echo '{"type":"stream_event","event":{"type":"content_block_delta","delta":{"type":"text_delta","text":"Hello"}}}'
echo '{"type":"result","subtype":"success","result":"Hello."}'
)sh"));
        QVERIFY(!cli.isEmpty());
        const auto environment = QProcessEnvironment::systemEnvironment();
        const auto restore = qScopeGuard([&] {
            for (const char *name : {"SPEECHER_TEST_CLAUDE_EXECUTABLE", "ANTHROPIC_API_KEY",
                                     "ANTHROPIC_BASE_URL", "CLAUDE_CODE_OAUTH_TOKEN"}) {
                const auto key = QString::fromLatin1(name);
                if (environment.contains(key)) qputenv(name, environment.value(key).toLocal8Bit());
                else qunsetenv(name);
            }
        });
        qputenv("ANTHROPIC_API_KEY", "unused-fixture");
        qputenv("ANTHROPIC_BASE_URL", "http://127.0.0.1:1");
        qputenv("CLAUDE_CODE_OAUTH_TOKEN", "unused-fixture");
        qputenv("SPEECHER_TEST_CLAUDE_EXECUTABLE", QFile::encodeName(cli));
        AnthropicTranscriptRefiner refiner;
        QSignalSpy completed(&refiner, &TranscriptRefiner::completed);
        QSignalSpy failed(&refiner, &TranscriptRefiner::failed);
        QSignalSpy delta(&refiner, &TranscriptRefiner::delta);
        const auto log = [&](const QString &suffix) {
            QFile file(cli + suffix);
            return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
        };
        QVERIFY(!refiner.createRefreshJob({}, {}));
        QTRY_VERIFY(!log(QStringLiteral(".starts")).isEmpty());
        QVERIFY(log(QStringLiteral(".prompts")).isEmpty());
        QVERIFY(!refiner.prepare({}, {}));
        refiner.refine(QStringLiteral("first-secret"), {}, {}, {}, {});
        QTRY_COMPARE(completed.size(), 1);
        QCOMPARE(completed.first().first().toString(), QStringLiteral("Hello."));
        QCOMPARE(delta.size(), 1);
        refiner.refine(QStringLiteral("second-secret"), {}, {}, {}, {});
        QTRY_COMPARE(completed.size(), 2);
        QCOMPARE(failed.size(), 0);
        const QByteArray starts = log(QStringLiteral(".starts"));
        QCOMPARE(starts.count('\n'), 2);
        QVERIFY(!starts.contains("secret"));
        QVERIFY(starts.contains("--no-session-persistence"));
        QVERIFY(starts.contains("--disable-slash-commands"));
        const auto prompts = log(QStringLiteral(".prompts")).trimmed().split('\n');
        QCOMPARE(prompts.size(), 2);
        QVERIFY(prompts.first().contains("first-secret"));
        QVERIFY(!prompts.last().contains("first-secret"));
        QVERIFY(prompts.last().contains("second-secret"));

        RefinementContext context;
        context.learningFrames = {"first", "middle", "last"};
        context.customSystemPrompt = QStringLiteral("Unused cleanup instruction");
        context.screenshotData = "unused screenshot";
        context.screenshotMediaType = QStringLiteral("image/png");
        refiner.refine(QStringLiteral("Open speaker"), {QStringLiteral("Speecher")}, context, {}, {});
        QTRY_COMPARE(completed.size(), 3);
        QCOMPARE(delta.size(), 2);
        QCOMPARE(failed.size(), 0);
        const auto learningPrompt = log(QStringLiteral(".prompts")).trimmed().split('\n').last();
        const auto content = QJsonDocument::fromJson(learningPrompt).object()
            .value("message").toObject().value("content").toArray();
        QCOMPARE(content.size(), 5);
        QCOMPARE(content.at(0).toObject().value("text").toString(), screenCorrectionSystemPrompt());
        QCOMPARE(QJsonDocument::fromJson(content.at(1).toObject().value("text").toString().toUtf8()).object(),
                 (QJsonObject{{"pasted", "Open speaker"}, {"vocabulary", QJsonArray{"Speecher"}}}));
        const QStringList images{QStringLiteral("Zmlyc3Q="), QStringLiteral("bWlkZGxl"), QStringLiteral("bGFzdA==")};
        for (qsizetype i = 0; i < images.size(); ++i) {
            QCOMPARE(content.at(i + 2).toObject(),
                     (QJsonObject{{"type", "image"}, {"source", QJsonObject{
                         {"type", "base64"}, {"media_type", "image/jpeg"}, {"data", images.at(i)}}}}));
        }

        refiner.refine(QStringLiteral("cancelled"), {}, {}, {}, {});
        refiner.cancel();
        QVERIFY(!writeFakeClaudeScript(cli, QStringLiteral(R"sh(
IFS= read -r line
echo '{"type":"result","is_error":true,"error":"authentication_failed","result":"private details"}'
)sh")).isEmpty());
        refiner.refine(QStringLiteral("error"), {}, {}, {}, {});
        QTRY_COMPARE(failed.size(), 1);
        QCOMPARE(completed.size(), 3);
        const auto failure = failed.first().first().value<ProviderFailure>();
        QCOMPARE(failure.kind, ProviderFailureKind::Authentication);
        QVERIFY(!failure.message.contains(QStringLiteral("private details")));

        // With no token to turn to.
        qunsetenv("CLAUDE_CODE_OAUTH_TOKEN");
        for (const QString &answer : {QStringLiteral("echo malformed"), QStringLiteral("exit 0")}) {
            QVERIFY(!writeFakeClaudeScript(cli, QStringLiteral("IFS= read -r line\n") + answer).isEmpty());
            AnthropicTranscriptRefiner another;
            QSignalSpy refused(&another, &TranscriptRefiner::failed);
            another.refine(QStringLiteral("another"), {}, {}, {}, {});
            QTRY_COMPARE(refused.size(), 1);
            QCOMPARE(refused.first().first().value<ProviderFailure>().kind, ProviderFailureKind::Server);
        }
    }

    void claudeFallsBackBeforeTheAnswer_data()
    {
        QTest::addColumn<QString>("script");
        QTest::addColumn<bool>("warmed");
        QTest::newRow("missing model") << R"sh(IFS= read -r line
echo '{"type":"assistant","error":"model_not_found","message":{"content":[]}}'
echo '{"type":"result","subtype":"success","is_error":true,"result":"no such model"}')sh" << false;
        QTest::newRow("can't start") << QString() << false;
        QTest::newRow("can't start, warmed") << QString() << true;
        QTest::newRow("turns down a flag") << "echo \"error: unknown option\" >&2; exit 1" << false;
        QTest::newRow("exits during warm-up") << "exit 1" << true;
        QTest::newRow("exits once prompted") << "IFS= read -r line; exit 1" << false;
    }

    void claudeFallsBackBeforeTheAnswer()
    {
        QFETCH(QString, script);
        QFETCH(bool, warmed);
        ClaudeFixture claude(script);
        AnthropicTranscriptRefiner refiner;
        QSignalSpy completed(&refiner, &TranscriptRefiner::completed);
        QSignalSpy failed(&refiner, &TranscriptRefiner::failed);
        if (warmed) {
            QVERIFY(!refiner.createRefreshJob(claude.settings, claude.accounts));
            QTest::qWait(200);
        }
        for (int dictation = 1; dictation <= 2; ++dictation) {
            if (auto job = refiner.createRefreshJob(claude.settings, claude.accounts)) job->apply(job->run());
            const auto failure = refiner.prepare(claude.settings, claude.accounts);
            QVERIFY2(!failure, qPrintable(failure.value_or(ProviderFailure{}).message));
            refiner.refine(QStringLiteral("um send it"), {}, {}, claude.settings, claude.accounts);
            QTRY_COMPARE(completed.count() + failed.count(), dictation);
            QCOMPARE(failed.count(), 0);
            QCOMPARE(completed.last().first().toString(), "Direct.");
        }
        QCOMPARE(claude.server.requests.size(), 2);
        QVERIFY(headersOf(claude.server.requests.first()).contains("authorization: bearer plan-token"));
        QCOMPARE(claude.runs(), script.isEmpty() ? 0 : 1);
    }

    void claudeDoesNotReplayAnAcceptedPrompt_data()
    {
        QTest::addColumn<QString>("output");
        QTest::newRow("took it") << R"({"type":"system","subtype":"init"})";
        QTest::newRow("started answering")
            << R"({"type":"stream_event","event":{"type":"content_block_delta","delta":{"type":"text_delta","text":"Se"}}})";
    }

    void claudeDoesNotReplayAnAcceptedPrompt()
    {
        QFETCH(QString, output);
        ClaudeFixture claude(QStringLiteral("IFS= read -r line; echo '%1'; exit 1").arg(output));
        AnthropicTranscriptRefiner refiner;
        QSignalSpy failed(&refiner, &TranscriptRefiner::failed);
        refiner.refine(QStringLiteral("um send it"), {}, {}, claude.settings, claude.accounts);
        QTRY_COMPARE(failed.count(), 1);
        QCOMPARE(failed.first().first().value<ProviderFailure>().message,
                 QStringLiteral("Claude Code exited before returning a result."));
        QVERIFY(claude.server.requests.isEmpty());
    }

    // Without a token to turn to, the reason is Claude Code's.
    void withoutATokenClaudeCodesOwnFailureShows()
    {
        ClaudeFixture claude(QString{});
        QVERIFY(QFile::remove(claude.accounts.claudeCredentialsPath));
        AnthropicTranscriptRefiner refiner;
        QSignalSpy failed(&refiner, &TranscriptRefiner::failed);
        refiner.refine(QStringLiteral("um send it"), {}, {}, claude.settings, claude.accounts);
        QTRY_COMPARE(failed.count(), 1);
        QCOMPARE(failed.first().first().value<ProviderFailure>().message, QStringLiteral("Could not start Claude Code."));
    }
#endif
};

SPEECHER_TEST_SUITE(anthropic_refiner, AnthropicRefinerTests)

#include "test_anthropic_refiner.moc"
