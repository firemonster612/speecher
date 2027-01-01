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
#include "providers/ChatGptAccount.h"
#include "providers/LocalModelStore.h"

#include <QDesktopServices>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QImage>
#include <QQmlComponent>
#include <QQmlEngine>
#include <QQmlProperty>
#include <QQuickItem>
#include <QQuickWindow>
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
    readonly property bool cleansInSpeech: ModelText.cleansInSpeech
    readonly property string cleanupSummary: ModelText.cleanupSummary
    property var toast: null
    readonly property string toastText: toast ? toast.text : ""
    readonly property Connections posts: Connections {
        target: Toaster
        function onPosted(posted) { harness.toast = posted }
    }
    // A toast's buttons, as Toast shows them: actions, or the one actionText names.
    function press(text) {
        const buttons = toast.actions.length ? toast.actions : [{ text: toast.actionText, action: toast.action }]
        buttons.find(a => a.text === text).action()
    }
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
        QCOMPARE(codex.value(QStringLiteral("label")).toString(), QStringLiteral("GPT Live Transcribe"));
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

    // A cloud service's life: listed but not added, added once a key is
    // saved, checked against its address, its listed models replacing its
    // own, and gone again once removed.
    void aCloudServiceIsAddedCheckedAndRemoved()
    {
        test::FakeServer server;
        server.route("GET /openai/v1/models",
                     test::httpResponse("200 OK", "application/json",
                                  "{\"data\":[{\"id\":\"whisper-large-v3\"},{\"id\":\"llama-4\"}]}"));
        ApplicationController controller(true);
        QuickSettings settings(&controller);
        QuickModels models(&controller, &settings);
        QuickAccounts accounts(&controller);
        const QString groq = QStringLiteral("groq");
        const auto cloud = [&models, &groq] { return entry(models.cloudServices(), groq); };

        QCOMPARE(models.cloudServices().size(), 15);
        QCOMPARE(cloud().value(QStringLiteral("label")).toString(), QStringLiteral("Groq"));
        QVERIFY(!cloud().value(QStringLiteral("added")).toBool());
        QVERIFY(!cloud().value(QStringLiteral("keySaved")).toBool());
        QCOMPARE(cloud().value(QStringLiteral("state")).toString(), QStringLiteral("noKey"));
        QCOMPARE(cloud().value(QStringLiteral("problem")).toString(), QStringLiteral("Add your Groq API key."));
        QCOMPARE(cloud().value(QStringLiteral("model")).toString(), QStringLiteral("whisper-large-v3-turbo"));
        QCOMPARE(cloud().value(QStringLiteral("models")).toList().size(), 2);
        QCOMPARE(cloud().value(QStringLiteral("keyUrl")).toString(), QStringLiteral("https://console.groq.com/keys"));
        QVERIFY(!cloud().value(QStringLiteral("needsAddress")).toBool());
        QVERIFY(cloud().value(QStringLiteral("takesVocabulary")).toBool());
        QVERIFY(!cloud().value(QStringLiteral("check")).toMap().value(QStringLiteral("checked")).toBool());
        QVERIFY(entry(models.cloudServices(), QStringLiteral("azure-openai")).value(QStringLiteral("needsAddress")).toBool());
        // Only a service with no key check of its own is sent silence.
        QVERIFY(!cloud().value(QStringLiteral("checkSendsAudio")).toBool());
        QVERIFY(entry(models.cloudServices(), QStringLiteral("assemblyai")).value(QStringLiteral("checkSendsAudio")).toBool());
        QVERIFY(entry(models.speechServices(), groq).isEmpty());

        // Test runs without a private keyring keep keys in the settings file.
        if (qEnvironmentVariableIntValue("SPEECHER_TEST_PRIVATE_KEYRING") != 1) {
            QTest::ignoreMessage(QtWarningMsg,
                                 "keyring unavailable, keeping cloud-speech-keys in the settings file: Keyring write denied");
        }
        accounts.saveCloudKey(groq, QStringLiteral("gsk_1"));
        QTRY_VERIFY(cloud().value(QStringLiteral("keySaved")).toBool());
        QVERIFY(cloud().value(QStringLiteral("added")).toBool());
        QCOMPARE(cloud().value(QStringLiteral("state")).toString(), QStringLiteral("ready"));
        QCOMPARE(entry(models.speechServices(), groq).value(QStringLiteral("label")).toString(), QStringLiteral("Groq"));

        // Plain http to a public host would send the key unencrypted.
        QVERIFY(!settings.setCloudAddress(groq, QStringLiteral("http://api.groq.com")).isEmpty());
        QCOMPARE(cloud().value(QStringLiteral("address")).toString(), QString());
        QCOMPARE(settings.setCloudAddress(groq, server.origin() + QStringLiteral("/openai/v1/")), QString());
        QCOMPARE(cloud().value(QStringLiteral("address")).toString(), server.origin());
        models.testCloudService(groq);
        QTRY_VERIFY_WITH_TIMEOUT(cloud().value(QStringLiteral("check")).toMap().value(QStringLiteral("ok")).toBool(), 5000);
        const QVariantList listed = cloud().value(QStringLiteral("models")).toList();
        QCOMPARE(listed.size(), 1);
        QCOMPARE(listed.first().toMap().value(QStringLiteral("id")).toString(), QStringLiteral("whisper-large-v3"));
        QVERIFY(server.requests.first().toLower().contains("authorization: bearer gsk_1\r\n"));

        settings.set(QStringLiteral("speechServices"), QVariantList{QVariantMap{{QStringLiteral("service"), groq}},
                                                                    QVariantMap{{QStringLiteral("service"), QStringLiteral("claude")}}});
        models.removeCloudService(groq);
        QTRY_VERIFY(!cloud().value(QStringLiteral("added")).toBool());
        QVERIFY(!cloud().value(QStringLiteral("keySaved")).toBool());
        QCOMPARE(cloud().value(QStringLiteral("address")).toString(), QString());
        QCOMPARE(test::servicesOf(settings.values().value(QStringLiteral("speechServices"))), QStringList{"claude"});
        QVERIFY(entry(models.speechServices(), groq).isEmpty());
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

    void browser(const QUrl &url) { QCOMPARE(url, QUrl("https://auth.openai.com/test")); }

    void signInAndUseWaitsForBrowserSuccess()
    {
        const auto previous = qgetenv("SPEECHER_TEST_CODEX_EXECUTABLE");
        qputenv("SPEECHER_TEST_CODEX_EXECUTABLE", SPEECHER_TEST_PLAN_HELPER);
        QDesktopServices::setUrlHandler("https", this, "browser");
        const auto restore = qScopeGuard([&] {
            QDesktopServices::unsetUrlHandler("https");
            previous.isNull() ? qunsetenv("SPEECHER_TEST_CODEX_EXECUTABLE") : qputenv("SPEECHER_TEST_CODEX_EXECUTABLE", previous);
            ChatGptAccount::deleteLocalData(nullptr);
        });
        Choosing choosing;
        QVERIFY(choosing.choice);
        const QString role = QStringLiteral("speech");
        const QString rows = QStringLiteral("speechServices");
        const QString astra = QStringLiteral("chatgpt-astra");
        const QString claude = QStringLiteral("claude");
        choosing.settings.set(rows, test::serviceOrder({claude}));
        choosing.call("signInAndUse", role, astra, QString());
        QCOMPARE(choosing.pending(role).value("service").toString(), astra);
        choosing.accounts.cancelChatGpt();
        QVERIFY(choosing.pending(role).isEmpty());
        QCOMPARE(choosing.order(rows), QStringList{claude});

        choosing.call("signInAndUse", role, astra, QString());
        QCOMPARE(choosing.order(rows), QStringList{claude});
        QTRY_COMPARE(choosing.order(rows), QStringList{astra});
        QVERIFY(choosing.pending(role).isEmpty());
        choosing.accounts.signOutChatGpt();
        QTRY_VERIFY(!ChatGptAccount::instance()->busy());
        QVERIFY(!ChatGptAccount::instance()->signedIn());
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

    // Gemini's transcription has a model of its own, so choosing it leaves
    // cleanup alone.
    void geminiSpeechLeavesCleanupAlone()
    {
        Choosing choosing;
        QVERIFY(choosing.choice);
        const QString speech = QStringLiteral("speechServices");
        const QString cleanup = QStringLiteral("refinementServices");
        const QString gemini = QStringLiteral("gemini-ai");
        const QString neon = QStringLiteral("gemini-4-neon");
        choosing.settings.set(speech, test::serviceOrder({"claude"}));
        choosing.settings.set(cleanup, test::serviceOrder({"openai"}));
        choosing.call("use", QStringLiteral("speech"), gemini, QString());
        QCOMPARE(choosing.order(speech), QStringList{gemini});
        QCOMPARE(choosing.model(speech, gemini), QString());
        QCOMPARE(choosing.order(cleanup), QStringList{"openai"});

        choosing.call("use", QStringLiteral("refinement"), gemini, neon);
        QCOMPARE(choosing.model(cleanup, gemini), neon);
        QVERIFY(!choosing.harness->property("cleansInSpeech").toBool());
        choosing.press(QStringLiteral("Undo"));
        QCOMPARE(choosing.order(cleanup), QStringList{"openai"});
        QCOMPARE(geminiModel(choosing.controller.settings()->dictationSnapshot().refinement.services),
                 QStringLiteral("gemini-helium"));
    }

    void aGeminiModelForSpeechPairsCleanupAndUndoRestoresBothJobs()
    {
        Choosing choosing;
        QVERIFY(choosing.choice);
        const QString speech = QStringLiteral("speechServices");
        const QString cleanup = QStringLiteral("refinementServices");
        const QString gemini = QStringLiteral("gemini-ai");
        const QString helium = QStringLiteral("gemini-helium");
        choosing.settings.set(QStringLiteral("refinementEnabled"), true);
        choosing.settings.set(speech, test::serviceOrder({gemini}));
        choosing.settings.set(cleanup, test::serviceOrder({"openai"}));
        choosing.controller.providerAvailability()->noteSignIn(gemini, true);

        choosing.call("use", QStringLiteral("speech"), gemini, helium);
        QCOMPARE(choosing.model(speech, gemini), helium);
        QCOMPARE(choosing.order(cleanup), (QStringList{gemini, "openai"}));
        QCOMPARE(choosing.model(cleanup, gemini), helium);
        QCOMPARE(choosing.toast(), QStringLiteral("Gemini Helium is in use for speech and cleanup."));
        QVERIFY(choosing.harness->property("cleansInSpeech").toBool());
        QCOMPARE(choosing.harness->property("cleanupSummary").toString(),
                 QStringLiteral("Gemini Helium transcribes and cleans up in one request."));
        choosing.call("use", QStringLiteral("refinement"), gemini, QStringLiteral("gemini-4-neon"));
        QVERIFY(!choosing.harness->property("cleansInSpeech").toBool());
        choosing.press(QStringLiteral("Undo"));
        choosing.call("use", QStringLiteral("speech"), gemini, QString());
        QCOMPARE(choosing.toast(), QStringLiteral("Gemini transcription is in use."));
        QVERIFY(!choosing.harness->property("cleansInSpeech").toBool());
    }

    void astraSpeechPairsBothOrdersAndUndoRestoresThem()
    {
        Choosing choosing;
        QVERIFY(choosing.choice);
        const QString speech = QStringLiteral("speechServices");
        const QString cleanup = QStringLiteral("refinementServices");
        const QString plan = QStringLiteral("chatgpt-astra");
        const QString api = QStringLiteral("openai-api");
        const QString claude = QStringLiteral("claude");
        const QString codex = QStringLiteral("codex");
        const QString local = QStringLiteral("local");
        const QString endpoint = QStringLiteral("endpoint");
        const QString openai = QStringLiteral("openai");
        const QString astra = QStringLiteral("gpt-6.3-astra");
        const QString luna = QStringLiteral("gpt-6-luna");
        choosing.settings.set(QStringLiteral("refinementEnabled"), true);
        choosing.settings.set(speech, test::serviceOrder({claude, plan, codex}));
        choosing.settings.set(cleanup, test::serviceOrder({local, openai, endpoint}));
        choosing.call("setField", QStringLiteral("refinement"), openai, QStringLiteral("effort"), QStringLiteral("high"));
        choosing.controller.providerAvailability()->noteSignIn(plan, true);
        const auto onePass = [&] { return choosing.harness->property("cleansInSpeech").toBool(); };
        const auto speechBefore = choosing.settings.values().value(speech);
        const auto cleanupBefore = choosing.settings.values().value(cleanup);

        choosing.call("use", QStringLiteral("speech"), plan, QString());
        QCOMPARE(choosing.order(speech), (QStringList{plan, codex}));
        QCOMPARE(choosing.order(cleanup), (QStringList{openai, local, endpoint}));
        QCOMPARE(choosing.model(cleanup, openai), astra);
        QCOMPARE(choosing.controller.settings()->snapshot().refinement.services.choice(openai).effort, QStringLiteral("high"));
        QVERIFY(onePass());
        QCOMPARE(choosing.toast(), QStringLiteral("GPT-6.3 Astra is in use for speech and cleanup. Deepgram Nova 3 left the order."));
        choosing.press(QStringLiteral("Undo"));
        QCOMPARE(choosing.settings.values().value(speech), speechBefore);
        QCOMPARE(choosing.settings.values().value(cleanup), cleanupBefore);

        choosing.call("reorder", QStringLiteral("speech"), QStringList{plan, claude, codex});
        QVERIFY(onePass());
        choosing.call("use", QStringLiteral("refinement"), openai, luna);
        QVERIFY(!onePass());
        choosing.call("reorder", QStringLiteral("speech"), QStringList{plan, codex, claude});
        QCOMPARE(choosing.model(cleanup, openai), luna);
        choosing.call("use", QStringLiteral("speech"), claude, QString());
        choosing.press(QStringLiteral("Undo"));
        QCOMPARE(choosing.order(speech), (QStringList{plan, codex, claude}));
        QCOMPARE(choosing.model(cleanup, openai), luna);

        choosing.call("use", QStringLiteral("refinement"), openai, astra);
        choosing.call("setField", QStringLiteral("speech"), plan, QStringLiteral("speed"), QStringLiteral("fast"));
        choosing.press(QStringLiteral("Undo"));
        QCOMPARE(choosing.model(cleanup, openai), luna);
        QCOMPARE(choosing.controller.settings()->snapshot().speech.services.choice(plan).speed, QStringLiteral("fast"));

        choosing.settings.set(speech, test::serviceOrder({api}));
        choosing.settings.set(cleanup, test::serviceOrder({endpoint}));
        choosing.settings.set(QStringLiteral("refinementEnabled"), false);
        choosing.call("setField", QStringLiteral("speech"), api, QStringLiteral("model"), astra);
        QCOMPARE(choosing.order(cleanup), (QStringList{openai, endpoint}));
        QCOMPARE(choosing.model(cleanup, openai), astra);
        choosing.press(QStringLiteral("Undo"));
        QCOMPARE(choosing.model(speech, api), QString());
        QCOMPARE(choosing.order(cleanup), QStringList{endpoint});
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
        QCOMPARE(choosing.toast(), QStringLiteral("qwen3:8b can't run: no server URL is set."));
        choosing.press(QStringLiteral("Undo"));
        QCOMPARE(choosing.order(rows), (QStringList{openai, endpoint}));
        QCOMPARE(choosing.model(rows, openai), otherGpt);

        // Removing the first says what is first now.
        choosing.call("reorder", role, QStringList{endpoint});
        QCOMPARE(choosing.order(rows), QStringList{endpoint});
        QVERIFY2(choosing.toast().startsWith(QStringLiteral("qwen3:8b can't run: ")) && choosing.toast().endsWith(QStringLiteral(" left the order.")),
                 qPrintable(choosing.toast()));
    }

    // Moving an entry that can't run first in Edit order says, once, what
    // stops it and which entry takes over, as the Order row does; one that
    // can run says it is in use.
    void aNewFirstThatCantRunSaysWhatTakesOver()
    {
        Choosing choosing;
        QVERIFY(choosing.choice);
        const QString role = QStringLiteral("speech");
        choosing.settings.set(QStringLiteral("speechServices"), test::serviceOrder({QStringLiteral("claude"), QStringLiteral("codex")}));
        choosing.controller.providerAvailability()->noteSignIn(QStringLiteral("codex"), false);
        choosing.controller.providerAvailability()->noteSignIn(QStringLiteral("claude"), true);

        choosing.call("reorder", role, QStringList{QStringLiteral("codex"), QStringLiteral("claude")});
        QCOMPARE(choosing.toast(), QStringLiteral("GPT Live Transcribe: not signed in to ChatGPT. Deepgram Nova 3 takes over."));
        choosing.call("reorder", role, QStringList{QStringLiteral("claude"), QStringLiteral("codex")});
        QCOMPARE(choosing.toast(), QStringLiteral("Deepgram Nova 3 is in use."));
    }

    // A cloud service's models are chosen as any service's, with two of
    // them in one order: each entry keeps its own model through Use, Add as
    // backup, Use as the service's model, Keep as backup and Remove from
    // backups. A model another service also offers is named with its
    // service.
    void eachChoiceOfACloudModelWritesItsOrder()
    {
        Choosing choosing;
        QVERIFY(choosing.choice);
        const QString groq = QStringLiteral("groq");
        const QString deepgram = QStringLiteral("deepgram");
        const QString rows = QStringLiteral("speechServices");
        const QString speech = QStringLiteral("speech");
        choosing.settings.set(rows, test::serviceOrder({QStringLiteral("claude")}));

        choosing.call("use", speech, groq, QStringLiteral("whisper-large-v3"));
        QCOMPARE(choosing.order(rows), QStringList{groq});
        QCOMPARE(choosing.model(rows, groq), QStringLiteral("whisper-large-v3"));
        QCOMPARE(choosing.toast(), QStringLiteral("Whisper Large v3 on Groq is in use. Deepgram Nova 3 left the order."));
        choosing.call("addBackup", speech, deepgram, QStringLiteral("nova-3-medical"));
        QCOMPARE(choosing.order(rows), (QStringList{groq, deepgram}));
        QCOMPARE(choosing.model(rows, deepgram), QStringLiteral("nova-3-medical"));
        QCOMPARE(choosing.toast(), QStringLiteral("Nova-3 Medical is a backup."));
        choosing.call("setModel", speech, deepgram, QStringLiteral("nova-3"));
        QCOMPARE(choosing.order(rows), (QStringList{groq, deepgram}));
        QCOMPARE(choosing.model(rows, deepgram), QStringLiteral("nova-3"));
        QCOMPARE(choosing.model(rows, groq), QStringLiteral("whisper-large-v3"));
        QCOMPARE(choosing.toast(), QStringLiteral("Nova-3 is Deepgram's model."));

        choosing.call("use", speech, deepgram, QStringLiteral("nova-3"));
        QCOMPARE(choosing.order(rows), QStringList{deepgram});
        QCOMPARE(choosing.toast(), QStringLiteral("Nova-3 is in use. Whisper Large v3 on Groq left the order."));
        choosing.press(QStringLiteral("Keep as backup"));
        QCOMPARE(choosing.order(rows), (QStringList{deepgram, groq}));
        QCOMPARE(choosing.model(rows, groq), QStringLiteral("whisper-large-v3"));
        choosing.call("removeBackup", speech, groq);
        QCOMPARE(choosing.order(rows), QStringList{deepgram});
        QCOMPARE(choosing.toast(), QStringLiteral("Whisper Large v3 on Groq left the backups."));
        choosing.press(QStringLiteral("Undo"));
        QCOMPARE(choosing.order(rows), (QStringList{deepgram, groq}));
        QCOMPARE(choosing.model(rows, deepgram), QStringLiteral("nova-3"));

        // Two services running models of one name are told apart.
        choosing.call("use", speech, groq, QStringLiteral("whisper-large-v3-turbo"));
        QCOMPARE(choosing.toast(), QStringLiteral("Whisper Large v3 Turbo on Groq is in use. Nova-3 left the order."));
        choosing.call("addBackup", speech, QStringLiteral("deepinfra"), QStringLiteral("openai/whisper-large-v3-turbo"));
        QCOMPARE(choosing.toast(), QStringLiteral("Whisper Large v3 Turbo on DeepInfra is a backup."));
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

    // Claude's token route cleans up at the speed chosen, so the row offers it.
    void claudesRowOffersItsSpeed()
    {
        Choosing choosing;
        QQmlComponent component(&choosing.engine);
        component.setData(R"(
import QtQuick
import Speecher.App
ServiceChoiceRow {
    width: 600
    role: "refinement"
    modelData: "anthropic"
    place: 0
}
)",
                          QUrl());
        const std::unique_ptr<QObject> row(component.create());
        QVERIFY2(row, qPrintable(component.errorString()));
        QVERIFY(row->property("choosesSpeed").toBool());
        const QObject *speed = row->findChild<QObject *>(QStringLiteral("serviceSpeed_anthropic"));
        QVERIFY(speed);
        QStringList offered;
        for (const QVariant &option : speed->property("options").toList()) {
            offered.append(option.toMap().value(QStringLiteral("label")).toString());
        }
        QCOMPARE(offered, (QStringList{QStringLiteral("Standard"), QStringLiteral("Fast")}));
        QCOMPARE(speed->property("currentId").toString(), QStringLiteral("standard"));
    }

    // Each cloud service the host lists shows its company's mark, so a
    // service added there without one fails here until it has one.
    void everyCloudServiceHasItsCompanysMark()
    {
        ApplicationController controller(true);
        test::SystemSingletons system(&controller);
        QuickModels models(&controller, &system.settings);
        QQmlEngine engine;
        QQmlComponent component(&engine);
        component.setData(R"(
import QtQuick
import Speecher.App
import Speecher.Backend
import "qrc:/qt/qml/Speecher/Controls/brands.js" as Brands
QtObject {
    readonly property var ids: Models.cloudServices.map(s => s.id)
    readonly property var unmarked: ids.filter(id => !Brands.paths[ModelText.cloudIcon(id)])
}
)",
                          QUrl());
        const std::unique_ptr<QObject> marks(component.create());
        QVERIFY2(marks, qPrintable(component.errorString()));
        QVERIFY(!marks->property("ids").toStringList().isEmpty());
        // Services that have no mark yet, and show the cloud glyph.
        const QStringList withoutMark;
        QCOMPARE(marks->property("unmarked").toStringList(), withoutMark);
    }

private:
    QTemporaryDir m_home;
};

SPEECHER_TEST_SUITE(quick_models, QuickModelsTests)

#include "test_quick_models.moc"
