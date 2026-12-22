#include "app/LocalSetup.h"
#include "app/ProvidersCommand.h"
#include "app/ProviderSetup.h"
#include "core/SettingsStore.h"
#include "core/SecretStore.h"
#include "core/settings/SettingsKeys.h"
#include "providers/ProviderRegistry.h"
#include "common/test_http.h"
#include "common/test_local_setup.h"
#include "common/test_suites.h"
#include "core/LocalModelCatalog.h"
#include "providers/LocalModelStore.h"
#ifdef SPEECHER_WITH_QUICK_CLEANUP
#include "providers/QuickCleanupEngine.h"
#endif
#ifdef SPEECHER_WITH_LOCAL_SPEECH
#include "providers/LocalSpeechTranscriber.h"
#include "providers/LocalSpeechWorker.h"
#endif

#include <QCryptographicHash>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QSignalSpy>
#include <QScopeGuard>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTemporaryDir>

#include <algorithm>

using namespace speecher;

namespace {

constexpr quint64 gb = 1000ull * 1000 * 1000;
constexpr quint64 gib = 1ull << 30;

HardwareProfile laptop4750u()
{
    // The prototype's "2020 laptop": 16 GB shared with an integrated GPU.
    HardwareProfile hardware;
    hardware.accelerator = HardwareProfile::Accelerator::IntegratedGpu;
    hardware.chipName = QStringLiteral("AMD Ryzen 7 PRO 4750U with Radeon Graphics");
    hardware.systemRamBytes = 16 * gb;
    hardware.availableRamBytes = 12 * gb;
    return hardware;
}

HardwareProfile m4Max36GB()
{
    HardwareProfile hardware;
    hardware.accelerator = HardwareProfile::Accelerator::AppleSilicon;
    hardware.chipName = QStringLiteral("Apple M4 Max");
    hardware.systemRamBytes = 36 * gb;
    hardware.gpuMemoryBytes = 28 * gb;
    return hardware;
}

LocalModel fakeModel(const QByteArray &content)
{
    LocalModel model;
    model.id = QStringLiteral("fake");
    model.huggingFaceRepo = QStringLiteral("owner/repo");
    model.revision = QStringLiteral("abc123");
    model.fileName = QStringLiteral("fake.gguf");
    model.sizeBytes = content.size();
    model.sha256 = QString::fromLatin1(QCryptographicHash::hash(content, QCryptographicHash::Sha256).toHex());
    return model;
}

// Header names are case-insensitive, and Qt on Windows sends them lowercase.
bool asksForRange(const QByteArray &request, const QByteArray &range)
{
    return request.toLower().contains("\r\nrange: " + range + "\r\n");
}

QUrl listenLocally(QTcpServer &server)
{
    if (!server.listen(QHostAddress::LocalHost)) qFatal("cannot listen on localhost");
    return QUrl(QStringLiteral("http://127.0.0.1:%1").arg(server.serverPort()));
}

void writePart(const LocalModelStore &store, const LocalModel &model, const QByteArray &bytes)
{
    QFile part(store.modelPath(model) + QStringLiteral(".part"));
    if (!part.open(QIODevice::WriteOnly) || part.write(bytes) != bytes.size()) qFatal("cannot write partial file");
}

// Answers one request with status and body, and hands back the request.
QByteArray serveOnce(QTcpServer &server, const QByteArray &statusLine, const QByteArray &body,
                     qint64 declaredLength = -1)
{
    if (!server.hasPendingConnections() && !server.waitForNewConnection(5000)) {
        return {};
    }
    QTcpSocket *socket = server.nextPendingConnection();
    const QByteArray request = test::readHttpRequest(socket, 2000);
    socket->write("HTTP/1.1 " + statusLine + "\r\nContent-Length: "
                  + QByteArray::number(declaredLength < 0 ? body.size() : declaredLength)
                  + "\r\nConnection: close\r\n\r\n" + body);
    socket->flush();
    socket->waitForBytesWritten(2000);
    socket->disconnectFromHost();
    return request;
}

class LocalModelsTests : public QObject {
    Q_OBJECT

private slots:
    void liveFactsDoesNotReadUnreadKeyringSecrets()
    {
        SettingsStore settings;
        settings.raw().clear();
        settings.raw().setValue(SettingsKeys::SecretsInKeyring,
                               QStringList{QStringLiteral("speech-endpoint-key")});
        ProviderRegistry providers;
        QTemporaryDir directory;
        LocalModelStore models(directory.path(), QUrl("http://127.0.0.1:1"));
        LocalSetup setup(settings, providers, models);

        QVERIFY(!setup.liveFacts().modelFolder.isEmpty());
        QVERIFY2(settings.secrets()->lastError().isEmpty(), "liveFacts tried to read the keyring");
        QVERIFY(!settings.secrets()->isSecretKnown(SecretStore::Secret::SpeechEndpointKey));
    }

    void endpointChecksDiscardSupersededResults_data()
    {
        QTest::addColumn<bool>("refinement");
        QTest::newRow("speech") << false;
        QTest::newRow("refinement") << true;
    }

    void endpointChecksDiscardSupersededResults()
    {
        QFETCH(bool, refinement);
        SettingsStore settings;
        settings.raw().clear();
        ProviderRegistry providers;
        QTemporaryDir directory;
        LocalModelStore models(directory.path(), QUrl("http://127.0.0.1:1"));
        LocalSetup setup(settings, providers, models);
        QTcpServer slow, fast;
        QVERIFY(slow.listen(QHostAddress::LocalHost));
        QVERIFY(fast.listen(QHostAddress::LocalHost));
        const auto endpoint = [](quint16 port) {
            ServerSettings result;
            result.baseUrl = QString("http://127.0.0.1:%1").arg(port);
            return result;
        };
        const auto modelsForCheck = [&] {
            const auto facts = setup.liveFacts();
            return refinement ? facts.refinementEndpointModels : facts.speechEndpointModels;
        };
        const auto check = [&](AppSettings &snapshot) {
            snapshot.refinement.server.baseUrl = snapshot.speech.server.baseUrl;
            settings.applySnapshot(snapshot);
            if (refinement) setup.checkRefinementEndpoint(resolvedRefinementEndpoint(snapshot.refinement, snapshot.accounts));
            else setup.checkSpeechEndpoint(snapshot.speech.server);
        };
        auto snapshot = settings.snapshot();
        snapshot.speech.server = endpoint(slow.serverPort());
        check(snapshot);
        QTRY_VERIFY(slow.hasPendingConnections());
        snapshot.speech.server = endpoint(fast.serverPort());
        check(snapshot);
        QTRY_VERIFY(fast.hasPendingConnections());
        serveOnce(fast, "200 OK", R"({"data":[{"id":"new-B"}]})");
        QTRY_COMPARE(modelsForCheck(), QStringList{"new-B"});
        serveOnce(slow, "200 OK", R"({"data":[{"id":"old-A"}]})");
        QTest::qWait(100);
        QCOMPARE(modelsForCheck(), QStringList{"new-B"});
        // Picking a model keeps the verdict; another server does not.
        snapshot.speech.services.choice(QStringLiteral("endpoint")).model = "picked";
        snapshot.refinement.services.choice(QStringLiteral("endpoint")).model = "picked";
        settings.applySnapshot(snapshot);
        QCOMPARE(modelsForCheck(), QStringList{"new-B"});
        snapshot.speech.server = endpoint(slow.serverPort());
        snapshot.refinement.server.baseUrl = snapshot.speech.server.baseUrl;
        settings.applySnapshot(snapshot);
        const auto facts = setup.liveFacts();
        QVERIFY((refinement ? facts.refinementEndpointStatus : facts.speechEndpointStatus).isEmpty());
        QVERIFY(modelsForCheck().isEmpty());
    }

    void aSavedEndpointIsCheckedOnceEditsPauseAndGetsTheFirstModel()
    {
        SettingsStore settings;
        settings.raw().clear();
        ProviderRegistry providers;
        QTemporaryDir directory;
        LocalModelStore models(directory.path(), QUrl("http://127.0.0.1:1"));
        LocalSetup setup(settings, providers, models);
        QTcpServer server;
        QVERIFY(server.listen(QHostAddress::LocalHost));
        auto snapshot = settings.snapshot();
        snapshot.refinement.services.order = {"endpoint"};
        snapshot.refinement.server.baseUrl = "http://127.0.0.1:1/v";
        settings.applySnapshot(snapshot);
        // Still typing: the address grows before the pause.
        snapshot.refinement.server.baseUrl = QString("http://127.0.0.1:%1/v1").arg(server.serverPort());
        settings.applySnapshot(snapshot);
        QVERIFY(setup.liveFacts().refinementEndpointStatus.isEmpty());

        QTRY_VERIFY(server.hasPendingConnections());
        QVERIFY(serveOnce(server, "200 OK", R"({"data":[{"id":"first"},{"id":"second"}]})")
                    .startsWith("GET /v1/models"));
        QTRY_COMPARE(settings.dictationSnapshot().refinement.services.choice(QStringLiteral("endpoint")).model, QString("first"));
        QCOMPARE(setup.liveFacts().refinementEndpointStatus, QString("Connected. Models available: 2."));
        QCOMPARE(setup.liveFacts().refinementEndpointModels, QStringList({"first", "second"}));
        QVERIFY(!test::appRequestArrived(server, 1000));
    }

    void sharedChoicesPreserveSavedConfiguration()
    {
        const QList<DetectedRunner> runners{{"ollama", "Ollama", {}, {}, {"other", "gemma4:e4b:latest"}},
                                             {"lmstudio", "LM Studio", {}, {}, {"studio-model"}}};
        const CleanupModel suggestion{"gemma4:e4b", "Gemma", 100};
        auto choice = resolveRunnerChoice({"lmstudio", "studio-model"}, runners, suggestion);
        QCOMPARE(choice.selection.runner, QString("lmstudio"));
        QCOMPARE(choice.available->id, QString("lmstudio"));
        choice = resolveRunnerChoice({"missing", "saved-model"}, runners, suggestion);
        QVERIFY(!choice.available);
        QCOMPARE(choice.selection.model, QString("saved-model"));
        choice = resolveRunnerChoice({{}, {}}, runners, suggestion);
        QCOMPARE(choice.selection.runner, QString("ollama"));
        QCOMPARE(choice.selection.model, QString("gemma4:e4b:latest"));
        QVERIFY(!choice.offerPull);
        choice = resolveRunnerChoice({"ollama", "saved-model"}, runners, CleanupModel{"absent", {}, 0});
        QVERIFY(choice.offerPull);
        QVERIFY(choice.showSuggestion);
        choice = resolveRunnerChoice({"ollama", "saved-model"}, runners, std::nullopt);
        QVERIFY(choice.showSuggestion);
        QVERIFY(!choice.offerPull);
        // A pull is saved under the name Ollama lists it by.
        QCOMPARE(ollamaListedName("gemma4:e4b"), QString("gemma4:e4b"));
        QCOMPARE(ollamaListedName("LiquidAI/lfm2.5-1.2b-instruct"), QString("LiquidAI/lfm2.5-1.2b-instruct:latest"));
    }

    void interruptedDownloadsResumeButCancelledOnesDoNot()
    {
        QTemporaryDir directory;
        QTcpServer server;
        QVERIFY(server.listen(QHostAddress::LocalHost));
        const QUrl origin(QString("http://127.0.0.1:%1").arg(server.serverPort()));
        const auto &model = *findLocalModel("moonshine-small");
        SettingsStore settings;
        settings.raw().clear();
        ProviderRegistry providers;
        {
            LocalModelStore models(directory.path(), origin);
            LocalSetup setup(settings, providers, models);
            setup.download(model);
            QVERIFY(models.isDownloading(model.id));
        }
        {
            LocalModelStore models(directory.path(), origin);
            LocalSetup setup(settings, providers, models);
            QTRY_VERIFY(models.isDownloading(model.id));
            setup.cancelDownload(model.id);
        }
        LocalModelStore models(directory.path(), origin);
        LocalSetup setup(settings, providers, models);
        QCoreApplication::processEvents();
        QVERIFY(!models.isDownloading(model.id));
    }

    void speechModelChoiceAndDisplayAreShared()
    {
        QTemporaryDir directory;
        SettingsStore settings;
        settings.raw().clear();
        ProviderRegistry providers;
        LocalModelStore models(directory.path(), QUrl("http://127.0.0.1:1"));
#ifdef SPEECHER_WITH_LOCAL_SPEECH
        providers.registerSpeechProvider({"local", "Local model"},
            [&models, worker = std::make_shared<LocalSpeechWorker>()](QObject *parent) {
                return new LocalSpeechTranscriber(models, worker, parent);
            });
#endif
        LocalSetup setup(settings, providers, models);
        QVERIFY(!settings.dictationSnapshot().speech.local.modelChosen);
        auto unchanged = settings.dictationSnapshot().speech.local;
        unchanged.idleUnloadMinutes = 60;
        settings.edit([&](AppSettings &draft) { draft.speech.local = unchanged; return true; });
        QVERIFY(!settings.dictationSnapshot().speech.local.modelChosen);
        const auto beforeProbe = localModelId(settings.dictationSnapshot().speech);
        setup.initializeSpeechModel();
        QVERIFY(!settings.dictationSnapshot().speech.local.modelChosen);
        QCOMPARE(localModelId(settings.dictationSnapshot().speech), beforeProbe);
#ifdef SPEECHER_WITH_LOCAL_SPEECH
        setup.probeHardware();
        // The first Metal device init compiles ggml's shaders, which took
        // about 45 s on a CI runner; the suite has 120 s.
        QTRY_VERIFY_WITH_TIMEOUT(setup.hardwareKnown(), 90000);
        const AppSettings probed = settings.dictationSnapshot();
        QCOMPARE(localModelId(probed.speech), setup.suggestedModel(probed).id);
        QCOMPARE(setup.speechModelChoice(probed).id, setup.suggestedModel(probed).id);
        QVERIFY(!settings.dictationSnapshot().speech.local.modelChosen);
#endif
        settings.edit([](AppSettings &draft) {
            localModelId(draft.speech) = "cohere";
            draft.speech.local.modelChosen = true;
            return true;
        });
        setup.initializeSpeechModel();
        QCOMPARE(setup.speechModelChoice(settings.dictationSnapshot()).id, QString("cohere"));
        const auto &model = *findLocalModel("cohere");
        auto speech = settings.snapshot().speech;
        QVERIFY(!setup.modelState(model, speech).inUse);
        // A result belongs to where it ran, so switching Runs on leaves the
        // model unmeasured until it is tested there.
        auto local = settings.dictationSnapshot().speech.local;
        local.speedTestSeconds.insert(localSpeedTestKey(model.id, {QStringLiteral("cpu"), {}}), 0.8);
        settings.edit([&](AppSettings &draft) { draft.speech.local = local; return true; });
        QCOMPARE(measuredSpeedTestSeconds(settings.dictationSnapshot().speech.local, model.id), std::nullopt);
        local.runsOn = {QStringLiteral("cpu"), {}};
        settings.edit([&](AppSettings &draft) { draft.speech.local = local; return true; });
        QCOMPARE(measuredSpeedTestSeconds(settings.dictationSnapshot().speech.local, model.id), std::optional(0.8));
        {
            QFile file(models.modelPath(model));
            QVERIFY(file.open(QIODevice::WriteOnly));
            QVERIFY(file.resize(model.sizeBytes));
        }
        speech.services.order = {QStringLiteral("local")};
        QVERIFY(setup.modelState(model, speech).inUse);
        speech.services.order = {QStringLiteral("claude")};
        QVERIFY(!setup.modelState(model, speech).inUse);
#ifdef SPEECHER_WITH_LOCAL_SPEECH
        auto *provider = qobject_cast<LocalSpeechTranscriber *>(providers.speechProvider("local"));
        emit provider->speedTestFinished(model.id, 0, "speed problem");
        QCOMPARE(setup.modelState(model, speech).problem, QString("speed problem"));
#endif
        emit models.downloadFailed(model.id, "download problem");
        QCOMPARE(setup.modelState(model, speech).problem, QString("download problem"));
    }

    void fitFollowsWhereModelsRun()
    {
        // A 2 GiB card and 16 GB of free RAM: Qwen3-ASR's 2.95 GB is too
        // large for the card, but fits on the CPU.
        HardwareSummary hardware;
        hardware.profile.accelerator = HardwareProfile::Accelerator::DedicatedGpu;
        hardware.profile.availableRamBytes = 16 * gb;
        hardware.profile.gpuMemoryBytes = 2 * gib;
        LocalSpeechEngine::Device card;
        card.id = QStringLiteral("0000:01:00.0");
        card.kind = QStringLiteral("vulkan");
        card.type = LocalSpeechEngine::Device::Type::Gpu;
        card.memoryTotalBytes = 2 * gib;
        hardware.gpus = {card};
        const LocalModel &qwen = *findLocalModel(QStringLiteral("qwen3-asr"));

        QCOMPARE(modelFit(qwen, runsOnProfile(hardware, {})), ModelFit::TooLarge);
        QCOMPARE(modelFit(qwen, runsOnProfile(hardware, {QStringLiteral("cpu"), {}})), ModelFit::Fits);
        QCOMPARE(modelFit(qwen, runsOnProfile(hardware, {QStringLiteral("vulkan"), card.id})), ModelFit::TooLarge);
        // A card saved before backends could be chosen is still that card.
        QCOMPARE(modelFit(qwen, runsOnProfile(hardware, {QStringLiteral("auto"), card.id})), ModelFit::TooLarge);

        // LocalSetup fits against the Runs on choice it is given.
        QTemporaryDir directory;
        SettingsStore settings;
        settings.raw().clear();
        ProviderRegistry providers;
        LocalModelStore models(directory.path(), QUrl("http://127.0.0.1:1"));
        LocalSetup setup(settings, providers, models);
        LocalSetupTestAccess::setHardware(setup, hardware);
        LocalSpeechSettings local;
        QCOMPARE(setup.fit(qwen, local), std::optional(ModelFit::TooLarge));
        local.runsOn = {QStringLiteral("cpu"), {}};
        QCOMPARE(setup.fit(qwen, local), std::optional(ModelFit::Fits));
    }

    // Acceleration offers Automatic, the CPU and each backend a card here
    // reaches, and keeps a saved one no card reaches; a backend names its own
    // cards once each, and a card saved under Automatic, or gone, stays listed.
    void accelerationAndCardChoicesFollowTheCardsHere()
    {
        const QString nvidia = QStringLiteral("0000:01:00.0");
        const QString amd = QStringLiteral("0000:0e:00.0");
        const QList<LocalGpu> gpus{{QStringLiteral("vulkan"), nvidia, QStringLiteral("RTX 4070")},
                                   {QStringLiteral("vulkan"), amd, QStringLiteral("Radeon")},
                                   {QStringLiteral("cuda"), nvidia, QStringLiteral("RTX 4070")}};
        const auto backends = [](const QList<LocalAccelerationChoice> &choices) {
            QStringList ids;
            for (const LocalAccelerationChoice &choice : choices) {
                ids.append(choice.backend + (choice.available ? QString() : QStringLiteral(" (unavailable)")));
            }
            return ids;
        };
        const auto cards = [](const QList<LocalGpu> &choices) {
            QStringList ids;
            for (const LocalGpu &card : choices) {
                ids.append(card.deviceId + QLatin1Char('=') + card.description);
            }
            return ids;
        };

        QCOMPARE(backends(localAccelerationChoices(gpus, {})), QStringList({"auto", "cpu", "vulkan", "cuda"}));
        QCOMPARE(backends(localAccelerationChoices({}, {QStringLiteral("metal"), {}})),
                 QStringList({"auto", "cpu", "metal (unavailable)"}));

        QVERIFY(localGraphicsCardChoices(gpus, {}).isEmpty());
        QVERIFY(localGraphicsCardChoices(gpus, {QStringLiteral("cpu"), {}}).isEmpty());
        QCOMPARE(cards(localGraphicsCardChoices(gpus, {QStringLiteral("vulkan"), {}})),
                 QStringList({nvidia + "=RTX 4070", amd + "=Radeon"}));
        QCOMPARE(cards(localGraphicsCardChoices(gpus, {QStringLiteral("auto"), amd})), QStringList({amd + "=Radeon"}));
        QCOMPARE(cards(localGraphicsCardChoices(gpus, {QStringLiteral("cuda"), amd})),
                 QStringList({nvidia + "=RTX 4070", amd + "="}));
    }

    // Cancelling a pull ends it without an error to show.
    void cancellingAPullEndsItQuietly()
    {
        SettingsStore settings;
        settings.raw().clear();
        // No Quick cleanup in the order, whose download would start too.
        settings.edit([](AppSettings &draft) {
            draft.refinement.services.order = {QStringLiteral("openai")};
            return true;
        });
        ProviderRegistry providers;
        QTemporaryDir directory;
        LocalModelStore models(directory.path(), QUrl("http://127.0.0.1:1"));
        LocalSetup setup(settings, providers, models);
        QSignalSpy changed(&setup, &LocalSetup::changed);

        setup.pullCleanupModel(QStringLiteral("gemma4:e4b"));
        QVERIFY(setup.pull().running);
        setup.cancelPull();
        QVERIFY(!setup.pull().running);
        QVERIFY(setup.pull().error.isEmpty());
        QCOMPARE(changed.count(), 2);
        QTest::qWait(100);
        QVERIFY(!setup.pull().running);
        QVERIFY(setup.pull().error.isEmpty());
        QCOMPARE(changed.count(), 2);
    }

#ifdef Q_OS_UNIX
    // A model whose file could not be deleted keeps its speed result and
    // stays the one dictation uses.
    void aModelThatStaysKeepsItsSettings()
    {
        SettingsStore settings;
        settings.raw().clear();
        ProviderRegistry providers;
        QTemporaryDir directory;
        LocalModelStore models(directory.path(), QUrl("http://127.0.0.1:1"));
        LocalSetup setup(settings, providers, models);
        const LocalModel &model = *findLocalModel("cohere");
        {
            QFile file(models.modelPath(model));
            QVERIFY(file.open(QIODevice::WriteOnly));
            QVERIFY(file.resize(model.sizeBytes));
        }
        const QString speedKey = localSpeedTestKey(model.id, {QStringLiteral("cpu"), {}});
        settings.edit([&](AppSettings &draft) {
            localModelId(draft.speech) = model.id;
            draft.speech.local.speedTestSeconds.insert(speedKey, 0.8);
            return true;
        });
        QFile folder(QFileInfo(models.modelPath(model)).absolutePath());
        const QFile::Permissions writable = folder.permissions();
        QVERIFY(folder.setPermissions(QFile::ReadOwner | QFile::ExeOwner));
        const auto restore = qScopeGuard([&] { folder.setPermissions(writable); });

        QVERIFY(!setup.removeModel(model));
        const SpeechSettings speech = settings.dictationSnapshot().speech;
        QCOMPARE(localModelId(speech), model.id);
        QCOMPARE(speech.local.speedTestSeconds.value(speedKey), 0.8);
    }
#endif

    void catalogEntriesArePinned()
    {
        for (const LocalModel &model : localModelCatalog() + QList{diarizationModel()}) {
            QCOMPARE(model.revision.size(), 40);
            QCOMPARE(model.sha256.size(), 64);
            QVERIFY(model.sizeBytes > 0);
        }
    }

    void fitComparesModelMemoryWithTheBudget()
    {
        // Parakeet needs 731 MB x 1.35 = 0.99 GB.
        const LocalModel &parakeet = *findLocalModel(QStringLiteral("parakeet"));
        HardwareProfile cpu;
        cpu.availableRamBytes = 5 * gb;      // budget 5 GB - 2 GiB = 2.85 GB
        QCOMPARE(modelFit(parakeet, cpu), ModelFit::Fits);
        cpu.availableRamBytes = 3 * gb;      // budget 0.85 GB
        QCOMPARE(modelFit(parakeet, cpu), ModelFit::TooLarge);
        cpu.availableRamBytes = 3.5 * gb;    // budget 1.35 GB
        QCOMPARE(modelFit(parakeet, cpu), ModelFit::Tight);

        // A dedicated GPU keeps 1 GiB back and ignores system RAM. Voxtral
        // Small needs 23.1 GB: too large for a 16 GB card, tight on a 24 GB one.
        const LocalModel &voxtral = *findLocalModel(QStringLiteral("voxtral-small"));
        HardwareProfile gpu;
        gpu.accelerator = HardwareProfile::Accelerator::DedicatedGpu;
        gpu.availableRamBytes = 64 * gb;
        gpu.gpuMemoryBytes = 16 * gib;
        QCOMPARE(modelFit(voxtral, gpu), ModelFit::TooLarge);
        gpu.gpuMemoryBytes = 24 * gib;
        QCOMPARE(modelFit(voxtral, gpu), ModelFit::Tight);

        // A 36 GB Mac: min(28 GB, 0.85 x (32.4 GB - 2.68 GB)) = 25.26 GB.
        QVERIFY(qAbs(double(memoryBudgetBytes(m4Max36GB())) - 25.258e9) < 0.01e9);
        QCOMPARE(modelFit(voxtral, m4Max36GB()), ModelFit::Tight);
    }

    void speedIsEstimatedFromTheNearestReferenceMachine()
    {
        const LocalModel &parakeet = *findLocalModel(QStringLiteral("parakeet"));
        const std::optional<SpeedEstimate> laptop = estimatedSpeed(parakeet, laptop4750u());
        QVERIFY(laptop);
        QCOMPARE(laptop->secondsFor10sSpeech, 10.0 / 26.01);
        QVERIFY(laptop->measuredOnThisChip);

        HardwareProfile otherPc = laptop4750u();
        otherPc.chipName = QStringLiteral("Intel Core i5-6200U");
        QVERIFY(!estimatedSpeed(parakeet, otherPc)->measuredOnThisChip);

        QCOMPARE(estimatedSpeed(parakeet, m4Max36GB())->secondsFor10sSpeech, 10.0 / 228.39);
        // transcribe.cpp never ran Voxtral Small on the 4750U.
        QVERIFY(!estimatedSpeed(*findLocalModel(QStringLiteral("voxtral-small")), otherPc));
    }

    void suggestionPrefersTheMostAccurateQuickStreamingModelThatFits()
    {
        // Values from the approved prototype's four machines.
        QCOMPARE(suggestedLocalModel(laptop4750u(), QStringLiteral("en")).id, QStringLiteral("parakeet"));
        QCOMPARE(suggestedLocalModel(m4Max36GB(), QStringLiteral("en")).id, QStringLiteral("parakeet"));

        // 4 GB, no GPU, little of it free: nothing fits, so the smallest model.
        HardwareProfile old;
        old.chipName = QStringLiteral("Intel Core i5-6200U");
        old.systemRamBytes = 4 * gb;
        old.availableRamBytes = 2.2 * gb;
        QCOMPARE(modelFit(*findLocalModel(QStringLiteral("moonshine-small")), old), ModelFit::TooLarge);
        QCOMPARE(suggestedLocalModel(old, QStringLiteral("en")).id, QStringLiteral("moonshine-small"));

        // Parakeet fits only tightly, both Moonshines fit: the more accurate one.
        HardwareProfile small;
        small.availableRamBytes = 3.8 * gb;
        QCOMPARE(modelFit(*findLocalModel(QStringLiteral("parakeet")), small), ModelFit::Tight);
        QCOMPARE(suggestedLocalModel(small, QStringLiteral("en")).id, QStringLiteral("moonshine-medium"));
    }

    // A language is one code in Speecher and every list; only the hint a
    // model gets is spelled its own way.
    void aLanguageIsOneCodeUntilTheModelNeedsItsOwn_data()
    {
        QTest::addColumn<QString>("language");
        QTest::addColumn<QStringList>("declared");
        QTest::addColumn<QString>("hint");
        const QStringList nemotron{QStringLiteral("en-US"), QStringLiteral("en-GB"), QStringLiteral("nb-NO"),
                                   QStringLiteral("zh-CN")};
        QTest::newRow("Filipino, Qwen3-ASR") << "tl" << QStringList{"en", "fil"} << "fil";
        QTest::newRow("Filipino, Whisper") << "tl" << QStringList{"tl", "fil"} << "tl";
        QTest::newRow("Chinese, a locale") << "zh" << nemotron << "zh-CN";
        QTest::newRow("English, the first of its locales") << "en" << nemotron << "en-US";
        QTest::newRow("Norwegian, a locale") << "no" << nemotron << "nb-NO";
        QTest::newRow("Norwegian, Whisper") << "no" << QStringList{"nn", "no"} << "no";
        // The model turns down what it doesn't declare.
        QTest::newRow("Cantonese") << "yue" << nemotron << "yue";
        QTest::newRow("Automatic") << "" << nemotron << "";
    }

    void aLanguageIsOneCodeUntilTheModelNeedsItsOwn()
    {
        QFETCH(QString, language);
        QFETCH(QStringList, declared);
        QTEST(localModelLanguageHint(language, declared), "hint");
    }

    void suggestionListensForTheSpokenLanguage()
    {
        // No streaming model takes German, so the smallest that does; the
        // Cohere models take it as a hint but don't detect a language.
        QCOMPARE(suggestedLocalModel(laptop4750u(), QStringLiteral("de")).id, QStringLiteral("cohere-2-nano"));
        QCOMPARE(suggestedLocalModel(laptop4750u(), QStringLiteral("auto")).id, QStringLiteral("whisper-turbo"));
        QVERIFY(!localModelListensFor(*findLocalModel(QStringLiteral("cohere-2-nano")), QStringLiteral("auto")));
        // Parakeet v3 takes Greek but is never suggested for it.
        QVERIFY(localModelListensFor(*findLocalModel(QStringLiteral("parakeet-v3")), QStringLiteral("el")));
        QCOMPARE(suggestedLocalModel(laptop4750u(), QStringLiteral("el")).id, QStringLiteral("cohere-2-nano"));
        // Nemotron streams 28 languages and is suggested only for Hindi, where
        // it isn't far behind another.
        QVERIFY(localModelListensFor(*findLocalModel(QStringLiteral("nemotron")), QStringLiteral("de")));
        QCOMPARE(suggestedLocalModel(laptop4750u(), QStringLiteral("hi")).id, QStringLiteral("nemotron"));
    }

    // Who downloaded Cohere Transcribe 2 while it was the Q8_0 file keeps it,
    // and a new download is the smaller one.
    void anEarlierFileStaysInUse()
    {
        QTemporaryDir dir;
        LocalModelStore store(dir.path(), QUrl(QStringLiteral("http://127.0.0.1:1")));
        const LocalModel &model = *findLocalModel(QStringLiteral("cohere-2"));
        const QString current = dir.filePath(QStringLiteral("cohere-transcribe-2.0-Q4_K_M.gguf"));
        const QString earlier = dir.filePath(QStringLiteral("cohere-transcribe-2.0-Q8_0.gguf"));
        const auto write = [](const QString &path, qint64 bytes) {
            QFile file(path);
            return file.open(QIODevice::WriteOnly) && file.resize(bytes);
        };
        QVERIFY(!store.isDownloaded(model));
        QCOMPARE(store.modelPath(model), current);

        QVERIFY(write(earlier, 2352361856));
        QVERIFY(store.isDownloaded(model));
        QCOMPARE(store.modelPath(model), earlier);
        QCOMPARE(store.downloadedBytes(model), 2352361856);

        QVERIFY(write(current, model.sizeBytes));
        QCOMPARE(store.modelPath(model), current);
        QVERIFY(store.remove(model));
        QVERIFY(!store.isDownloaded(model) && !QFile::exists(earlier) && !QFile::exists(current));

        // One cut short is no use to the new download, and gigabytes.
        QVERIFY(write(earlier + QStringLiteral(".part"), 4096));
        store.download(model);
        QVERIFY(!QFile::exists(earlier + QStringLiteral(".part")));
    }

    // With an NPU, a model that has a file for it is fetched as that where
    // Runs on may use the NPU, and either file does on Automatic.
    void aModelIsHereAsTheFileItsHardwareRuns()
    {
        QTemporaryDir dir;
        const LocalModel &model = *findLocalModel(QStringLiteral("parakeet-v3"));
        const LocalRunsOn npu{QStringLiteral("npu")};
        const LocalRunsOn cpu{QStringLiteral("cpu")};
        const LocalModelStore without(dir.path(), QUrl());
        QCOMPARE(without.versionFor(model, {}).fileName, model.fileName);

        LocalModelStore store(dir.path(), QUrl(), nullptr, true);
        const LocalModel version = store.versionFor(model, {});
        QCOMPARE(version.id, model.id);
        QCOMPARE(version.sizeBytes, model.npuFile->sizeBytes);
        QCOMPARE(store.versionFor(model, cpu).fileName, model.fileName);
        const LocalModel &whisper = *findLocalModel(QStringLiteral("whisper-turbo"));
        QCOMPARE(store.versionFor(whisper, npu).fileName, whisper.fileName);

        const auto place = [&](const QString &name, qint64 bytes) {
            const QString path = dir.filePath(name);
            QFile file(path);
            return QDir().mkpath(QFileInfo(path).path()) && file.open(QIODevice::WriteOnly) && file.resize(bytes);
        };
        QVERIFY(place(model.fileName, model.sizeBytes));
        QVERIFY(store.isDownloaded(model) && store.isDownloaded(model, cpu) && !store.isDownloaded(model, npu));
        QVERIFY(place(version.fileName, version.sizeBytes));
        QVERIFY(store.isDownloaded(model, npu));
        QCOMPARE(store.modelPath(model), dir.filePath(version.fileName));
        QCOMPARE(store.modelPath(model, cpu), dir.filePath(model.fileName));
        QCOMPARE(store.downloadedBytes(model), model.sizeBytes + version.sizeBytes);
        QVERIFY(store.remove(model));
        QCOMPARE(store.downloadedBytes(model), 0);
    }

    void downloadResumesAPartialFileAndVerifiesIt()
    {
        QTemporaryDir dir;
        QTcpServer server;
        const QByteArray content = QByteArray("GGUF") + QByteArray(4096, 'x') + "end";
        const LocalModel model = fakeModel(content);
        LocalModelStore store(dir.path(), listenLocally(server));
        writePart(store, model, content.left(1000));
        QSignalSpy finished(&store, &LocalModelStore::downloadFinished);
        QSignalSpy failed(&store, &LocalModelStore::downloadFailed);

        store.download(model);
        QVERIFY(store.isDownloading(model.id));
        const QByteArray request = serveOnce(server, "206 Partial Content", content.mid(1000));

        QVERIFY(request.startsWith("GET /owner/repo/resolve/abc123/fake.gguf "));
        QVERIFY(asksForRange(request, "bytes=1000-"));
        QVERIFY(finished.wait(5000));
        QCOMPARE(failed.size(), 0);
        QVERIFY(store.isDownloaded(model));
        QVERIFY(!store.isDownloading(model.id));
        QFile file(store.modelPath(model));
        QVERIFY(file.open(QIODevice::ReadOnly));
        QCOMPARE(file.readAll(), content);
        // Windows will not delete a file something still holds open.
        file.close();
        QVERIFY(!QFile::exists(store.modelPath(model) + QStringLiteral(".part")));

        QVERIFY(store.remove(model));
        QVERIFY(!QFile::exists(store.modelPath(model)));
    }

#ifdef SPEECHER_WITH_QUICK_CLEANUP
    void quickCleanupDownloadHonorsTheTestSwitch()
    {
        QTemporaryDir directory;
        QFile blockedDirectory(directory.filePath(QStringLiteral("not-a-directory")));
        QVERIFY(blockedDirectory.open(QIODevice::WriteOnly));
        blockedDirectory.close();
        SettingsStore settings;
        LocalModelStore models(blockedDirectory.fileName(), QUrl());
        ProviderRegistry providers;
        LocalSetup setup(settings, providers, models);

        QVERIFY(qEnvironmentVariableIsSet("SPEECHER_TEST_NO_QUICK_CLEANUP_DOWNLOAD"));
        setup.downloadQuickCleanup();
        QVERIFY(!models.isDownloading(quickCleanupModel().id));
    }

    void quickCleanupDownloadsWhenAProfileSelectsItAndCleanupIsOn()
    {
        qunsetenv("SPEECHER_TEST_NO_QUICK_CLEANUP_DOWNLOAD");
        const auto blockDownloads = qScopeGuard([] { qputenv("SPEECHER_TEST_NO_QUICK_CLEANUP_DOWNLOAD", "1"); });
        SettingsStore settings;
        settings.raw().clear();
        const auto clearSettings = qScopeGuard([&] { settings.raw().clear(); });
        const QString service = QStringLiteral("quickcleanup");
        QVERIFY(settings.edit([&](AppSettings &draft) {
            draft.refinement.enabled = false;
            ServiceChoice choice;
            choice.service = service;
            draft.refinement.writingProfiles.first().refinementFirst = choice;
            return true;
        }));

        QTemporaryDir directory;
        QFile blockedDirectory(directory.filePath(QStringLiteral("not-a-directory")));
        QVERIFY(blockedDirectory.open(QIODevice::WriteOnly));
        blockedDirectory.close();
        LocalModelStore models(blockedDirectory.fileName(), QUrl());
        ProviderRegistry providers;
        registerProviders(providers, nullptr, &models);
        const QString id = quickCleanupModel().id;
        QSignalSpy failed(&models, &LocalModelStore::downloadFailed);
        {
            LocalSetup setup(settings, providers, models);
            QCoreApplication::processEvents();
            QVERIFY(!models.isDownloading(id));
            QVERIFY(settings.edit([](AppSettings &draft) {
                draft.refinement.enabled = true;
                return true;
            }));
            QVERIFY(models.isDownloading(id));
            QTRY_COMPARE(failed.size(), 1);
            const QString error = failed.first().at(1).toString();
            QVERIFY(!error.isEmpty());
            const auto reports = providerReports(settings, setup, providers);
            const auto report = std::find_if(reports.cbegin(), reports.cend(), [&service](const ProviderReport &r) {
                return r.id == service;
            });
            QVERIFY(report != reports.cend());
            QCOMPARE(report->usable, std::optional(false));
            QCOMPARE(report->problem, error);
            QVERIFY(settings.edit([](AppSettings &draft) {
                draft.refinement.cleanupLevel = QStringLiteral("strong_polish");
                return true;
            }));
            QVERIFY(!models.isDownloading(id));
        }
        LocalSetup restarted(settings, providers, models);
        QTRY_COMPARE(failed.size(), 2);
    }

    void fullUrlDownloadResumesAndInstallsOnlyTheCleanupBundle()
    {
        QTemporaryDir directory;
        QTcpServer server;
        QFile fixture(QStringLiteral(SPEECHER_SOURCE_DIR "/tests/data/quick-cleanup-bundle.zip"));
        QVERIFY(fixture.open(QIODevice::ReadOnly));
        const QByteArray archive = fixture.readAll();
        LocalModel model = fakeModel(archive);
        model.fileName = QStringLiteral("bundle.zip");
        const QUrl serverUrl = listenLocally(server);
        model.downloadUrl = serverUrl.resolved(QUrl(QStringLiteral("/downloads/bundle.zip"))).toString();
        LocalModelStore store(directory.path(), QUrl(QStringLiteral("http://unused.invalid")));
        const QString destination = quickCleanupModelDirectory(store.directory());
        writePart(store, model, archive.left(25));
        QSignalSpy finished(&store, &LocalModelStore::downloadFinished);
        QSignalSpy failed(&store, &LocalModelStore::downloadFailed);

        store.download(model, [destination](const QString &path) { return installQuickCleanup(path, destination); });
        const QByteArray request = serveOnce(server, "206 Partial Content", archive.mid(25));
        QVERIFY(request.startsWith("GET /downloads/bundle.zip "));
        QVERIFY(asksForRange(request, "bytes=25-"));
        QTRY_VERIFY(!finished.isEmpty() || !failed.isEmpty());
        QVERIFY2(failed.isEmpty(), qPrintable(failed.isEmpty() ? QString() : failed.first().at(1).toString()));
        QVERIFY(quickCleanupInstalled(destination));
        QVERIFY(!QFile::exists(QDir(destination).filePath(QStringLiteral("ignored.txt"))));
        QVERIFY(!QFile::exists(store.modelPath(model) + QStringLiteral(".part")));
        QVERIFY(!QFile::exists(store.modelPath(model)));
    }
#endif

    void downloadWithTheWrongHashIsDeleted()
    {
        QTemporaryDir dir;
        QTcpServer server;
        const QByteArray content(2048, 'a');
        const LocalModel model = fakeModel(content);
        LocalModelStore store(dir.path(), listenLocally(server));
        QSignalSpy finished(&store, &LocalModelStore::downloadFinished);
        QSignalSpy failed(&store, &LocalModelStore::downloadFailed);

        store.download(model);
        serveOnce(server, "200 OK", QByteArray(2048, 'b'));

        QVERIFY(failed.wait(5000));
        QCOMPARE(failed.first().at(0).toString(), model.id);
        QVERIFY(failed.first().at(1).toString().contains(QStringLiteral("damaged")));
        QCOMPARE(finished.size(), 0);
        QVERIFY(!store.isDownloaded(model));
        QVERIFY(!QFile::exists(store.modelPath(model)));
        QVERIFY(!QFile::exists(store.modelPath(model) + QStringLiteral(".part")));
    }

    void interruptedDownloadKeepsWhatArrivedForTheNextTry()
    {
        QTemporaryDir dir;
        QTcpServer server;
        const QByteArray content(4000, 'c');
        const LocalModel model = fakeModel(content);
        LocalModelStore store(dir.path(), listenLocally(server));
        QSignalSpy failed(&store, &LocalModelStore::downloadFailed);

        store.download(model);
        // The server promises the whole file and hangs up after 1500 bytes.
        serveOnce(server, "200 OK", content.left(1500), content.size());

        QVERIFY(failed.wait(5000));
        QCOMPARE(QFileInfo(store.modelPath(model) + QStringLiteral(".part")).size(), 1500);
        QVERIFY(!store.isDownloading(model.id));
    }

    void cancelKeepsThePartialFile()
    {
        QTemporaryDir dir;
        QTcpServer server;
        const QByteArray content(4000, 'd');
        const LocalModel model = fakeModel(content);
        LocalModelStore store(dir.path(), listenLocally(server));
        QSignalSpy progress(&store, &LocalModelStore::downloadProgress);

        store.download(model);
        QVERIFY(server.waitForNewConnection(5000));
        QTcpSocket *socket = server.nextPendingConnection();
        test::readHttpRequest(socket, 2000);
        socket->write("HTTP/1.1 200 OK\r\nContent-Length: 4000\r\n\r\n" + content.left(1200));
        socket->flush();
        QTRY_VERIFY(!progress.isEmpty());
        store.cancel(model.id);

        QVERIFY(!store.isDownloading(model.id));
        QCOMPARE(QFileInfo(store.modelPath(model) + QStringLiteral(".part")).size(), 1200);
    }

    void serverIgnoringTheRangeRestartsFromZero()
    {
        QTemporaryDir dir;
        QTcpServer server;
        const QByteArray content = QByteArray(3000, 'e') + "tail";
        const LocalModel model = fakeModel(content);
        LocalModelStore store(dir.path(), listenLocally(server));
        writePart(store, model, QByteArray(1000, 'z'));
        QSignalSpy finished(&store, &LocalModelStore::downloadFinished);

        store.download(model);
        serveOnce(server, "200 OK", content);

        QVERIFY(finished.wait(5000));
        QFile file(store.modelPath(model));
        QVERIFY(file.open(QIODevice::ReadOnly));
        QCOMPARE(file.readAll(), content);
    }

    void rangeNotSatisfiableRestartsTheDownload()
    {
        QTemporaryDir dir;
        QTcpServer server;
        const QByteArray content(2500, 'f');
        const LocalModel model = fakeModel(content);
        LocalModelStore store(dir.path(), listenLocally(server));
        writePart(store, model, QByteArray(1000, 'z'));
        QSignalSpy finished(&store, &LocalModelStore::downloadFinished);

        store.download(model);
        QVERIFY(asksForRange(serveOnce(server, "416 Range Not Satisfiable", {}), "bytes=1000-"));
        // The retry comes from the event loop, which serveOnce does not run.
        QTRY_VERIFY(server.hasPendingConnections());
        const QByteArray retry = serveOnce(server, "200 OK", content);

        QVERIFY(retry.startsWith("GET "));
        QVERIFY(!retry.toLower().contains("\r\nrange:"));
        QVERIFY(finished.wait(5000));
        QVERIFY(store.isDownloaded(model));
    }

    void cancelDoesNotWaitForAnotherModelsHashCheck()
    {
        QTemporaryDir dir;
        QTcpServer server;
        LocalModelStore store(dir.path(), listenLocally(server));
        // A complete, sparse 512 MiB partial file goes straight to the hash
        // check. Its hash is wrong, which the check only learns at the end.
        LocalModel large = fakeModel({});
        large.id = QStringLiteral("large");
        large.fileName = QStringLiteral("large.gguf");
        large.sizeBytes = qint64(512) << 20;
        {
            QFile part(store.modelPath(large) + QStringLiteral(".part"));
            QVERIFY(part.open(QIODevice::WriteOnly));
            QVERIFY(part.resize(large.sizeBytes));
        }
        const LocalModel other = fakeModel("other");
        QSignalSpy failed(&store, &LocalModelStore::downloadFailed);

        QElapsedTimer timer;
        timer.start();
        store.download(large);
        store.download(other);
        store.cancel(other.id);
        const qint64 cancelMs = timer.elapsed();
        QVERIFY(failed.wait(60000));
        const qint64 hashMs = timer.elapsed();

        QCOMPARE(failed.first().at(0).toString(), large.id);
        QVERIFY2(cancelMs * 4 < hashMs, qPrintable(QStringLiteral("cancel took %1 ms of a %2 ms hash check")
                                                       .arg(cancelMs).arg(hashMs)));
    }
};

} // namespace

SPEECHER_TEST_SUITE(local_models, LocalModelsTests)

#include "test_local_models.moc"
