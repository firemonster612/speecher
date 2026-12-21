#include "common/test_prelude.h"
#include "common/test_auth.h"
#include "common/test_http.h"
#include "providers/ScreenCorrections.h"

#include <QProcessEnvironment>

using namespace speecher::test;

class AnthropicRefinerTests : public QObject {
    Q_OBJECT

private slots:
    void anthropicProxyUsesOnlyTheServerKey()
    {
        FakeServer server;
        server.route("POST /v1/messages", httpResponse("200 OK", "text/event-stream",
                                                       "event: content_block_delta\r\n"
                                                       "data: {\"type\":\"content_block_delta\",\"delta\":{\"type\":\"text_delta\",\"text\":\"proxy-ok\"}}\r\n\r\n"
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
        QCOMPARE(completed.first().first().toString(), QStringLiteral("proxy-ok"));
        QCOMPARE(failed.size(), 0);

        const QByteArray headers = headersOf(server.requests.first());
        QVERIFY(headers.contains(QByteArrayLiteral("authorization: bearer test-token")));
        QVERIFY(headers.contains(QByteArrayLiteral("anthropic-version: 2023-06-01")));
        QVERIFY(!headers.contains("oauth"));
        QVERIFY(!headers.contains("claude-cli"));
        QVERIFY(!headers.contains("x-claude-code"));
        QVERIFY(!headers.contains("x-app: cli"));

        const QJsonObject body = server.jsonBody(0);
        QCOMPARE(body.value(QStringLiteral("model")).toString(), QStringLiteral("claude-sonnet-5"));
        // Room for a long selection edit and the thinking before it.
        QCOMPARE(body.value(QStringLiteral("max_tokens")).toInt(), 16384);
        QCOMPARE(body.value(QStringLiteral("thinking")).toObject().value(QStringLiteral("type")).toString(), QStringLiteral("adaptive"));
        QCOMPARE(body.value(QStringLiteral("thinking")).toObject().value(QStringLiteral("display")).toString(), QStringLiteral("omitted"));
        QCOMPARE(body.value(QStringLiteral("output_config")).toObject().value(QStringLiteral("effort")).toString(), QStringLiteral("low"));
        QCOMPARE(body.value(QStringLiteral("stream")).toBool(), true);
        QVERIFY(!body.contains(QStringLiteral("speed")));

        const QString system = body.value(QStringLiteral("system")).toString();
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

#ifdef Q_OS_UNIX
    void claudeCodeStartsEarlyAndIsolatesEachTranscript()
    {
        QTemporaryDir dir;
        const QString cli = writeFakeClaudeScript(dir.filePath(QStringLiteral("claude")), QStringLiteral(R"sh(
[ -z "$ANTHROPIC_API_KEY$ANTHROPIC_BASE_URL$CLAUDE_CODE_OAUTH_TOKEN" ] || exit 1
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

        for (const QString &answer : {QStringLiteral("echo malformed"), QStringLiteral("exit 0")}) {
            failed.clear();
            QVERIFY(!writeFakeClaudeScript(cli, QStringLiteral("IFS= read -r line\n") + answer).isEmpty());
            refiner.refine(QStringLiteral("another"), {}, {}, {}, {});
            QTRY_COMPARE(failed.size(), 1);
            QCOMPARE(completed.size(), 3);
            QCOMPARE(failed.first().first().value<ProviderFailure>().kind, ProviderFailureKind::Server);
        }
    }
#endif
};

SPEECHER_TEST_SUITE(anthropic_refiner, AnthropicRefinerTests)

#include "test_anthropic_refiner.moc"
