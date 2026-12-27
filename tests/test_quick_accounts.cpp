#include "common/test_secrets.h"
#include "common/test_suites.h"

#include "app/Accounts.h"
#include "app/ApplicationController.h"
#include "app/LocalSetup.h"
#include "app/ProviderAvailability.h"
#include "common/test_auth.h"
#include "common/test_doubles.h"
#include "common/test_http.h"
#include "common/test_local_setup.h"
#include "core/EndpointSettings.h"
#include "core/SecretStore.h"
#include "core/SettingsStore.h"
#include "core/settings/SettingsKeys.h"
#include "frontend/quick/host/QuickAccounts.h"
#include "frontend/quick/host/QuickLibrary.h"
#include "frontend/quick/host/QuickModels.h"
#include "frontend/quick/host/QuickNavigation.h"
#include "frontend/quick/host/QuickSettings.h"
#include "providers/ProviderRegistry.h"

#include <QJsonDocument>
#include <QPointer>
#include <QQmlComponent>
#include <QQmlEngine>
#include <QQuickItem>
#include <QQuickWindow>
#include <QScopeGuard>
#include <QSemaphore>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QTimer>

#ifndef Q_OS_WIN
#include <unistd.h>
#endif

#include <memory>

// The UI's QML modules are linked into the tests by test_quick_settings.cpp,
// which imports their plugins for the whole binary.

using namespace speecher;
using namespace speecher::test;

namespace {

QVariantMap entry(const QVariantList &list, const QString &id)
{
    for (const QVariant &item : list) {
        if (item.toMap().value(QStringLiteral("id")) == id) {
            return item.toMap();
        }
    }
    return {};
}

QVariantMap service(const QuickAccounts &accounts, const QString &id)
{
    return entry(accounts.services(), id);
}

QString serviceState(const QuickAccounts &accounts, const QString &id)
{
    return service(accounts, id).value(QStringLiteral("state")).toString();
}

bool checked(const QuickAccounts &accounts)
{
    for (const QVariant &service : accounts.services()) {
        if (service.toMap().value(QStringLiteral("state")) == QLatin1String("checking")) {
            return false;
        }
    }
    return true;
}

QString accountState(const QuickAccounts &accounts, const QString &fileName)
{
    return entry(accounts.cliproxyAccounts(), fileName).value(QStringLiteral("state")).toString();
}

// The sign-ins the daemon's provider availability has noted.
QHash<QString, bool> notedSignIns(ApplicationController &controller)
{
    LiveFacts facts;
    controller.providerAvailability()->addTo(facts);
    return facts.signedIn;
}

// A secret's SchemaRow in a window, its text field and its Clear button.
struct SecretRowWindow {
    std::unique_ptr<QObject> window;
    QQuickItem *field = nullptr;
    QQuickItem *clear = nullptr;
};

SecretRowWindow showSecretRow(QQmlEngine &engine, const QString &rowId = QStringLiteral("cliproxyApiKey"))
{
    QQmlComponent component(&engine);
    component.setData(R"(
        import QtQuick
        import Speecher.App
        Window {
            id: window
            // Bound rather than an alias: Qt 6.10 doesn't count an initial
            // property set through an alias as setting the required rowId.
            property string rowId
            width: 640; height: 120; visible: true
            SchemaRow { rowId: window.rowId; width: parent.width }
        }
    )", QUrl());
    SecretRowWindow shown{std::unique_ptr<QObject>(component.createWithInitialProperties({{QStringLiteral("rowId"), rowId}}))};
    if (!shown.window) {
        qWarning().noquote() << component.errorString();
        return shown;
    }
    for (QQuickItem *item : shown.window->findChildren<QQuickItem *>()) {
        const QByteArray type = item->metaObject()->className();
        if (type.startsWith("TextField_")) {
            shown.field = item;
        } else if (type.startsWith("IconButton_") && item->property("iconName") == QLatin1String("x")) {
            shown.clear = item;
        }
    }
    return shown;
}

// Signs OpenAI in with a CLI Proxy API Codex account whose token has run out
// but whose refresh token renews it. Returns the account's file name.
QString useExpiredCodexAccount(const QString &directory)
{
    const QString fileName = QStringLiteral("codex-a@example.com.json");
    if (!writeCliProxyAccount(directory, fileName, QStringLiteral("codex"), QStringLiteral("token"),
                              QDateTime::currentDateTimeUtc().addSecs(-60))) {
        return {};
    }
    const bool saved = SettingsStore().edit([&](AppSettings &draft) {
        draft.accounts.cliproxyOauthDirConfigured = directory;
        draft.accounts.openAiAuthMode = OpenAiAuthMode::Cliproxy;
        draft.accounts.chatGptSignIn = ChatGptSignIn::Cliproxy;
        draft.accounts.openAiCliproxyAccount = fileName;
        return true;
    });
    return saved ? fileName : QString();
}

const char *const proxyKeyFallbackWarning =
    "keyring unavailable, keeping cliproxy-api-key in the settings file: Keyring write denied";

} // namespace

// The UI's Accounts singleton: each sign-in as core finds it on a worker, CLI
// Proxy API's account files from disk, and secrets saved through the daemon's
// SecretStore without ever reaching QML.
class QuickAccountsTests : public QObject {
    Q_OBJECT

private slots:
    void init()
    {
        SettingsStore settings;
        settings.raw().clear();
        // Nothing here reads this user's Claude Code or Codex sign-ins.
        settings.raw().setValue(SettingsKeys::ClaudeCredentialsPath, m_home.filePath(QStringLiteral("claude.json")));
        qputenv("SPEECHER_TEST_CODEX_AUTH_PATH", QFile::encodeName(m_home.filePath(QStringLiteral("codex.json"))));
        // The ChatGPT sign-in's check runs the test helper, never this
        // computer's Codex CLI.
        qputenv("SPEECHER_TEST_CODEX_EXECUTABLE", SPEECHER_TEST_PLAN_HELPER);
        // It renews an expired account too, which fails at once here rather
        // than ask OpenAI.
        qputenv("SPEECHER_CLIPROXY_CODEX_TOKEN_URL", "none:");
        // No keyring reaches these tests (SecretStore): a write fails as a
        // missing one would, the settings file holds what may fall back
        // there, and reads fail at once, so none is left waiting on this
        // thread when an Accounts goes.
        m_openAiKey = qgetenv("OPENAI_API_KEY");
        qunsetenv("OPENAI_API_KEY");
    }

    void cleanup()
    {
        qunsetenv("SPEECHER_TEST_CODEX_AUTH_PATH");
        qunsetenv("SPEECHER_TEST_CODEX_EXECUTABLE");
        qunsetenv("SPEECHER_CLIPROXY_CODEX_TOKEN_URL");
        if (!m_openAiKey.isEmpty()) {
            qputenv("OPENAI_API_KEY", m_openAiKey);
        }
    }

#ifdef Q_OS_UNIX
    void geminiChecksTheCliIndependentlyOfTheProxyKey()
    {
        const QString id = QStringLiteral("gemini-ai");
        const QString mode = QStringLiteral("geminiAuthMode");
        QTemporaryDir dir;
        const QString cli = dir.filePath(QStringLiteral("agy"));
        const auto status = [&](int code) {
            return !writeFakeClaudeScript(cli, QStringLiteral("test \"$*\" = 'login --status' || exit 3\nexit %1\n").arg(code)).isEmpty();
        };
        QVERIFY(status(2));
        constexpr auto variable = "SPEECHER_TEST_ANTIGRAVITY_EXECUTABLE";
        const QByteArray previous = qgetenv(variable);
        const auto restore = qScopeGuard([&] { previous.isNull() ? qunsetenv(variable) : qputenv(variable, previous); });
        qputenv(variable, QFile::encodeName(cli));
        SettingsStore().raw().setValue(SettingsKeys::CliproxyApiKey, QStringLiteral("test-key"));
        ApplicationController controller(true);
        QuickSettings settings(&controller);
        settings.set(QStringLiteral("cliproxyBaseUrl"), QStringLiteral("http://localhost:8317"));
        settings.set(mode, QStringLiteral("cliproxy"));
        QuickModels models(&controller, &settings);
        QuickAccounts accounts(&controller);
        QCOMPARE(QuickAccounts::create(nullptr, nullptr), &accounts);
        QTRY_COMPARE(serviceState(accounts, id), QStringLiteral("signedIn"));

        settings.set(mode, QStringLiteral("antigravity"));
        const auto speech = [&] { return entry(models.speechServices(), id); };
        const auto cleanup = [&] { return entry(models.refinementProviders(), id); };
        QVERIFY(speech().value("signInChecking").toBool());
        QVERIFY(cleanup().value("signInChecking").toBool());
        QTRY_VERIFY(checked(accounts));
        QVERIFY(!notedSignIns(controller).contains(id));
        QVERIFY(!speech().value("signInCheckFailure").toString().isEmpty());
        QCOMPARE(cleanup().value("signInCheckFailure"), speech().value("signInCheckFailure"));
        for (int code : {0, 1, 2}) {
            QVERIFY(status(code));
            accounts.recheck(id);
            QTRY_VERIFY(checked(accounts));
            const auto noted = notedSignIns(controller);
            QCOMPARE(noted.contains(id), code != 2);
            if (code != 2) QCOMPARE(noted.value(id), code == 0);
        }
    }
#endif

    void servicesAndAccountFilesComeFromCore()
    {
        ApplicationController controller(true);
        QTemporaryDir dir;
        const QDateTime valid = QDateTime::currentDateTimeUtc().addSecs(3600);
        QVERIFY(writeCliProxyAccount(dir.path(), QStringLiteral("codex-a@example.com.json"), QStringLiteral("codex"),
                                     QStringLiteral("token"), valid));
        QVERIFY(writeCliProxyAccount(dir.path(), QStringLiteral("codex-b@example.com.json"), QStringLiteral("codex"),
                                     QStringLiteral("token"), valid, true));
        QVERIFY(writeCliProxyAccount(dir.path(), QStringLiteral("claude-a@example.com.json"), QStringLiteral("claude"),
                                     QStringLiteral("token"), QDateTime::currentDateTimeUtc().addSecs(-60)));
        // A file dictation would refuse: it holds no token.
        QFile tokenless(dir.filePath(QStringLiteral("codex-c@example.com.json")));
        QVERIFY(tokenless.open(QIODevice::WriteOnly));
        tokenless.write(R"({"type": "codex"})");
        tokenless.close();
        SettingsStore *store = controller.settings();
        store->edit([&](AppSettings &draft) {
            draft.accounts.cliproxyOauthDirConfigured = dir.path();
            draft.accounts.openAiAuthMode = OpenAiAuthMode::Env;
            draft.accounts.openAiCliproxyAccount = QStringLiteral("codex-gone@example.com.json");
            draft.accounts.anthropicAuthMode = AnthropicAuthMode::Cliproxy;
            draft.accounts.anthropicCliproxyAccount = QStringLiteral("claude-a@example.com.json");
            return true;
        });

        QuickAccounts accounts(&controller);
        // Nothing is read until a page asks.
        QCOMPARE(serviceState(accounts, QStringLiteral("openai")), QStringLiteral("checking"));
        QVERIFY(accounts.cliproxyAccounts().isEmpty());
        QCOMPARE(QuickAccounts::create(nullptr, nullptr), &accounts);
        QTRY_VERIFY(checked(accounts));

        const QVariantMap openAi = service(accounts, QStringLiteral("openai"));
        QCOMPARE(openAi.value(QStringLiteral("state")).toString(), QStringLiteral("missing"));
        QCOMPARE(openAi.value(QStringLiteral("detail")).toString(), QStringLiteral("OPENAI_API_KEY not found"));
        const QVariantMap anthropic = service(accounts, QStringLiteral("anthropic"));
        QCOMPARE(anthropic.value(QStringLiteral("state")).toString(), QStringLiteral("missing"));
        QCOMPARE(anthropic.value(QStringLiteral("directory")).toString(), QString());
        const QVariantMap cliproxy = service(accounts, QStringLiteral("cliproxy"));
        QCOMPARE(cliproxy.value(QStringLiteral("state")).toString(), QStringLiteral("signedIn"));
        QCOMPARE(cliproxy.value(QStringLiteral("found")).toString(), QStringLiteral("signedIn"));
        QCOMPARE(cliproxy.value(QStringLiteral("detail")).toString(), QString());
        QCOMPARE(cliproxy.value(QStringLiteral("directory")).toString(), dir.path());

        // What was found definitely reaches fallbacks and `speecher
        // providers`; an expired sign-in, which dictation may renew, does
        // not. Checking renews nothing, so the speech sign-ins wait for
        // setup, a renewal or a dictation.
        const QHash<QString, bool> noted = notedSignIns(controller);
        QCOMPARE(noted.value(QStringLiteral("openai"), true), false);
        QCOMPARE(noted.value(QStringLiteral("anthropic"), true), false);
        QVERIFY(!noted.contains(QStringLiteral("codex")));
        QVERIFY(!noted.contains(QStringLiteral("claude")));

        const QVariantList files = accounts.cliproxyAccounts();
        QCOMPARE(files.size(), 5);
        QCOMPARE(accountState(accounts, QStringLiteral("codex-c@example.com.json")), QStringLiteral("unusable"));
        const QVariantMap first = entry(files, QStringLiteral("codex-a@example.com.json"));
        QCOMPARE(first.value(QStringLiteral("type")).toString(), QStringLiteral("codex"));
        QCOMPARE(first.value(QStringLiteral("label")).toString(), QStringLiteral("a@example.com"));
        QCOMPARE(first.value(QStringLiteral("state")).toString(), QStringLiteral("signedIn"));
        QCOMPARE(entry(files, QStringLiteral("codex-b@example.com.json")).value(QStringLiteral("state")).toString(),
                 QStringLiteral("disabled"));
        QCOMPARE(entry(files, QStringLiteral("codex-gone@example.com.json")).value(QStringLiteral("state")).toString(),
                 QStringLiteral("missing"));
        QCOMPARE(entry(files, QStringLiteral("claude-a@example.com.json")).value(QStringLiteral("state")).toString(),
                 QStringLiteral("expired"));
    }

    // The daemon checks sign-ins and notes them without any window, so
    // nothing but the asking needs the UI.
    void theDaemonChecksSignInsWithoutTheUi()
    {
        ApplicationController controller(true);
        controller.settings()->edit([](AppSettings &draft) {
            draft.accounts.openAiAuthMode = OpenAiAuthMode::Env;
            return true;
        });
        Accounts *accounts = controller.accounts();
        accounts->start();
        QTRY_VERIFY(accounts->signIn(SignInService::OpenAi));
        QCOMPARE(accounts->signIn(SignInService::OpenAi)->state, SignInState::Missing);
        QCOMPARE(notedSignIns(controller).value(QStringLiteral("openai"), true), false);
    }

    // A service's card on Accounts follows its checks rather than keeping
    // what it showed when it was made.
    void aServiceCardFollowsItsChecks()
    {
        ApplicationController controller(true);
        controller.settings()->edit([](AppSettings &draft) {
            draft.accounts.openAiAuthMode = OpenAiAuthMode::Env;
            return true;
        });
        QuickSettings settings(&controller);
        // The card asks Library which services the profiles use.
        const QuickLibrary::ControllerScope library(&controller);
        QuickModels models(&controller, &settings);
        QuickAccounts accounts(&controller);
        QQmlEngine engine;
        QQmlComponent component(&engine, QUrl(QStringLiteral("qrc:/qt/qml/Speecher/App/pages/services/ServiceCard.qml")));
        const std::unique_ptr<QObject> card(
            component.createWithInitialProperties({{QStringLiteral("serviceId"), QStringLiteral("openai")}}));
        QVERIFY2(card, qPrintable(component.errorString()));
        const auto shown = [&card] { return card->property("service").toMap().value(QStringLiteral("state")); };

        QCOMPARE(shown(), QVariant(QStringLiteral("checking")));
        QTRY_COMPARE(shown(), QVariant(QStringLiteral("missing")));
    }

    // A missing ChatGPT plan sign-in gets the card's own fix; an
    // API key from the environment keeps core's line, which names the key.
    void aServiceCardWordsItsSignInSource()
    {
        ApplicationController controller(true);
        QuickSettings settings(&controller);
        settings.set(QStringLiteral("openAiAuthMode"), QStringLiteral("env"));
        // The card asks Library which services the profiles use.
        const QuickLibrary::ControllerScope library(&controller);
        QuickModels models(&controller, &settings);
        QuickAccounts accounts(&controller);
        QQmlEngine engine;
        QQmlComponent component(&engine, QUrl(QStringLiteral("qrc:/qt/qml/Speecher/App/pages/services/ServiceCard.qml")));
        const std::unique_ptr<QObject> card(
            component.createWithInitialProperties({{QStringLiteral("serviceId"), QStringLiteral("openai")}}));
        QVERIFY2(card, qPrintable(component.errorString()));
        const auto state = [&card] { return card->property("service").toMap().value(QStringLiteral("state")).toString(); };
        const QString chatGptFix = QStringLiteral("Sign in with ChatGPT or choose an API key for text cleanup.");

        QTRY_COMPARE(state(), QStringLiteral("missing"));
        QCOMPARE(card->property("detail").toString(),
                 card->property("service").toMap().value(QStringLiteral("detail")).toString());
        QVERIFY(card->property("detail").toString() != chatGptFix);

        settings.set(QStringLiteral("openAiAuthMode"), QStringLiteral("chatgpt"));
        QTRY_COMPARE(state(), QStringLiteral("missing"));
        QCOMPARE(card->property("detail").toString(), chatGptFix);
    }

    // A service is in use while the settings sign in through it, a writing
    // profile's own service included, and Accounts says when that changes.
    // The card's lookup starts Accounts, which then follows saves.
    void aServiceIsInUseWhileTheSettingsSignInThroughIt()
    {
        ApplicationController controller(true);
        QuickSettings settings(&controller);
        settings.set(QStringLiteral("speechServices"), QVariantList{QVariantMap{{QStringLiteral("service"), QStringLiteral("local")}}});
        settings.set(QStringLiteral("refinementEnabled"), false);
        const QuickLibrary::ControllerScope library(&controller);
        QuickModels models(&controller, &settings);
        QuickAccounts accounts(&controller);
        QQmlEngine engine;
        QQmlComponent component(&engine, QUrl(QStringLiteral("qrc:/qt/qml/Speecher/App/pages/services/ServiceCard.qml")));
        const std::unique_ptr<QObject> card(
            component.createWithInitialProperties({{QStringLiteral("serviceId"), QStringLiteral("anthropic")}}));
        QVERIFY2(card, qPrintable(component.errorString()));
        const auto inUse = [&accounts] {
            return service(accounts, QStringLiteral("anthropic")).value(QStringLiteral("inUse")).toBool();
        };
        QVERIFY(!inUse());

        QSignalSpy changed(&accounts, &QuickAccounts::servicesChanged);
        AppSettings snapshot = controller.settings()->snapshot();
        QVERIFY(!snapshot.refinement.writingProfiles.isEmpty());
        snapshot.refinement.writingProfiles.first().speechFirst = ServiceChoice{QStringLiteral("claude")};
        controller.settings()->applySnapshot(snapshot);
        QVERIFY(changed.count() > 0);
        QVERIFY(inUse());
    }

    // A refinement service's status waits for Accounts' first answer, then
    // says how to sign in.
    void aRefinementStatusWaitsForTheCheck()
    {
        ApplicationController controller(true);
        QuickSettings settings(&controller);
        settings.set(QStringLiteral("openAiAuthMode"), QStringLiteral("env"));
        const QuickLibrary::ControllerScope library(&controller);
        QuickModels models(&controller, &settings);
        QuickAccounts accounts(&controller);
        QQmlEngine engine;
        QQmlComponent component(&engine, QUrl(QStringLiteral("qrc:/qt/qml/Speecher/App/ServiceStatus.qml")));
        const std::unique_ptr<QObject> row(component.createWithInitialProperties(
            {{QStringLiteral("role"), QStringLiteral("refinement")}, {QStringLiteral("serviceId"), QStringLiteral("openai")}}));
        QVERIFY2(row, qPrintable(component.errorString()));

        QVERIFY(!row->property("open").toBool());
        QTRY_VERIFY(row->property("open").toBool());
    }

    // Cleanup on the plan uses the one ChatGPT sign-in, here a CLI Proxy API
    // account whose token has run out, which a check doesn't renew.
    void aRefinementStatusShowsAMissingPlanEvenWithSpeechCredentials()
    {
        QTemporaryDir dir;
        QVERIFY(!useExpiredCodexAccount(dir.path()).isEmpty());
        ApplicationController controller(true);
        QuickSettings settings(&controller);
        const QuickLibrary::ControllerScope library(&controller);
        QuickModels models(&controller, &settings);
        QuickAccounts accounts(&controller);
        QQmlEngine engine;
        QQmlComponent component(&engine, QUrl(QStringLiteral("qrc:/qt/qml/Speecher/App/ServiceStatus.qml")));
        const std::unique_ptr<QObject> row(component.createWithInitialProperties(
            {{QStringLiteral("role"), QStringLiteral("refinement")}, {QStringLiteral("serviceId"), QStringLiteral("openai")}}));
        QVERIFY2(row, qPrintable(component.errorString()));

        QTRY_VERIFY(row->property("open").toBool());
        QCOMPARE(serviceState(accounts, QStringLiteral("openai")), QStringLiteral("missing"));
        accounts.recheck(QStringLiteral("openai"));
        QCOMPARE(serviceState(accounts, QStringLiteral("openai")), QStringLiteral("missing"));
        QVERIFY(row->property("open").toBool());
    }

    // A sign-in setting saved from any page checks the sign-ins again; any
    // other setting leaves them be.
    void aSignInSettingChecksAgain()
    {
        ApplicationController controller(true);
        QTemporaryDir dir;
        QVERIFY(writeCliProxyAccount(dir.path(), QStringLiteral("codex-a@example.com.json"), QStringLiteral("codex"),
                                     QStringLiteral("token"), QDateTime::currentDateTimeUtc().addSecs(3600)));
        controller.settings()->edit([&](AppSettings &draft) {
            draft.accounts.cliproxyOauthDirConfigured = dir.path();
            draft.accounts.openAiAuthMode = OpenAiAuthMode::Env;
            return true;
        });
        QuickSettings settings(&controller);
        QuickAccounts accounts(&controller);
        QuickAccounts::create(nullptr, nullptr);
        QTRY_VERIFY(checked(accounts));
        QCOMPARE(serviceState(accounts, QStringLiteral("openai")), QStringLiteral("missing"));

        QSignalSpy changed(&accounts, &QuickAccounts::servicesChanged);
        settings.set(QStringLiteral("themeControl"), QStringLiteral("dark"));
        QCOMPARE(changed.count(), 0);

        settings.set(QStringLiteral("openAiAuthMode"), QStringLiteral("cliproxy"));
        settings.set(QStringLiteral("openAiCliproxyAccount"), QStringLiteral("codex-a@example.com.json"));
        QCOMPARE(service(accounts, QStringLiteral("openai")).value(QStringLiteral("source")).toString(),
                 QStringLiteral("chatgpt"));
        QTRY_VERIFY(checked(accounts));
        const QVariantMap openAi = service(accounts, QStringLiteral("openai"));
        QCOMPARE(openAi.value(QStringLiteral("state")).toString(), QStringLiteral("missing"));
        QCOMPARE(serviceState(accounts, QStringLiteral("cliproxy")), QStringLiteral("signedIn"));
    }

    void switchingToProxyListsNewStreamingAccounts()
    {
        QTemporaryDir directory;
        ApplicationController controller(true);
        QuickSettings settings(&controller);
        settings.set(QStringLiteral("cliproxyOauthDir"), directory.path());
        QuickAccounts accounts(&controller);
        QuickAccounts::create(nullptr, nullptr);
        QTRY_VERIFY(checked(accounts));
        QVERIFY(accounts.cliproxyAccounts().isEmpty());
        for (const QString &file : {QStringLiteral("codex-a.json"), QStringLiteral("codex-b.json")}) {
            QVERIFY(writeCliProxyAccount(directory.path(), file, QStringLiteral("codex"), QStringLiteral("token"),
                                         QDateTime::currentDateTimeUtc().addSecs(3600)));
        }
        settings.set(QStringLiteral("chatGptSignIn"), QStringLiteral("cliproxy"));
        QTRY_COMPARE(accounts.cliproxyAccounts().size(), 2);
    }

    void changingCodexSpeechCredentialsRefreshesReadiness()
    {
        ApplicationController controller(true);
        const QString codex = QStringLiteral("codex");
        const QString claude = QStringLiteral("claude");
        const QString account = QStringLiteral("codex-a@example.com.json");
        QTemporaryDir proxyHome;
        QVERIFY(writeCliProxyAccount(proxyHome.path(), account, codex, QStringLiteral("token"),
                                     QDateTime::currentDateTimeUtc().addSecs(3600)));
        ProviderAvailability *availability = controller.providerAvailability();
        availability->noteSignIn(codex, true);
        availability->noteSignIn(claude, true);

        SettingsStore *store = controller.settings();
        QVERIFY(store->edit([&](AppSettings &draft) {
            draft.accounts.cliproxyOauthDirConfigured = proxyHome.path();
            draft.accounts.openAiCliproxyAccount = QStringLiteral("codex-missing@example.com.json");
            return true;
        }));

        QCOMPARE(notedSignIns(controller).value(codex), true);
        QVERIFY(!availability->checkingSignIn(codex));

        QSemaphore oldAnswer;
        ProviderRegistry oldRegistry;
        auto releaseOldAnswer = qScopeGuard([&] { oldAnswer.release(); });
        QPointer<SpeechTranscriber> oldProbe;
        oldRegistry.registerSpeechProvider({codex, QStringLiteral("Codex dictation")}, [&](QObject *parent) {
            auto *probe = new FakeSpeechTranscriber(parent);
            probe->backgroundPrepare = true;
            probe->duringBackgroundPrepare = [&oldAnswer] { oldAnswer.acquire(); };
            oldProbe = probe;
            return probe;
        });
        availability->checkSpeechSignIns(oldRegistry, store->dictationSnapshot());
        QVERIFY(availability->checkingSignIn(codex));

        QVERIFY(store->edit([](AppSettings &draft) {
            draft.accounts.chatGptSignIn = ChatGptSignIn::Cliproxy;
            return true;
        }));
        QVERIFY(!notedSignIns(controller).contains(codex));
        QVERIFY(!availability->checkingSignIn(claude));
        QTRY_COMPARE(notedSignIns(controller).value(codex, true), false);
        oldAnswer.release();
        releaseOldAnswer.dismiss();
        QTRY_VERIFY(oldProbe.isNull());
        QCOMPARE(notedSignIns(controller).value(codex, true), false);
        QCOMPARE(notedSignIns(controller).value(claude), true);

        QVERIFY(store->edit([&](AppSettings &draft) {
            draft.accounts.openAiCliproxyAccount = account;
            return true;
        }));
        QTRY_COMPARE(notedSignIns(controller).value(codex), true);

        QVERIFY(store->edit([&](AppSettings &draft) {
            draft.accounts.cliproxyOauthDirConfigured = proxyHome.filePath(QStringLiteral("empty"));
            return true;
        }));
        QVERIFY(!notedSignIns(controller).contains(codex));
        QTRY_COMPARE(notedSignIns(controller).value(codex, true), false);
    }

    void secretsAreSavedButNeverShown()
    {
        ApplicationController controller(true);
        QuickAccounts accounts(&controller);

        QTest::ignoreMessage(QtWarningMsg,
                             "keyring unavailable, keeping cliproxy-api-key in the settings file: Keyring write denied");
        accounts.saveSecret(QStringLiteral("cliproxyApiKey"), QStringLiteral("  proxy-key  "));
        QTRY_COMPARE(accounts.savedSecrets().value(QStringLiteral("cliproxyApiKey")), QVariant(true));
        QCOMPARE(readSecret(SettingsStore().secrets(), SecretStore::Secret::CliproxyApiKey), QStringLiteral("proxy-key"));
        QVERIFY(accounts.secretErrors().isEmpty());

        // The OpenAI key never falls back to the settings file; why it was
        // not saved is the keyring's answer.
        accounts.saveSecret(QStringLiteral("openAiApiKey"), QStringLiteral("sk-test-key"));
        QTRY_COMPARE(accounts.secretErrors().value(QStringLiteral("openAiApiKey")),
                 QVariant(QVariantMap{{QStringLiteral("action"), QStringLiteral("save")},
                                      {QStringLiteral("reason"), QStringLiteral("Keyring write denied")}}));
        QVERIFY(!accounts.savedSecrets().contains(QStringLiteral("openAiApiKey")));
        QCOMPARE(SettingsStore().secrets()->apiKey(), QString());

        const QByteArray visible = QJsonDocument::fromVariant(QVariantList{accounts.services(),
                                                                           accounts.cliproxyAccounts(),
                                                                           accounts.savedSecrets(),
                                                                           accounts.secretErrors()})
                                       .toJson();
        QVERIFY(!visible.contains("proxy-key"));
        QVERIFY(!visible.contains("sk-test-key"));

        accounts.clearSecret(QStringLiteral("cliproxyApiKey"));
        QTRY_COMPARE(accounts.savedSecrets().value(QStringLiteral("cliproxyApiKey")), QVariant(false));
        QCOMPARE(readSecret(SettingsStore().secrets(), SecretStore::Secret::CliproxyApiKey), QString());
    }

    // What the refinement server sends, as the saved settings have it.
    static RefinementEndpoint sentEndpoint()
    {
        const AppSettings settings = SettingsStore().snapshot();
        return resolvedRefinementEndpoint(settings.refinement, settings.accounts);
    }

#ifndef Q_OS_WIN
    // A save refused before the key went in, as when the settings file can't
    // be made private, keeps its reason on the row through a later settings
    // edit, which stores the key's old state again and changes nothing. A
    // key a settings edit replaces is a save that went through, and ends it.
    void aRefusedSaveKeepsItsReasonUntilASaveGoesThrough_data()
    {
        QTest::addColumn<QString>("replacement");
        QTest::addColumn<bool>("kept");
        QTest::newRow("unrelated edit") << QString() << true;
        QTest::newRow("key replaced by an edit") << QStringLiteral("replacement-key") << false;
    }

    void aRefusedSaveKeepsItsReasonUntilASaveGoesThrough()
    {
        QFETCH(QString, replacement);
        QFETCH(bool, kept);
        if (getuid() == 0) {
            QSKIP("Root writes to a read-only folder");
        }
        ApplicationController controller(true);
        QuickAccounts accounts(&controller);
        QuickSettings settings(&controller);
        const QString file = controller.settings()->raw().fileName();
        const QString folder = QFileInfo(file).absolutePath();
        const auto writable = qScopeGuard([folder] {
            QFile::setPermissions(folder, QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner);
        });
        // No file, and a folder it can't be made in.
        QFile::remove(file);
        QVERIFY(QFile::setPermissions(folder, QFile::ReadOwner | QFile::ExeOwner));
        accounts.saveSecret(QStringLiteral("cliproxyApiKey"), QStringLiteral("new-key"));
        QTRY_VERIFY(accounts.secretErrors().contains(QStringLiteral("cliproxyApiKey")));
        QFile::setPermissions(folder, QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner);
        const QVariant refusal = accounts.secretErrors().value(QStringLiteral("cliproxyApiKey"));
        const QString reason = refusal.toMap().value(QStringLiteral("reason")).toString();
        QVERIFY2(reason.contains(QStringLiteral("can't be kept from other users")), qPrintable(reason));

        controller.settings()->edit([&replacement](AppSettings &draft) {
            draft.ui.previewWords = 13;
            if (!replacement.isEmpty()) {
                draft.accounts.cliproxyApiKey = replacement;
            }
            return true;
        });

        QTRY_COMPARE(accounts.secretErrors().value(QStringLiteral("cliproxyApiKey")), kept ? refusal : QVariant());
    }
#endif

    // The CLI Proxy API server, picked for the refinement server, sends the
    // proxy's key, never the key entered for the server it had before.
    void theCliproxyServerSendsTheProxysKey()
    {
        ApplicationController controller(true);
        QuickAccounts accounts(&controller);
        QuickSettings quick(&controller);
        SettingsStore &settings = *controller.settings();
        QTest::ignoreMessage(QtWarningMsg,
                             "keyring unavailable, keeping cliproxy-api-key in the settings file: Keyring write denied");
        settings.edit([](AppSettings &draft) {
            draft.accounts.cliproxyBaseUrl = QStringLiteral("http://proxy-b.example:8317");
            draft.accounts.cliproxyApiKey = QStringLiteral("proxy-key");
            draft.refinement.server = {.baseUrl = QStringLiteral("http://server-a.example/v1")};
            return true;
        });
        QTest::ignoreMessage(QtWarningMsg,
                             "keyring unavailable, keeping refinement-endpoint-key in the settings file: Keyring write denied");
        accounts.saveSecret(QStringLiteral("refinementEndpointApiKey"), QStringLiteral("key-a"));
        QTRY_COMPARE(sentEndpoint().apiKey, QStringLiteral("key-a"));

        quick.act(QStringLiteral("useCliproxyServer"));

        QTRY_COMPARE(sentEndpoint().apiKey, QStringLiteral("proxy-key"));
        QCOMPARE(sentEndpoint().apiBase, QStringLiteral("http://proxy-b.example:8317/v1"));
    }

    // SchemaRow's secret field hands what was typed to Accounts and lets go
    // of it; once saved it says so and offers to clear it.
    void aSecretRowIsWriteOnly()
    {
        ApplicationController controller(true);
        QuickSettings settings(&controller);
        QuickAccounts accounts(&controller);
        QuickNavigation navigation(nullptr);
        QQmlEngine engine;
        const SecretRowWindow row = showSecretRow(engine);
        QVERIFY(row.field);
        const int password = 2; // TextInput.Password
        QCOMPARE(row.field->property("echoMode").toInt(), password);

        QTest::ignoreMessage(QtWarningMsg, proxyKeyFallbackWarning);
        row.field->setProperty("text", QStringLiteral("proxy-key"));
        QVERIFY(QMetaObject::invokeMethod(row.field, "editingFinished"));
        QTRY_COMPARE(row.field->property("text").toString(), QString());
        QCOMPARE(readSecret(SettingsStore().secrets(), SecretStore::Secret::CliproxyApiKey), QStringLiteral("proxy-key"));
        QCOMPARE(row.field->property("placeholderText").toString(), QStringLiteral("Saved"));
        // No property of the field keeps a copy of the saved key.
        const QMetaObject *meta = row.field->metaObject();
        for (int i = 0; i < meta->propertyCount(); ++i) {
            QVERIFY2(!meta->property(i).read(row.field).toString().contains(QStringLiteral("proxy-key")),
                     meta->property(i).name());
        }

        accounts.clearSecret(QStringLiteral("cliproxyApiKey"));
        QTRY_COMPARE(row.field->property("placeholderText").toString(), QStringLiteral("A key the server accepts"));
    }

    // Clearing a key the keyring refused to delete says so, for the OpenAI
    // key and for one Speecher only hides until the deletion goes through.
    void aRefusedDeletionReportsAnError()
    {
        // Before the controller's first read of the settings, which keeps
        // what it finds for each key.
        SettingsStore().raw().setValue(SettingsKeys::SecretsInKeyring, QStringList{QStringLiteral("cliproxy-api-key")});
        ApplicationController controller(true);
        QuickAccounts accounts(&controller);
        const QVariant refused(QVariantMap{{QStringLiteral("action"), QStringLiteral("clear")},
                                           {QStringLiteral("reason"), QStringLiteral("Keyring deletion denied")}});

        accounts.clearSecret(QStringLiteral("openAiApiKey"));
        QTRY_COMPARE(accounts.secretErrors().value(QStringLiteral("openAiApiKey")), refused);

        accounts.clearSecret(QStringLiteral("cliproxyApiKey"));
        QTRY_COMPARE(accounts.secretErrors().value(QStringLiteral("cliproxyApiKey")), refused);
    }

    // Renewing a sign-in shows everything it rewrote: OpenAI's renewed CLI
    // Proxy API account is current in the account list as well. ChatGPT's
    // own check may renew the account it signs in with first, as Codex
    // dictation's check always has, so the expired state can pass unseen.
    void aRenewalRefreshesTheAccountFiles()
    {
        FakeServer server;
        server.route("POST /token", httpResponse("200 OK", "application/json",
                                                 R"({"access_token": "rotated", "expires_in": 3600})"));
        qputenv("SPEECHER_CLIPROXY_CODEX_TOKEN_URL", (server.origin() + QStringLiteral("/token")).toUtf8());
        QTemporaryDir dir;
        const QString fileName = useExpiredCodexAccount(dir.path());
        QVERIFY(!fileName.isEmpty());
        ApplicationController controller(true);
        QuickAccounts accounts(&controller);
        QuickAccounts::create(nullptr, nullptr);
        QTRY_VERIFY(checked(accounts));

        accounts.renew(QStringLiteral("cliproxy"));
        QTRY_VERIFY(checked(accounts));
        QTRY_COMPARE(serviceState(accounts, QStringLiteral("cliproxy")), QStringLiteral("signedIn"));
        QCOMPARE(serviceState(accounts, QStringLiteral("openai")), QStringLiteral("missing"));
        QTRY_COMPARE(accountState(accounts, fileName), QStringLiteral("signedIn"));
        QCOMPARE(notedSignIns(controller).value(QStringLiteral("openai"), true), false);
        // Codex dictates with the account renewed, and is checked again.
        QTRY_COMPARE(notedSignIns(controller).value(QStringLiteral("codex")), true);
    }

private:
    QTemporaryDir m_home;
    QByteArray m_openAiKey;
};

SPEECHER_TEST_SUITE(quick_accounts, QuickAccountsTests)

#include "test_quick_accounts.moc"
