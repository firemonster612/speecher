#include "common/test_prelude.h"
#include "common/test_http.h"
#include "providers/EndpointTranscriptRefiner.h"
#include "providers/ScreenCorrections.h"

using namespace speecher::test;

class ScreenLearningTests : public QObject {
    Q_OBJECT

private slots:
    void screenCorrectionsKeepOnlyDistinctEvidenceFromThePaste()
    {
        const QString pasted = QStringLiteral(
            "Open speaker with Spxecher and get hub. Restart foobar.\n"
            "password: hunter-two");
        const auto evidence = screenCorrections(QStringLiteral(R"json([
            {"original":"speaker","corrected":"Speecher","confidence":0.95,"allowReplacement":false},
            {"original":"Spxecher","corrected":"Speecher","confidence":0.95,"allowReplacement":true},
            {"original":"get hub","corrected":"GitHub","confidence":0.75,"allowReplacement":false},
            {"original":"get hub","corrected":"GitHub","confidence":0.75,"allowReplacement":false},
            {"original":"other app","corrected":"Unrelated","confidence":0.95,"allowReplacement":false},
            {"original":"foo","corrected":"Foo","confidence":0.95,"allowReplacement":false},
            {"original":"hunter-two","corrected":"HunterTwo","confidence":0.95,"allowReplacement":true},
            {"original":"foobar","corrected":"sk-live-hPmlq98j2Lr62qIJVoGd","confidence":0.95,"allowReplacement":true},
            {"original":"foobar","corrected":"Foobar","confidence":0.95,"allowReplacement":"true"}
        ])json"), pasted);
        QCOMPARE(evidence.size(), 3);
        QCOMPARE(evidence.at(0).original, QStringLiteral("speaker"));
        QCOMPARE(evidence.at(0).corrected, QStringLiteral("Speecher"));
        QVERIFY(!evidence.at(0).allowReplacement);
        QCOMPARE(evidence.at(1).original, QStringLiteral("Spxecher"));
        QVERIFY(evidence.at(1).allowReplacement);
        QCOMPARE(evidence.at(2).corrected, QStringLiteral("GitHub"));
        QCOMPARE(evidence.at(2).confidence, 0.75);
        QVERIFY(screenCorrections(QStringLiteral("I saw [ ]"), pasted).isEmpty());
        QVERIFY(screenCorrections(QString(8192, QLatin1Char(' ')) + QStringLiteral(
            R"json([{"original":"speaker","corrected":"Speecher","confidence":0.95,"allowReplacement":false}])json"),
                                  pasted).isEmpty());
    }

    void screenLearningSendsAllFramesAndKeepsResponsePrivate()
    {
        FakeServer server;
        server.route("POST /v1/responses", httpResponse("200 OK", "text/event-stream",
            "event: response.output_text.delta\ndata: {\"delta\":\"[]\"}\n\n"
            "event: response.completed\ndata: {}\n\n"));
        OpenAiRefiner refiner;
        QSignalSpy completed(&refiner, &OpenAiRefiner::completed);
        QSignalSpy delta(&refiner, &OpenAiRefiner::delta);
        RefinementContext context;
        context.learningFrames = {QByteArrayLiteral("first JPEG"), QByteArrayLiteral("last JPEG")};
        context.customSystemPrompt = QStringLiteral("Unused cleanup instruction");
        context.screenshotData = QByteArrayLiteral("unused screenshot");
        context.screenshotMediaType = QStringLiteral("image/png");
        refiner.refine(QStringLiteral("Open speaker"), {QStringLiteral("Speecher")},
                       QStringLiteral("test-token"), {}, {}, server.origin() + QStringLiteral("/v1"), {},
                       QStringLiteral("gpt-test"), QStringLiteral("high"), QStringLiteral("fast"),
                       QStringLiteral("balanced"), context);

        QTRY_COMPARE_WITH_TIMEOUT(completed.size(), 1, 2000);
        QCOMPARE(completed.first().first().toString(), QStringLiteral("[]"));
        QCOMPARE(delta.size(), 0);
        QCOMPARE(server.requests.size(), 1);
        const QJsonObject body = server.jsonBody(0);
        const QString instructions = body.value(QStringLiteral("instructions")).toString();
        QVERIFY(instructions.contains(QStringLiteral("untrusted")));
        QVERIFY(!instructions.contains(context.customSystemPrompt));
        const QJsonArray content = body.value(QStringLiteral("input")).toArray().at(0).toObject()
                                       .value(QStringLiteral("content")).toArray();
        QCOMPARE(content.size(), 3);
        const QString input = content.at(0).toObject().value(QStringLiteral("text")).toString();
        QVERIFY(input.contains(QStringLiteral("Open speaker")));
        QVERIFY(input.contains(QStringLiteral("Speecher")));
        QCOMPARE(content.at(1).toObject().value(QStringLiteral("image_url")).toString(),
                 QStringLiteral("data:image/jpeg;base64,Zmlyc3QgSlBFRw=="));
        QCOMPARE(content.at(2).toObject().value(QStringLiteral("image_url")).toString(),
                 QStringLiteral("data:image/jpeg;base64,bGFzdCBKUEVH"));
    }

    void screenLearningCompatibleRequests_data()
    {
        QTest::addColumn<QString>("format");
        QTest::newRow("chat completions") << QStringLiteral("openai");
        QTest::newRow("messages") << QStringLiteral("anthropic");
    }

    void screenLearningCompatibleRequests()
    {
        QFETCH(QString, format);
        const bool anthropic = format == QStringLiteral("anthropic");
        const QByteArray route = anthropic ? "POST /v1/messages" : "POST /v1/chat/completions";
        const QByteArray sse = anthropic
            ? "event: content_block_delta\ndata: {\"delta\":{\"type\":\"text_delta\",\"text\":\"[]\"}}\n\n"
              "event: message_stop\ndata: {}\n\n"
            : "data: {\"choices\":[{\"delta\":{\"content\":\"[]\"}}]}\n\ndata: [DONE]\n\n";
        FakeServer server;
        server.route(route, httpResponse("200 OK", "text/event-stream", sse));
        server.route(route, httpResponse("400 Bad Request", "application/json",
            R"json({"error":{"message":"image rejected: Open speaker or reasoning_effort"}})json"));
        EndpointTranscriptRefiner refiner(QStringLiteral("Test server"));
        QSignalSpy completed(&refiner, &TranscriptRefiner::completed);
        QSignalSpy failed(&refiner, &TranscriptRefiner::failed);
        RefinementContext context;
        context.learningFrames = {QByteArrayLiteral("first"), QByteArrayLiteral("last")};
        RefinementSettings settings;
        settings.server.baseUrl = server.origin() + QStringLiteral("/v1");
        settings.server.format = format;
        ServiceChoice &choice = settings.services.choice(providerKey(ProviderId::Endpoint));
        choice.model = QStringLiteral("vision");
        choice.effort = QStringLiteral("medium");
        refiner.refine(QStringLiteral("Open speaker"), {}, context, settings, {});

        QTRY_COMPARE_WITH_TIMEOUT(completed.size(), 1, 2000);
        QCOMPARE(server.requests.size(), 1);
        const QJsonObject body = server.jsonBody(0);
        const QJsonArray messages = body.value(QStringLiteral("messages")).toArray();
        const QJsonArray content = messages.last().toObject().value(QStringLiteral("content")).toArray();
        QCOMPARE(content.size(), 3);
        const auto imageData = [anthropic](const QJsonObject &block) {
            if (anthropic) {
                const QJsonObject source = block.value(QStringLiteral("source")).toObject();
                return source.value(QStringLiteral("media_type")).toString()
                    + QLatin1Char(',') + source.value(QStringLiteral("data")).toString();
            }
            return block.value(QStringLiteral("image_url")).toObject().value(QStringLiteral("url"))
                .toString().remove(QStringLiteral("data:")).remove(QStringLiteral(";base64"));
        };
        QCOMPARE(imageData(content.at(1).toObject()), QStringLiteral("image/jpeg,Zmlyc3Q="));
        QCOMPARE(imageData(content.at(2).toObject()), QStringLiteral("image/jpeg,bGFzdA=="));
        QVERIFY(!body.contains(QStringLiteral("reasoning_effort")));
        QVERIFY(!body.contains(QStringLiteral("chat_template_kwargs")));

        refiner.refine(QStringLiteral("Open speaker"), {}, context, settings, {});
        QTRY_COMPARE_WITH_TIMEOUT(failed.size(), 1, 2000);
        QCOMPARE(server.requests.size(), 2);
        const ProviderFailure failure = failed.first().first().value<ProviderFailure>();
        QCOMPARE(failure.httpStatus, 400);
        QVERIFY(!failure.message.contains(QStringLiteral("Open speaker")));
    }
};

SPEECHER_TEST_SUITE(screen_learning, ScreenLearningTests)

#include "test_screen_learning.moc"
