#include "common/service_order_rows.h"
#include "common/test_doubles.h"
#include "common/test_http.h"
#include "common/test_local_setup.h"
#include "common/test_suites.h"
#include "common/test_system_singletons.h"

#include "app/ApplicationController.h"
#include "app/LocalSetup.h"
#include "app/ProviderAvailability.h"
#include "core/SettingsStore.h"
#include "core/settings/SettingsKeys.h"
#include "frontend/quick/host/QuickAccounts.h"
#include "frontend/quick/host/QuickApps.h"
#include "frontend/quick/host/QuickAudio.h"
#include "frontend/quick/host/QuickLibrary.h"
#include "frontend/quick/host/QuickModels.h"
#include "frontend/quick/host/QuickNavigation.h"
#include "frontend/quick/host/QuickSettings.h"
#include "providers/LocalModelStore.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QQmlComponent>
#include <QQmlEngine>
#include <QQmlProperty>
#include <QScopeGuard>
#include <QSignalSpy>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTemporaryDir>

#include <algorithm>
#include <memory>

// The UI's QML modules are linked into the tests by test_quick_settings.cpp,
// which imports their plugins for the whole binary.

using namespace speecher;

namespace {

constexpr quint64 gb = 1000ull * 1000 * 1000;

// The entry with this id in a list of maps.
QVariantMap entry(const QVariantList &list, const QString &id)
{
    for (const QVariant &item : list) {
        if (item.toMap().value(QStringLiteral("id")).toString() == id) {
            return item.toMap();
        }
    }
    return {};
}

HardwareSummary laptop()
{
    HardwareSummary hardware;
    hardware.profile.accelerator = HardwareProfile::Accelerator::IntegratedGpu;
    hardware.profile.chipName = QStringLiteral("AMD Ryzen 7 PRO 4750U with Radeon Graphics");
    hardware.profile.systemRamBytes = 16 * gb;
    hardware.profile.availableRamBytes = 12 * gb;
    hardware.cpuThreads = 16;
    LocalSpeechEngine::Device card;
    card.id = QStringLiteral("0000:04:00.0");
    card.kind = QStringLiteral("vulkan");
    card.description = QStringLiteral("AMD Radeon Graphics");
    card.type = LocalSpeechEngine::Device::Type::IntegratedGpu;
    hardware.gpus = {card};
    return hardware;
}

// Answers one request on server with a JSON body.
void serveJson(QTcpServer &server, const QByteArray &body)
{
    QVERIFY(server.waitForNewConnection(5000));
    QTcpSocket *socket = server.nextPendingConnection();
    test::readHttpRequest(socket, 2000);
    socket->write("HTTP/1.1 200 OK\r\nContent-Type: application/json\r\nContent-Length: "
                  + QByteArray::number(body.size()) + "\r\nConnection: close\r\n\r\n" + body);
    socket->flush();
    socket->waitForBytesWritten(2000);
    socket->disconnectFromHost();
}

// Puts a file of the model's size where the store looks, which is all a
// finished download is to it.
void placeDownloaded(ApplicationController &controller, const QString &id)
{
    const LocalModel &model = *findLocalModel(id);
    const QString path = controller.localModelStore()->modelPath(model);
    QDir().mkpath(QFileInfo(path).path());
    QFile file(path);
    QVERIFY(file.open(QIODevice::WriteOnly));
    QVERIFY(file.resize(model.sizeBytes));
    file.close();
    emit controller.localSetup()->changed();
}

// Takes a model placeDownloaded put there away again.
void removeDownloaded(ApplicationController &controller, const QString &id)
{
    QFile::remove(controller.localModelStore()->modelPath(*findLocalModel(id)));
    emit controller.localSetup()->changed();
}

// Models' ModelChoice over the real Settings and Models, with the last toast
// it posted and a way to press that toast's buttons.
struct Choosing {
    // The key rows read Accounts, whose keyring reads fail at once here.
    struct KeyringTimeout {
        KeyringTimeout() { qputenv("SPEECHER_TEST_KEYRING_READ_TIMEOUT", "1"); }
        ~KeyringTimeout() { qunsetenv("SPEECHER_TEST_KEYRING_READ_TIMEOUT"); }
    } keyring;
    ApplicationController controller{true};
    QuickLibrary::ControllerScope library{&controller};
    // System's Settings is the one QML reads, made last.
    test::SystemSingletons system{&controller};
    QuickSettings &settings = system.settings;
    QuickModels models{&controller, &settings};
    QuickAccounts accounts{&controller};
    QuickNavigation navigation{nullptr};
    QQmlEngine engine;
    std::unique_ptr<QObject> harness;
    QObject *choice = nullptr;

    Choosing()
    {
        QQmlComponent component(&engine);
        component.setData(R"(
import QtQuick
import Speecher.App
import Speecher.Controls
QtObject {
    id: harness
    readonly property QtObject choice: ModelChoice
    property var toast: null
    readonly property string toastText: toast ? toast.text : ""
    readonly property Connections posts: Connections {
        target: Toaster
        function onPosted(posted) { harness.toast = posted }
    }
    function press(text) { harness.toast.actions.find(a => a.text === text).action() }
}
)",
                          QUrl());
        harness.reset(component.create());
        if (!harness) {
            qWarning().noquote() << component.errorString();
            return;
        }
        choice = harness->property("choice").value<QObject *>();
    }
    // Calls one of ModelChoice's functions, which take each argument as a
    // QVariant.
    template <typename... Args>
    void call(const char *method, const Args &...args)
    {
        QVERIFY(QMetaObject::invokeMethod(choice, method, QArgument<QVariant>("QVariant", QVariant(args))...));
    }
    void press(const QString &button) { QVERIFY(QMetaObject::invokeMethod(harness.get(), "press", Q_ARG(QVariant, button))); }
    QString toast() const { return harness->property("toastText").toString(); }
    QStringList order(const QString &row) const { return test::servicesOf(settings.values().value(row)); }
    QString model(const QString &row, const QString &service) const
    {
        for (const QVariant &item : settings.values().value(row).toList()) {
            if (item.toMap().value(QStringLiteral("service")).toString() == service) {
                return item.toMap().value(QStringLiteral("model")).toString();
            }
        }
        return {};
    }
    QVariantMap pending(const QString &role) const
    {
        return choice->property("pending").value<QJSValue>().toVariant().toMap().value(role).toMap();
    }
};

// The step in setup's choices with this id.
QVariantMap setupStep(QObject *choices, const QString &id)
{
    return entry(choices->property("steps").toList(), id);
}

} // namespace

// The UI's Models singleton: core's providers, the Local Model catalog, the
// hardware, runners and endpoint checks as plain values, and its operations
// through LocalSetup and the store.
class QuickModelsTests : public QObject {
    Q_OBJECT

private slots:
    void init()
    {
        SettingsStore settings;
        settings.raw().clear();
        // Nothing here reads this user's Claude Code sign-in.
        settings.raw().setValue(SettingsKeys::ClaudeCredentialsPath, m_home.filePath(QStringLiteral("claude.json")));
        failOnUnexpectedWarnings();
    }

    // Each provider says where it stands as core judges it: a sign-in nobody
    // has seen is unknown, one seen missing is signed out with core's
    // sentence, and a Custom Endpoint with no server says so.
    void providersCarryTheirStateAndCoresProblem()
    {
        ApplicationController controller(true);
        QuickSettings settings(&controller);
        QuickModels models(&controller, &settings);
        QSignalSpy changed(&models, &QuickModels::changed);

        QVariantMap codex = entry(models.speechServices(), QStringLiteral("codex"));
        QCOMPARE(codex.value(QStringLiteral("label")).toString(), QStringLiteral("ChatGPT"));
        QCOMPARE(codex.value(QStringLiteral("state")).toString(), QStringLiteral("unknown"));
        QVERIFY(codex.value(QStringLiteral("problem")).toString().isEmpty());
        const QVariantMap endpoint = entry(models.speechServices(), QStringLiteral("endpoint"));
        QCOMPARE(endpoint.value(QStringLiteral("state")).toString(), QStringLiteral("noServer"));
        QCOMPARE(endpoint.value(QStringLiteral("problem")).toString(), QStringLiteral("No server URL is set."));

        controller.providerAvailability()->noteSignIn(QStringLiteral("codex"), false);
        controller.providerAvailability()->noteSignIn(QStringLiteral("claude"), true);
        QVERIFY(changed.count() >= 1);
        codex = entry(models.speechServices(), QStringLiteral("codex"));
        QCOMPARE(codex.value(QStringLiteral("state")).toString(), QStringLiteral("signedOut"));
        QCOMPARE(codex.value(QStringLiteral("problem")).toString(), QStringLiteral("Not signed in to ChatGPT."));
        QCOMPARE(entry(models.speechServices(), QStringLiteral("claude")).value(QStringLiteral("state")).toString(),
                 QStringLiteral("ready"));

        const QVariantMap openAi = entry(models.refinementProviders(), QStringLiteral("openai"));
        QCOMPARE(openAi.value(QStringLiteral("label")).toString(), QStringLiteral("ChatGPT"));
        QVERIFY(openAi.value(QStringLiteral("readsScreenshots")).toBool());
        QVERIFY(!entry(models.refinementProviders(), QStringLiteral("local")).value(QStringLiteral("readsScreenshots")).toBool());
        // The services' bars, numbers only.
        const QVariantList bars = models.speechRatings().value(QStringLiteral("codex")).toMap().value(QStringLiteral("bars")).toList();
        QCOMPARE(bars.size(), 2);
        QCOMPARE(bars.at(0).toMap().value(QStringLiteral("measure")).toString(), QStringLiteral("accuracy"));
        QCOMPARE(bars.at(0).toMap().value(QStringLiteral("value")).toDouble(), 8.5);
    }

    // Each speech service lists the languages core says it listens for, so
    // the UI can show them; Automatic is not one of them.
    void speechServicesCarryTheirLanguages()
    {
        ApplicationController controller(true);
        QuickSettings settings(&controller);
        QuickModels models(&controller, &settings);
        const auto languages = [&models](const QString &id) {
            return entry(models.speechServices(), id).value(QStringLiteral("languages")).toStringList();
        };

        QCOMPARE(languages(QStringLiteral("codex")).size(), 67);
        QVERIFY(languages(QStringLiteral("codex")).contains(QStringLiteral("cy")));
        QCOMPARE(languages(QStringLiteral("claude")).size(), 52);
        QVERIFY(!languages(QStringLiteral("claude")).contains(QStringLiteral("cy")));
        QVERIFY(!languages(QStringLiteral("claude")).contains(QStringLiteral("auto")));

        // What the Speech page's fallback pickers show: whether a service
        // offers Automatic, and the language it listens for in the chain.
        AppSettings draft = controller.settings()->dictationSnapshot();
        draft.speech.services.choice(QStringLiteral("codex")).language = QStringLiteral("cy");
        controller.settings()->applySnapshot(draft);
        const QVariantMap codex = entry(models.speechServices(), QStringLiteral("codex"));
        QVERIFY(codex.value(QStringLiteral("detects")).toBool());
        QCOMPARE(codex.value(QStringLiteral("spokenLanguage")).toString(), QStringLiteral("cy"));
        QCOMPARE(entry(models.speechServices(), QStringLiteral("claude")).value(QStringLiteral("spokenLanguage")).toString(),
                 QStringLiteral("en"));
    }

    // Before the probe answers nothing fits, is suggested, estimated or
    // rated on this computer; its answer brings all four and the hardware.
    void theHardwareProbeBringsFitsSuggestionsAndRatings()
    {
        ApplicationController controller(true);
        QuickSettings settings(&controller);
        QuickModels models(&controller, &settings);
        const QString parakeet = QStringLiteral("parakeet");

        QVERIFY(!models.hardwareKnown());
        QVERIFY(models.computer().isEmpty());
        QVERIFY(models.suggestedModel().isEmpty());
        QVERIFY(!models.speechRatings().contains(QStringLiteral("local")));
        QVariantMap model = entry(models.catalog(), parakeet);
        QCOMPARE(model.value(QStringLiteral("name")).toString(), QStringLiteral("Parakeet 0.6B"));
        QCOMPARE(model.value(QStringLiteral("rating")).toString(), QStringLiteral("recommended"));
        QCOMPARE(model.value(QStringLiteral("fit")).toString(), QString());
        QVERIFY(model.value(QStringLiteral("estimatedSeconds")).isNull());
        QCOMPARE(model.value(QStringLiteral("languages")).toStringList(), QStringList{QStringLiteral("en")});

        QSignalSpy changed(&models, &QuickModels::changed);
        LocalSetupTestAccess::setHardware(*controller.localSetup(), laptop());
        QCOMPARE(changed.count(), 1);
        QVERIFY(models.hardwareKnown());
        QCOMPARE(models.computer().value(QStringLiteral("threads")).toInt(), 16);
        QCOMPARE(models.computer().value(QStringLiteral("gpu")).toString(), QStringLiteral("AMD Radeon Graphics"));
        QCOMPARE(models.computer().value(QStringLiteral("gpuMemoryBytes")).toDouble(), 0.0);
        QCOMPARE(models.suggestedModel(), parakeet);
        model = entry(models.catalog(), parakeet);
        QCOMPARE(model.value(QStringLiteral("fit")).toString(), QStringLiteral("fits"));
        QVERIFY(model.value(QStringLiteral("estimatedSeconds")).toDouble() > 0);
#ifdef SPEECHER_WITH_LOCAL_SPEECH
        // Only a build that runs models here offers Local Model to rate.
        QCOMPARE(models.speechRatings().value(QStringLiteral("local")).toMap().value(QStringLiteral("ratedModel")).toString(),
                 QStringLiteral("Parakeet 0.6B"));
#endif
        // The card's backend is a choice, and the integrated card runs it.
        QCOMPARE(entry(models.accelerationOptions(), QStringLiteral("vulkan")).value(QStringLiteral("label")).toString(),
                 QStringLiteral("Vulkan"));
        QVERIFY(entry(models.accelerationOptions(), QStringLiteral("cuda")).isEmpty());

        // Nothing changed, nothing announced.
        controller.localSetup()->changed();
        QCOMPARE(changed.count(), 1);
    }

    // Models reads the settings as Settings shows them, so a Spoken
    // Language drafted in setup that the drafted first service can't hear
    // is a problem at once, and stops being one when the draft goes; the
    // saved settings never change.
    void theServicesFollowSetupsDraft()
    {
        ApplicationController controller(true);
        QuickSettings settings(&controller);
        QuickModels models(&controller, &settings);
        const AppSettings before = controller.settings()->dictationSnapshot();
        settings.startDraft({QStringLiteral("speechServices"), QStringLiteral("spokenLanguage")});
        settings.set(QStringLiteral("speechServices"), test::serviceOrder({QStringLiteral("claude")}));
        settings.set(QStringLiteral("spokenLanguage"), QStringLiteral("cy"));
        QCOMPARE(models.spokenLanguageProblem(), QStringLiteral("Claude can't listen for Welsh. Choose another Spoken Language."));
        QCOMPARE(controller.settings()->dictationSnapshot().speech, before.speech);
        settings.dropDraft();
        QVERIFY(!models.spokenLanguageProblem().contains(QLatin1String("Welsh")));
    }

    // Use makes Local Model the service with that model chosen, the model
    // saved first so no save has Local Model first with another, as the
    // Settings singleton then reads it; a name that is no model changes
    // nothing.
    void useChoosesTheModelAndTheService()
    {
        ApplicationController controller(true);
        QuickSettings settings(&controller);
        QuickModels models(&controller, &settings);

        QStringList savedModels;
        connect(controller.settings(), &SettingsStore::snapshotApplied, this, [&] {
            const AppSettings saved = controller.settings()->dictationSnapshot();
            if (saved.speech.services.main() == QLatin1String("local")) {
                savedModels.append(localModelId(saved.speech));
            }
        });
        models.use(QStringLiteral("whisper-turbo"));
        QCOMPARE(savedModels, QStringList{QStringLiteral("whisper-turbo")});
        const AppSettings stored = SettingsStore().dictationSnapshot();
        QCOMPARE(stored.speech.services.main(), QStringLiteral("local"));
        QCOMPARE(localModelId(stored.speech), QStringLiteral("whisper-turbo"));
        QVERIFY(stored.speech.local.modelChosen);
        QCOMPARE(settings.values().value(QStringLiteral("speechLocalModel")).toString(), QStringLiteral("whisper-turbo"));
        QCOMPARE(models.localModelChoice(), QStringLiteral("whisper-turbo"));
        // Not downloaded, so dictation has no model to use yet.
        QVERIFY(models.inUse().isEmpty());

        QTest::ignoreMessage(QtWarningMsg, "Models.use: made-up is not a Local Model");
        models.use(QStringLiteral("made-up"));
        QCOMPARE(localModelId(SettingsStore().dictationSnapshot().speech), QStringLiteral("whisper-turbo"));
    }

    // In setup, Use makes Local Model first in the draft, not the saved
    // order, and the model it chose outlasts the draft's reorder: Finish
    // saves both.
    void useInSetupWaitsInTheDraft()
    {
        ApplicationController controller(true);
        QuickSettings settings(&controller);
        QuickModels models(&controller, &settings);
        const QString claude = QStringLiteral("claude");
        const QString codex = QStringLiteral("codex");
        const QString local = QStringLiteral("local");
        settings.set(QStringLiteral("speechServices"), test::serviceOrder({claude, codex, local}));
        settings.set(QStringLiteral("speechLocalModel"), QStringLiteral("parakeet"));
        settings.startDraft({QStringLiteral("speechServices")});
        // A reorder hands back every entry as it was read, Parakeet too.
        QVariantList reordered = settings.values().value(QStringLiteral("speechServices")).toList();
        reordered.swapItemsAt(0, 1);
        settings.set(QStringLiteral("speechServices"), reordered);

        models.use(QStringLiteral("whisper-turbo"));
        QCOMPARE(controller.settings()->dictationSnapshot().speech.services.order, (QStringList{claude, codex, local}));
        QCOMPARE(settings.shown().speech.services.order, (QStringList{local, codex, claude}));
        QCOMPARE(settings.values().value(QStringLiteral("speechLocalModel")).toString(), QStringLiteral("whisper-turbo"));
        QCOMPARE(models.localModelChoice(), QStringLiteral("whisper-turbo"));

        settings.saveDraft();
        const AppSettings stored = SettingsStore().dictationSnapshot();
        QCOMPARE(stored.speech.services.order, (QStringList{local, codex, claude}));
        QCOMPARE(localModelId(stored.speech), QStringLiteral("whisper-turbo"));
    }

    // A failed download is the model's problem until the next try, and a
    // running one reports its share.
    void downloadsReportProgressAndFailure()
    {
        ApplicationController controller(true);
        QuickSettings settings(&controller);
        QuickModels models(&controller, &settings);
        LocalModelStore *store = controller.localModelStore();
        const QString moonshine = QStringLiteral("moonshine-small");

        emit store->downloadFailed(moonshine, QStringLiteral("The disk is full."));
        QCOMPARE(entry(models.catalog(), moonshine).value(QStringLiteral("problem")).toString(),
                 QStringLiteral("The disk is full."));
        QVERIFY(models.downloads().isEmpty());
        QVERIFY(!models.downloaded().contains(moonshine));
    }

    // A connection check runs, then reports core's verdict and the server's
    // models; one that can't connect says why.
    void endpointChecksReportTheVerdict()
    {
        ApplicationController controller(true);
        QuickSettings settings(&controller);
        QuickModels models(&controller, &settings);
        QTcpServer server;
        QVERIFY(server.listen(QHostAddress::LocalHost));
        AppSettings draft = controller.settings()->dictationSnapshot();
        draft.speech.server.baseUrl = QStringLiteral("http://127.0.0.1:%1").arg(server.serverPort());
        controller.settings()->applySnapshot(draft);
        QVERIFY(!models.speechEndpoint().value(QStringLiteral("checked")).toBool());

        models.testSpeechEndpoint();
        QVERIFY(models.speechEndpoint().value(QStringLiteral("checking")).toBool());
        serveJson(server, R"({"data":[{"id":"whisper-1"},{"id":"distil"}]})");
        QTRY_VERIFY(!models.speechEndpoint().value(QStringLiteral("checking")).toBool());
        QVariantMap check = models.speechEndpoint();
        QVERIFY(check.value(QStringLiteral("checked")).toBool());
        QVERIFY(check.value(QStringLiteral("ok")).toBool());
        QCOMPARE(check.value(QStringLiteral("models")).toStringList(), QStringList({"whisper-1", "distil"}));
        QVERIFY(!check.value(QStringLiteral("status")).toString().isEmpty());

        // Port 1, where nothing listens: a port let go could be taken by a
        // server in another test process.
        draft.speech.server.baseUrl = QStringLiteral("http://127.0.0.1:1");
        controller.settings()->applySnapshot(draft);
        models.testSpeechEndpoint();
        QTRY_VERIFY(!models.speechEndpoint().value(QStringLiteral("checking")).toBool());
        check = models.speechEndpoint();
        QVERIFY(check.value(QStringLiteral("checked")).toBool());
        QVERIFY(!check.value(QStringLiteral("ok")).toBool());
        QVERIFY(!check.value(QStringLiteral("status")).toString().isEmpty());
        QVERIFY(check.value(QStringLiteral("models")).toStringList().isEmpty());
    }

    // Setup's Transcription step is done once the first service is ready,
    // or while Local Model's download runs. A sign-in nobody has checked, a
    // server never tested and one whose test failed are not; the failure is
    // the endpoint's problem, in core's words.
    void setupTranscriptionIsDoneOnlyOnceTheServiceIsReady()
    {
        ApplicationController controller(true);
        // The pages read Library, which works through this controller.
        const QuickLibrary::ControllerScope library(&controller);
        // A Codex whose sign-in check finds one.
        controller.providerRegistry()->registerSpeechProvider(
            {QStringLiteral("codex"), QStringLiteral("ChatGPT Codex")}, [](QObject *parent) {
                auto *codex = new test::FakeSpeechTranscriber(parent);
                codex->providerId = QStringLiteral("codex");
                return codex;
            });
        QuickSettings settings(&controller);
        QuickModels models(&controller, &settings);
        // Setup and the pages read System and Audio, as the host always has
        // them.
        test::SystemSingletons system(&controller);
        QuickAudio audio(&controller, nullptr, [] { return QList<AudioInputDeviceInfo>{}; });
        QQmlEngine engine;
        QQmlComponent component(&engine, QUrl(QStringLiteral("qrc:/qt/qml/Speecher/App/setup/SetupChoices.qml")));
        const std::unique_ptr<QObject> choices(component.create());
        QVERIFY2(choices, qPrintable(component.errorString()));
        const auto transcription = [&] { return setupStep(choices.get(), QStringLiteral("transcription")); };

        // As the step's order does, into setup's draft.
        const auto choose = [&](const QString &id) {
            system.settings.set(QStringLiteral("speechServices"), test::serviceOrder({id}));
        };
        choose(QStringLiteral("codex"));
        QVERIFY(!transcription().value(QStringLiteral("done")).toBool());
        QCOMPARE(transcription().value(QStringLiteral("verdict")).toString(), QStringLiteral("Checking…"));
        models.checkSignIns();
        QTRY_VERIFY(transcription().value(QStringLiteral("done")).toBool());

        QTcpServer server;
        QVERIFY(server.listen(QHostAddress::LocalHost));
        settings.set(QStringLiteral("speechEndpointUrl"), QStringLiteral("http://127.0.0.1:%1").arg(server.serverPort()));
        choose(QStringLiteral("endpoint"));
        QVERIFY(!transcription().value(QStringLiteral("done")).toBool());
        QCOMPARE(entry(models.speechServices(), QStringLiteral("endpoint")).value(QStringLiteral("state")).toString(),
                 QStringLiteral("unknown"));
        models.testSpeechEndpoint();
        serveJson(server, R"({"data":[{"id":"whisper-1"}]})");
        QTRY_COMPARE(entry(models.speechServices(), QStringLiteral("endpoint")).value(QStringLiteral("state")).toString(),
                     QStringLiteral("ready"));
        QVERIFY(transcription().value(QStringLiteral("done")).toBool());

        // Port 1, where nothing listens, as above.
        settings.set(QStringLiteral("speechEndpointUrl"), QStringLiteral("http://127.0.0.1:1"));
        models.testSpeechEndpoint();
        QTRY_VERIFY(!models.speechEndpoint().value(QStringLiteral("checking")).toBool());
        QVERIFY(!transcription().value(QStringLiteral("done")).toBool());
        const QVariantMap endpoint = entry(models.speechServices(), QStringLiteral("endpoint"));
        QCOMPARE(endpoint.value(QStringLiteral("state")).toString(), QStringLiteral("checkFailed"));
        QCOMPARE(endpoint.value(QStringLiteral("problem")).toString(),
                 models.speechEndpoint().value(QStringLiteral("status")).toString());
    }

    // A sign-in check that can't reach the service ends, leaves the sign-in
    // unknown and says why, and checking again can still find it.
    void setupSaysWhyASignInCheckFailedAndChecksAgain()
    {
        std::optional<ProviderFailure> answer =
            ProviderFailure{ProviderFailureKind::Timeout, QStringLiteral("ChatGPT didn't answer in time.")};
        const QString unanswered = answer->message;
        ApplicationController controller(true);
        // The pages read Library, which works through this controller.
        const QuickLibrary::ControllerScope library(&controller);
        controller.providerRegistry()->registerSpeechProvider(
            {QStringLiteral("codex"), QStringLiteral("ChatGPT Codex")}, [&answer](QObject *parent) {
                auto *codex = new test::FakeSpeechTranscriber(parent);
                codex->providerId = QStringLiteral("codex");
                codex->backgroundPrepare = true;
                codex->backgroundPrepareDelayMs = 50;
                codex->prepareFailure = answer;
                return codex;
            });
        QuickSettings settings(&controller);
        QuickModels models(&controller, &settings);
        // Setup and the pages read System and Audio, as the host always has
        // them.
        test::SystemSingletons system(&controller);
        QuickAudio audio(&controller, nullptr, [] { return QList<AudioInputDeviceInfo>{}; });
        QQmlEngine engine;
        QQmlComponent component(&engine, QUrl(QStringLiteral("qrc:/qt/qml/Speecher/App/setup/SetupChoices.qml")));
        const std::unique_ptr<QObject> choices(component.create());
        QVERIFY2(choices, qPrintable(component.errorString()));
        system.settings.set(QStringLiteral("speechServices"), test::serviceOrder({QStringLiteral("codex")}));
        const auto codex = [&] { return entry(models.speechServices(), QStringLiteral("codex")); };
        const auto transcription = [&] { return setupStep(choices.get(), QStringLiteral("transcription")); };

        models.checkSignIns();
        QVERIFY(codex().value(QStringLiteral("signInChecking")).toBool());
        QTRY_VERIFY(!codex().value(QStringLiteral("signInChecking")).toBool());
        QCOMPARE(codex().value(QStringLiteral("state")).toString(), QStringLiteral("unknown"));
        QCOMPARE(codex().value(QStringLiteral("signInCheckFailure")).toString(), unanswered);
        QVERIFY(!transcription().value(QStringLiteral("done")).toBool());
        QCOMPARE(transcription().value(QStringLiteral("verdict")).toString(), unanswered);

        answer.reset();
        models.checkSignIns();
        QVERIFY(codex().value(QStringLiteral("signInCheckFailure")).toString().isEmpty());
        QTRY_VERIFY(transcription().value(QStringLiteral("done")).toBool());
        QVERIFY(!codex().value(QStringLiteral("signInChecking")).toBool());
    }

    // Every runner is listed, those found running with their version and
    // models; Ollama without the suggested cleanup model offers to pull it.
    void runnersAndTheCleanupPull()
    {
        ApplicationController controller(true);
        QuickSettings settings(&controller);
        QuickModels models(&controller, &settings);
        LocalSetup &local = *controller.localSetup();
        LocalSetupTestAccess::setHardware(local, laptop());
        LocalSetupTestAccess::setRunners(local, {{QStringLiteral("ollama"), QStringLiteral("Ollama"),
                                                 QStringLiteral("0.34.4"), QStringLiteral("http://127.0.0.1:11434/v1"),
                                                 {QStringLiteral("qwen3:8b")}}});

        QCOMPARE(models.runners().size(), 3);
        const QVariantMap ollama = entry(models.runners(), QStringLiteral("ollama"));
        QVERIFY(ollama.value(QStringLiteral("running")).toBool());
        QCOMPARE(ollama.value(QStringLiteral("label")).toString(), QStringLiteral("Ollama 0.34.4"));
        QCOMPARE(ollama.value(QStringLiteral("models")).toStringList(), QStringList{QStringLiteral("qwen3:8b")});
        const QVariantMap lmStudio = entry(models.runners(), QStringLiteral("lmstudio"));
        QVERIFY(!lmStudio.value(QStringLiteral("running")).toBool());
        QCOMPARE(lmStudio.value(QStringLiteral("label")).toString(), QStringLiteral("LM Studio"));
        QVERIFY(models.runnersChecked());
        QVERIFY(!models.cleanupSuggestion().isEmpty());
        QVERIFY(models.offerPull());

        QSignalSpy pulled(&models, &QuickModels::pullChanged);
        models.pullCleanupModel();
        QVERIFY(models.pull().value(QStringLiteral("running")).toBool());
        QCOMPARE(models.pull().value(QStringLiteral("tag")).toString(),
                 models.cleanupSuggestion().value(QStringLiteral("tag")).toString());
        models.cancelPull();
        QVERIFY(!models.pull().value(QStringLiteral("running")).toBool());
        QVERIFY(models.pull().value(QStringLiteral("error")).toString().isEmpty());
        QVERIFY(pulled.count() >= 2);
    }

    // Use on Models puts the model first and the old first leaves the
    // order. Keep as backup puts it back as the first backup, and Undo puts
    // back the exact order Use replaced, models and all.
    void useReplacesTheFirstAndUndoPutsItBack()
    {
        Choosing choosing;
        QVERIFY(choosing.choice);
        const QString claude = QStringLiteral("claude");
        const QString codex = QStringLiteral("codex");
        const QString endpoint = QStringLiteral("endpoint");
        const QString rows = QStringLiteral("speechServices");
        choosing.settings.set(rows, test::serviceOrder({claude, codex, endpoint}));

        choosing.call("use", QStringLiteral("speech"), endpoint, QStringLiteral("whisper-1"));
        QCOMPARE(choosing.order(rows), (QStringList{endpoint, codex}));
        QCOMPARE(choosing.model(rows, endpoint), QStringLiteral("whisper-1"));
        QCOMPARE(choosing.toast(), QStringLiteral("whisper-1 is in use. Deepgram Nova 3 left the order."));
        choosing.press(QStringLiteral("Keep as backup"));
        QCOMPARE(choosing.order(rows), (QStringList{endpoint, claude, codex}));
        QCOMPARE(choosing.toast(), QStringLiteral("Deepgram Nova 3 is the first backup."));
        choosing.press(QStringLiteral("Undo"));
        QCOMPARE(choosing.order(rows), (QStringList{claude, codex, endpoint}));
        QCOMPARE(choosing.model(rows, endpoint), QString());

        // Use of the first service's own model leaves no one out.
        choosing.call("use", QStringLiteral("speech"), claude, QString());
        QCOMPARE(choosing.order(rows), (QStringList{claude, codex, endpoint}));
        QCOMPARE(choosing.toast(), QStringLiteral("Deepgram Nova 3 is in use."));
    }

    // Each other choice writes the order it names: Use as the service's
    // model keeps the backup's place, Remove from backups takes it out but
    // never the last, Add as backup appends, Edit order moves and removes,
    // and each toast's Undo puts the order back.
    void eachChoiceWritesItsOrder()
    {
        Choosing choosing;
        QVERIFY(choosing.choice);
        const QString openai = QStringLiteral("openai");
        const QString anthropic = QStringLiteral("anthropic");
        const QString endpoint = QStringLiteral("endpoint");
        const QString rows = QStringLiteral("refinementServices");
        const QString role = QStringLiteral("refinement");
        const QString haiku = choosing.models.anthropicModels().last().toMap().value(QStringLiteral("id")).toString();
        const QString otherGpt = choosing.models.openAiModels().last().toMap().value(QStringLiteral("id")).toString();
        choosing.settings.set(rows, test::serviceOrder({openai, anthropic}));

        choosing.call("setModel", role, anthropic, haiku);
        QCOMPARE(choosing.order(rows), (QStringList{openai, anthropic}));
        QCOMPARE(choosing.model(rows, anthropic), haiku);
        choosing.call("removeBackup", role, anthropic);
        QCOMPARE(choosing.order(rows), QStringList{openai});
        choosing.call("removeBackup", role, openai);
        QCOMPARE(choosing.order(rows), QStringList{openai});
        choosing.call("addBackup", role, endpoint, QStringLiteral("qwen3:8b"));
        QCOMPARE(choosing.order(rows), (QStringList{openai, endpoint}));
        QCOMPARE(choosing.model(rows, endpoint), QStringLiteral("qwen3:8b"));
        QCOMPARE(choosing.toast(), QStringLiteral("qwen3:8b is a backup."));
        choosing.call("use", role, openai, otherGpt);
        QCOMPARE(choosing.order(rows), (QStringList{openai, endpoint}));
        QCOMPARE(choosing.model(rows, openai), otherGpt);

        choosing.call("reorder", role, QStringList{endpoint, openai});
        QCOMPARE(choosing.order(rows), (QStringList{endpoint, openai}));
        QCOMPARE(choosing.toast(), QStringLiteral("qwen3:8b is in use."));
        choosing.press(QStringLiteral("Undo"));
        QCOMPARE(choosing.order(rows), (QStringList{openai, endpoint}));
        QCOMPARE(choosing.model(rows, openai), otherGpt);

        // Removing the first says what is in use now.
        choosing.call("reorder", role, QStringList{endpoint});
        QCOMPARE(choosing.order(rows), QStringList{endpoint});
        QVERIFY2(choosing.toast().startsWith(QStringLiteral("qwen3:8b is in use. ")) && choosing.toast().endsWith(QStringLiteral(" left the order.")),
                 qPrintable(choosing.toast()));
    }

    // A Local Model chosen before it has downloaded waits: the order stays
    // as it was until the download is done, then the model is first.
    // Choosing another replaces it, Don't switch drops it, and so does
    // setup's draft opening, rather than drafting it.
    void aChoiceWaitsForItsDownload()
    {
        Choosing choosing;
        QVERIFY(choosing.choice);
        const QString claude = QStringLiteral("claude");
        const QString local = QStringLiteral("local");
        const QString rows = QStringLiteral("speechServices");
        const QString speech = QStringLiteral("speech");
        const QString download = QStringLiteral("download");
        const QString use = QStringLiteral("use");
        const QString small = QStringLiteral("moonshine-small");
        const QString medium = QStringLiteral("moonshine-medium");
        const QString nano = QStringLiteral("cohere-2-nano");
        const auto cleanUp = qScopeGuard([&choosing, &small, &medium, &nano] {
            for (const QString &id : {small, medium, nano}) {
                removeDownloaded(choosing.controller, id);
            }
        });
        choosing.settings.set(rows, test::serviceOrder({claude}));

        choosing.call("hold", speech, local, small, download, use);
        QCOMPARE(choosing.pending(speech).value(QStringLiteral("model")).toString(), small);
        QVariant next;
        QVERIFY(QMetaObject::invokeMethod(choosing.choice, "nextLine", Q_RETURN_ARG(QVariant, next), Q_ARG(QVariant, speech)));
        QVERIFY2(next.toString().startsWith(QStringLiteral("Next: Moonshine")), qPrintable(next.toString()));
        choosing.call("hold", speech, local, medium, download, use);
        QCOMPARE(choosing.pending(speech).value(QStringLiteral("model")).toString(), medium);

        // The one it replaced finishes as downloaded, and nothing changes.
        placeDownloaded(choosing.controller, small);
        QCOMPARE(choosing.order(rows), QStringList{claude});
        QVERIFY(!choosing.pending(speech).isEmpty());
        placeDownloaded(choosing.controller, medium);
        QCOMPARE(choosing.order(rows).join(u','), local);
        QCOMPARE(choosing.settings.values().value(QStringLiteral("speechLocalModel")).toString(), medium);
        QVERIFY(choosing.pending(speech).isEmpty());
        QVERIFY2(choosing.toast().endsWith(QStringLiteral(" is in use. Deepgram Nova 3 left the order.")), qPrintable(choosing.toast()));

        choosing.call("hold", speech, local, nano, download, use);
        choosing.call("cancel", speech);
        QVERIFY(choosing.pending(speech).isEmpty());
        placeDownloaded(choosing.controller, nano);
        QCOMPARE(choosing.settings.values().value(QStringLiteral("speechLocalModel")).toString(), medium);
        removeDownloaded(choosing.controller, nano);

        choosing.call("hold", speech, local, nano, download, use);
        choosing.settings.startDraft({rows});
        QVERIFY(choosing.pending(speech).isEmpty());
        placeDownloaded(choosing.controller, nano);
        QCOMPARE(choosing.settings.values().value(QStringLiteral("speechLocalModel")).toString(), medium);
    }

    // A cleanup model chosen while Ollama pulls it waits for the pull and
    // for Ollama to list it after, then is first.
    void aChoiceWaitsForItsPull()
    {
        Choosing choosing;
        QVERIFY(choosing.choice);
        LocalSetup &local = *choosing.controller.localSetup();
        const QString role = QStringLiteral("refinement");
        const QString rows = QStringLiteral("refinementServices");
        const QString ollama = QStringLiteral("ollama");
        LocalSetupTestAccess::setHardware(local, laptop());
        LocalSetupTestAccess::setRunners(local, {{ollama, QStringLiteral("Ollama"), QStringLiteral("0.34.4"),
                                                 QStringLiteral("http://127.0.0.1:11434/v1"), {QStringLiteral("qwen3:8b")}}});
        choosing.settings.set(QStringLiteral("localRunner"), ollama);
        choosing.settings.set(rows, test::serviceOrder({QStringLiteral("openai")}));
        const QString tag = choosing.models.cleanupSuggestion().value(QStringLiteral("tag")).toString();
        QVERIFY(!tag.isEmpty());

        LocalSetupTestAccess::startPull(local, tag);
        choosing.call("choose", role, QStringLiteral("local"), tag);
        QCOMPARE(choosing.pending(role).value(QStringLiteral("job")).toString(), QStringLiteral("pull"));
        QCOMPARE(choosing.order(rows), QStringList{QStringLiteral("openai")});

        // Ollama lists what it pulled once asked again.
        LocalSetupTestAccess::finishPull(local);
        QCOMPARE(choosing.pending(role).value(QStringLiteral("model")).toString(), tag);
        LocalSetupTestAccess::setRunners(local, {{ollama, QStringLiteral("Ollama"), QStringLiteral("0.34.4"),
                                                 QStringLiteral("http://127.0.0.1:11434/v1"),
                                                 {tag + QStringLiteral(":latest")}}});
        QCOMPARE(choosing.order(rows), QStringList{QStringLiteral("local")});
        QCOMPARE(choosing.model(rows, QStringLiteral("local")), tag);
        QVERIFY(choosing.pending(role).isEmpty());
        QVERIFY2(choosing.toast().contains(QStringLiteral(" left the order.")), qPrintable(choosing.toast()));
    }

    // Use as This computer's model and Add as backup wait like Use does for
    // a model still to download or pull: the order is not written until it
    // is here.
    void backupsAndModelsWaitForTheirModel()
    {
        Choosing choosing;
        QVERIFY(choosing.choice);
        LocalSetup &local = *choosing.controller.localSetup();
        const QString role = QStringLiteral("refinement");
        const QString rows = QStringLiteral("refinementServices");
        const QString ollama = QStringLiteral("ollama");
        const QString openai = QStringLiteral("openai");
        const QString qwen = QStringLiteral("qwen3:8b");
        LocalSetupTestAccess::setHardware(local, laptop());
        LocalSetupTestAccess::setRunners(local, {{ollama, QStringLiteral("Ollama"), QStringLiteral("0.34.4"),
                                                 QStringLiteral("http://127.0.0.1:11434/v1"), {qwen}}});
        choosing.settings.set(QStringLiteral("localRunner"), ollama);
        const QString tag = choosing.models.cleanupSuggestion().value(QStringLiteral("tag")).toString();
        const auto pulled = [&] {
            LocalSetupTestAccess::finishPull(local);
            LocalSetupTestAccess::setRunners(local, {{ollama, QStringLiteral("Ollama"), QStringLiteral("0.34.4"),
                                                     QStringLiteral("http://127.0.0.1:11434/v1"),
                                                     {qwen, tag + QStringLiteral(":latest")}}});
        };

        choosing.settings.set(rows, test::serviceOrder({openai}));
        LocalSetupTestAccess::startPull(local, tag);
        choosing.call("addBackup", role, QStringLiteral("local"), tag);
        QCOMPARE(choosing.order(rows), QStringList{openai});
        QCOMPARE(choosing.pending(role).value(QStringLiteral("job")).toString(), QStringLiteral("pull"));
        // What waits says it will be a backup, not the model in use next.
        QVariant waiting;
        QVERIFY(QMetaObject::invokeMethod(choosing.choice, "nextLine", Q_RETURN_ARG(QVariant, waiting),
                                          Q_ARG(QVariant, role)));
        QVERIFY2(waiting.toString().startsWith(QStringLiteral("Adding ")) && waiting.toString().contains(QStringLiteral(" as a backup, ")),
                 qPrintable(waiting.toString()));
        pulled();
        QCOMPARE(choosing.order(rows), (QStringList{openai, QStringLiteral("local")}));
        QCOMPARE(choosing.model(rows, QStringLiteral("local")), tag);
        QVERIFY2(choosing.toast().endsWith(QStringLiteral(" is a backup.")), qPrintable(choosing.toast()));

        LocalSetupTestAccess::setRunners(local, {{ollama, QStringLiteral("Ollama"), QStringLiteral("0.34.4"),
                                                 QStringLiteral("http://127.0.0.1:11434/v1"), {qwen}}});
        choosing.call("setModel", role, QStringLiteral("local"), qwen);
        LocalSetupTestAccess::startPull(local, tag);
        choosing.call("setModel", role, QStringLiteral("local"), tag);
        QCOMPARE(choosing.model(rows, QStringLiteral("local")), qwen);
        QCOMPARE(choosing.pending(role).value(QStringLiteral("job")).toString(), QStringLiteral("pull"));
        pulled();
        QCOMPARE(choosing.order(rows), (QStringList{openai, QStringLiteral("local")}));
        QCOMPARE(choosing.model(rows, QStringLiteral("local")), tag);
        QVERIFY2(choosing.toast().endsWith(QStringLiteral(" is This computer's model.")), qPrintable(choosing.toast()));
    }

    // A Local Model too large for this computer offers no way to use it,
    // not even as This computer's model while This computer is a backup.
    void aTooLargeModelOffersNoWayToUseIt()
    {
        Choosing choosing;
        QVERIFY(choosing.choice);
        choosing.settings.set(QStringLiteral("speechServices"),
                              test::serviceOrder({QStringLiteral("claude"), QStringLiteral("local")}));
        const QString id = QStringLiteral("moonshine-medium");
        QQmlComponent component(&choosing.engine, QUrl(QStringLiteral("qrc:/qt/qml/Speecher/App/pages/models/ModelRow.qml")));
        const std::unique_ptr<QObject> row(component.createWithInitialProperties(
            {{QStringLiteral("role"), QStringLiteral("speech")},
             {QStringLiteral("entry"), QVariantMap{{QStringLiteral("key"), QStringLiteral("model:speech/local/") + id},
                                                   {QStringLiteral("service"), QStringLiteral("local")},
                                                   {QStringLiteral("model"), id},
                                                   {QStringLiteral("name"), id},
                                                   {QStringLiteral("note"), QString()},
                                                   {QStringLiteral("languages"), QVariantList()},
                                                   {QStringLiteral("sizeBytes"), 0},
                                                   {QStringLiteral("local"), QVariantMap{{QStringLiteral("fit"), QStringLiteral("tooLarge")}}}}}}));
        QVERIFY2(row, qPrintable(component.errorString()));
        QCOMPARE(row->property("action").toString(), QStringLiteral("tooLarge"));
        QCOMPARE(row->property("menuItems").value<QJSValue>().toVariant().toList(), QVariantList());
    }

    // The pages and setup steps that read Models load over the C++ one
    // without a warning, so every property they read exists. On a page that
    // chooses a provider, choosing its fallback is one save, which takes it
    // out of the fallbacks.
    void thePagesLoadOverIt_data()
    {
        QTest::addColumn<QString>("page");
        QTest::addColumn<QString>("order");
        QTest::addColumn<QString>("orderRow");
        QTest::newRow("pages/ModelsPage") << QStringLiteral("pages/ModelsPage") << QStringLiteral("speechModelOrder")
                                          << QStringLiteral("speechServices");
        for (const char *page : {"pages/WritingPage", "setup/TranscriptionStep", "setup/RefinementStep"}) {
            QTest::newRow(page) << QString::fromLatin1(page) << QString() << QString();
        }
    }

    void thePagesLoadOverIt()
    {
        QFETCH(QString, page);
        QFETCH(QString, order);
        QFETCH(QString, orderRow);
        ApplicationController controller(true);
        // The pages read Library, which works through this controller.
        const QuickLibrary::ControllerScope library(&controller);
        QuickSettings settings(&controller);
        QuickModels models(&controller, &settings);
        // Setup and the pages read System and Audio, as the host always has
        // them.
        test::SystemSingletons system(&controller);
        QuickAudio audio(&controller, nullptr, [] { return QList<AudioInputDeviceInfo>{}; });
        // Writing reads Apps for the apps each profile is used in.
        QuickApps apps(&controller);
        // Their key rows read Accounts, which the host always makes. Its
        // keyring reads fail at once, so none is left waiting on this thread
        // when it goes.
        qputenv("SPEECHER_TEST_KEYRING_READ_TIMEOUT", "1");
        const auto restore = qScopeGuard([] { qunsetenv("SPEECHER_TEST_KEYRING_READ_TIMEOUT"); });
        QuickAccounts accounts(&controller);
        // Every service a row shows its own choices for.
        settings.set(QStringLiteral("speechServices"),
                     test::serviceOrder({QStringLiteral("claude"), QStringLiteral("endpoint"), QStringLiteral("codex")}));
        settings.set(QStringLiteral("refinementServices"),
                     test::serviceOrder({QStringLiteral("openai"), QStringLiteral("local"), QStringLiteral("anthropic")}));
        LocalSetupTestAccess::setHardware(*controller.localSetup(), laptop());
        QuickNavigation navigation(nullptr);
        QQmlEngine engine;
        QQmlComponent component(&engine, QUrl(QStringLiteral("qrc:/qt/qml/Speecher/App/%1.qml").arg(page)));
        const std::unique_ptr<QObject> loaded(component.beginCreate(engine.rootContext()));
        QVERIFY2(loaded, qPrintable(component.errorString()));
        // A setup step reads the choices the assistant hands it, which
        // draft what the step changes; a page saves as it changes.
        std::unique_ptr<QObject> choices;
        if (page.startsWith(QLatin1String("setup/"))) {
            QQmlComponent choicesComponent(&engine, QUrl(QStringLiteral("qrc:/qt/qml/Speecher/App/setup/SetupChoices.qml")));
            choices.reset(choicesComponent.create());
            QVERIFY2(choices, qPrintable(choicesComponent.errorString()));
            loaded->setProperty("choices", QVariant::fromValue(choices.get()));
        }
        component.completeCreate();
        if (order.isEmpty()) {
            return;
        }

        // Moving the last service first saves the whole order once, each
        // service keeping its choice.
        QObject *list = loaded->findChild<QObject *>(order);
        QVERIFY(list);
        const QStringList before = test::servicesOf(settings.values().value(orderRow));
        const QStringList moved = QStringList{before.last()} + before.mid(0, before.size() - 1);
        QSignalSpy saved(controller.settings(), &SettingsStore::snapshotApplied);
        QVERIFY(QMetaObject::invokeMethod(list, "edited", Q_ARG(QVariant, QVariant(moved))));
        QCOMPARE(saved.count(), 1);
        QCOMPARE(test::servicesOf(settings.values().value(orderRow)), moved);
    }

private:
    QTemporaryDir m_home;
};

int runQuickModelsTests(int argc, char **argv)
{
    QuickModelsTests suite;
    return runTestSuite(&suite, argc, argv);
}

#include "test_quick_models.moc"
