#include "common/test_prelude.h"
#include "common/test_http.h"
#include "core/CleanupModelCatalog.h"
#include "providers/LocalRunner.h"

#include <optional>

using namespace speecher::test;

class LocalRunnerTests : public QObject {
    Q_OBJECT

private slots:
    void ollamaIsIdentifiedByItsOwnBanner()
    {
        FakeServer ollama;
        ollama.route("GET /", httpResponse("200 OK", "text/plain; charset=utf-8", "Ollama is running"));
        ollama.route("GET /api/version", httpResponse("200 OK", "application/json", "{\"version\":\"0.34.4\"}"));
        ollama.route("GET /api/tags", httpResponse("200 OK", "application/json",
                                                   "{\"models\":[{\"name\":\"gemma4:e4b\",\"model\":\"gemma4:e4b\"}]}"));
        const std::optional<DetectedRunner> found = probeOllama(ollama.origin(), 2000);
        QVERIFY(found);
        QCOMPARE(found->id, QStringLiteral("ollama"));
        QCOMPARE(found->version, QStringLiteral("0.34.4"));
        QCOMPARE(found->apiBase, ollama.origin() + QStringLiteral("/v1"));
        QCOMPARE(found->models, QStringList{QStringLiteral("gemma4:e4b")});

        // KoboldCpp answers Ollama's API routes with a fixed version, but
        // serves its own page at the root.
        FakeServer kobold;
        kobold.route("GET /", httpResponse("200 OK", "text/html", "<html>KoboldAI Lite</html>"));
        kobold.route("GET /api/version", httpResponse("200 OK", "application/json", "{\"version\":\"0.7.0\"}"));
        kobold.route("GET /api/tags", httpResponse("200 OK", "application/json",
                                                   "{\"models\":[{\"name\":\"koboldcpp/model\"}]}"));
        kobold.route("GET /props", httpResponse("200 OK", "application/json",
                                                "{\"model_path\":\"model\",\"total_slots\":1}"));
        kobold.route("GET /health", httpResponse("200 OK", "application/json", "{\"status\":\"ok\"}"));
        QVERIFY(!probeOllama(kobold.origin(), 2000));
        QVERIFY(!probeLlamaServer(kobold.origin(), 2000));
        QVERIFY(!probeLmStudio(kobold.origin(), 2000));
    }

    void llamaServerAndLmStudioAreIdentified()
    {
        FakeServer llama;
        llama.route("GET /health", httpResponse("200 OK", "application/json", "{\"status\":\"ok\"}"));
        llama.route("GET /props", httpResponse("200 OK", "application/json",
                                               "{\"model_path\":\"/models/LFM2.5-1.2B-Instruct-Q4_K_M.gguf\","
                                               "\"build_info\":\"b11185-abc1234\"}"));
        const std::optional<DetectedRunner> server = probeLlamaServer(llama.origin(), 2000);
        QVERIFY(server);
        QCOMPARE(server->version, QStringLiteral("b11185-abc1234"));
        QCOMPARE(server->models, QStringList{QStringLiteral("LFM2.5-1.2B-Instruct-Q4_K_M.gguf")});
        QVERIFY(!probeOllama(llama.origin(), 2000));

        // Still loading its model, llama-server answers 503 but is found;
        // whisper.cpp's server loading its model is not llama-server.
        FakeServer loading;
        loading.route("GET /health", httpResponse("503 Service Unavailable", "application/json",
                                                  "{\"error\":{\"message\":\"Loading model\","
                                                  "\"type\":\"unavailable_error\",\"code\":503}}"));
        QVERIFY(probeLlamaServer(loading.origin(), 2000));
        FakeServer whisper;
        whisper.route("GET /health", httpResponse("503 Service Unavailable", "application/json",
                                                  "{\"status\":\"loading model\"}"));
        QVERIFY(!probeLlamaServer(whisper.origin(), 2000));

        FakeServer lmStudio;
        lmStudio.route("GET /api/v1/models",
                       httpResponse("200 OK", "application/json",
                                    "{\"models\":[{\"type\":\"llm\",\"key\":\"google/gemma-4-e4b\"},"
                                    "{\"type\":\"embedding\",\"key\":\"nomic-embed\"}]}"));
        const std::optional<DetectedRunner> studio = probeLmStudio(lmStudio.origin(), 2000);
        QVERIFY(studio);
        QCOMPARE(studio->models, QStringList{QStringLiteral("google/gemma-4-e4b")});

        // LM Studio before 0.4 has only the v0 listing.
        FakeServer oldStudio;
        oldStudio.route("GET /api/v0/models",
                        httpResponse("200 OK", "application/json",
                                     "{\"data\":[{\"id\":\"qwen2-vl-7b-instruct\",\"type\":\"vlm\","
                                     "\"compatibility_type\":\"mlx\"},{\"id\":\"text-embedding-nomic\","
                                     "\"type\":\"embeddings\",\"compatibility_type\":\"gguf\"}]}"));
        const std::optional<DetectedRunner> old = probeLmStudio(oldStudio.origin(), 2000);
        QVERIFY(old);
        QCOMPARE(old->models, QStringList{QStringLiteral("qwen2-vl-7b-instruct")});
    }

    void aCleanupModelIsSuggestedOnlyWhereItRunsFast()
    {
        using A = HardwareProfile::Accelerator;
        const auto suggested = [](A accelerator, const QString &chip, int gpuGib = 0) {
            HardwareProfile hardware;
            hardware.accelerator = accelerator;
            hardware.chipName = chip;
            hardware.gpuMemoryBytes = quint64(gpuGib) << 30;
            const std::optional<CleanupModel> model = suggestedCleanupModel(cleanupHardwareFor(hardware));
            return model ? model->ollamaTag : QString();
        };
        const QString gemma = QStringLiteral("gemma4:e4b");
        QCOMPARE(suggested(A::DedicatedGpu, QString(), 12), gemma);
        // Gemma 4 E4B does not fit a 6 GB card and would run on the processor.
        QCOMPARE(suggested(A::DedicatedGpu, QString(), 6), QString());
        QCOMPARE(suggested(A::IntegratedGpu, QStringLiteral("AMD Ryzen 7 PRO 4750U")), QString());
        QCOMPARE(suggested(A::Cpu, QStringLiteral("AMD Ryzen 9 7945HX")), QString());
        QCOMPARE(suggested(A::AppleSilicon, QStringLiteral("Apple M4 Max"), 36), gemma);
        QCOMPARE(suggested(A::AppleSilicon, QStringLiteral("Apple M2 Ultra"), 64), gemma);
        QCOMPARE(suggested(A::AppleSilicon, QStringLiteral("Apple M3 Pro"), 18), QString());
        QCOMPARE(suggested(A::AppleSilicon, QStringLiteral("Apple M1"), 8), QString());
    }

    void ollamaPullReportsProgressAcrossLayers()
    {
        FakeServer ollama;
        const QByteArray lines =
            "{\"status\":\"pulling manifest\"}\n"
            "{\"status\":\"pulling a\",\"digest\":\"sha256:a\",\"total\":100,\"completed\":50}\n"
            "{\"status\":\"pulling b\",\"digest\":\"sha256:b\",\"total\":300,\"completed\":300}\n"
            "{\"status\":\"pulling a\",\"digest\":\"sha256:a\",\"total\":100,\"completed\":100}\n"
            "{\"status\":\"success\"}\n";
        ollama.route("POST /api/pull", httpResponse("200 OK", "application/x-ndjson", lines));
        OllamaPull pull;
        QSignalSpy progress(&pull, &OllamaPull::progress);
        QSignalSpy finished(&pull, &OllamaPull::finished);
        QSignalSpy failed(&pull, &OllamaPull::failed);

        pull.start(QStringLiteral("gemma4:e4b"), ollama.origin());

        QTRY_COMPARE_WITH_TIMEOUT(finished.size(), 1, 2000);
        QCOMPARE(failed.size(), 0);
        QCOMPARE(ollama.jsonBody(0).value(QStringLiteral("model")).toString(), QStringLiteral("gemma4:e4b"));
        QCOMPARE(progress.at(2).at(0).toLongLong(), 350);
        QCOMPARE(progress.at(2).at(1).toLongLong(), 400);
        QCOMPARE(progress.at(3).at(0).toLongLong(), 400);

        FakeServer missing;
        missing.route("POST /api/pull", httpResponse("200 OK", "application/x-ndjson",
                                                     "{\"status\":\"pulling manifest\"}\n"
                                                     "{\"error\":\"pull model manifest: file does not exist\"}\n"));
        pull.start(QStringLiteral("nope"), missing.origin());
        QTRY_COMPARE_WITH_TIMEOUT(failed.size(), 1, 2000);
        QVERIFY(failed.first().first().toString().contains(QStringLiteral("file does not exist")));
    }
};

SPEECHER_TEST_SUITE(local_runner, LocalRunnerTests)

#include "test_local_runner.moc"
