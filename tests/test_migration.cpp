// An installed user's settings, keyring and files, as an older Speecher left
// them, loaded by this one: each is checked as typed values on first launch,
// then again after one unrelated edit in the Quick UI and a restart, which
// saves the whole settings snapshot.
//
// tests/migration/master-0.2.0.conf is the file the released 0.2.0 AppImage
// wrote itself, after one edit in its own Accounts page. The variant rows
// change a few of its keys to other values 0.2.0 could save. native.conf was
// written by hand, to the keys and types the native build before dc62c283
// saves: its migrations, custom Writing Profiles, tones and cleanup levels, a
// local model, and choices it left unset. No native build wrote it, and no
// native-to-Quick update ran through an updater. native-insights.jsonl is
// that build's history format, also by hand.

#include "common/fake_keyring.h"
#include "common/test_secrets.h"
#include "common/vocabulary_entries.h"
#include "common/test_suites.h"

#include "app/ApplicationController.h"
#include "app/GlobalShortcuts.h"
#include "core/ChatGptProfile.h"
#include "core/ProviderChain.h"
#include "core/history/HistoryStore.h"
#include "core/LocalModelCatalog.h"
#include "core/SecretStore.h"
#include "core/SettingsStore.h"
#include "core/settings/RulesMigration.h"
#include "dictation/DictationPlan.h"
#include "dictation/TranscriptPipeline.h"
#include "core/settings/SettingsKeys.h"
#include "frontend/quick/host/QuickSettings.h"
#include "providers/LocalModelStore.h"
#include "providers/OpenAiAuthProvider.h"
#include "providers/TranscriptRefinementPrompt.h"

#include <QDir>
#include <QFile>
#include <QSettings>
#include <QScopeGuard>
#include <QStandardPaths>
#include <QTemporaryDir>

#include <functional>
#include <map>
#include <memory>

using namespace speecher;

namespace {

const QString fixtureDir = QStringLiteral(SPEECHER_SOURCE_DIR "/tests/migration/");
const QString customProfile = QStringLiteral("custom_profile_fixture1");

QString dataFolder()
{
    return QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation);
}

QByteArray readAll(const QString &path)
{
    QFile file(path);
    return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
}

bool writeFile(const QString &path, const QByteArray &bytes)
{
    QDir().mkpath(QFileInfo(path).absolutePath());
    QFile file(path);
    return file.open(QIODevice::WriteOnly) && file.write(bytes) == bytes.size();
}

// Replaces the test store with a fixture file's keys and values, as the
// installed Speecher's own settings file holds them, with changed's keys over
// the file's. A changed key with no value is one the user never saved.
void loadSettingsFile(const QString &name, const QVariantMap &changed = {})
{
    const QSettings fixture(fixtureDir + name, QSettings::IniFormat);
    SettingsStore store;
    store.raw().clear();
    for (const QString &key : fixture.allKeys()) {
        store.raw().setValue(key, fixture.value(key));
    }
    for (auto it = changed.begin(); it != changed.end(); ++it) {
        if (it.value().isValid()) {
            store.raw().setValue(it.key(), it.value());
        } else {
            store.raw().remove(it.key());
        }
    }
    store.raw().sync();
}

// Speecher starting as it does after the update: main's migrations, then the
// controller, which moves keys out of the settings file.
std::unique_ptr<ApplicationController> launch()
{
    migrateSavedSettings();
    return std::make_unique<ApplicationController>(true);
}

// One edit unrelated to anything checked, through the Quick UI, which saves
// the whole snapshot. The color scheme is new in the Quick UI, so no older
// file holds it.
void editColorScheme(ApplicationController &controller)
{
    QuickSettings settings(&controller);
    settings.set(QStringLiteral("colorScheme"), QStringLiteral("fixture-scheme"));
}

// An App as migration made it, without the random part of its id.
AppEntry withoutId(AppEntry app)
{
    if (!app.id.startsWith(QStringLiteral("app:"))) {
        return app;
    }
    app.id.clear();
    return app;
}

const WritingProfileSettings &profile(const AppSettings &settings, const QString &id)
{
    for (const WritingProfileSettings &entry : settings.refinement.writingProfiles) {
        if (entry.profile == id) {
            return entry;
        }
    }
    static const WritingProfileSettings missing{QStringLiteral("missing")};
    return missing;
}

// What a variant row expects, by name, as the running app reads it.
QVariant readField(ApplicationController &controller, const QString &name)
{
    SettingsStore &store = *controller.settings();
    const AppSettings settings = store.snapshot();
    // The steps a delivery to target takes, in order.
    const auto delivery = [&](const Target &target) {
        return deliveryPlan(settings.output.steps, resolveApp(target, settings.apps).pasting).route().join(u' ');
    };
    Target terminal;
    terminal.terminalHost = true;
    Target kate;
    kate.applicationId = QStringLiteral("org.kde.kate");
    Target unruled;
    unruled.applicationId = QStringLiteral("org.fixture.unruled");
    const std::map<QString, std::function<QVariant()>> fields{
        {QStringLiteral("openAiSpeed"), [&] { return settings.refinement.services.choice(QStringLiteral("openai")).speed; }},
        {QStringLiteral("speechProvider"), [&] { return settings.speech.services.main(); }},
        {QStringLiteral("savedSpeechProvider"), [&] { return store.raw().value(SettingsKeys::SpeechProvider); }},
        {QStringLiteral("speechFallbacks"), [&] { return settings.speech.services.order.mid(1).join(QLatin1Char(',')); }},
        // "none" once Clean up my words is off.
        {QStringLiteral("refinementProvider"),
         [&] { return serviceChain(settings.refinement).value(0, kNoRefinementProvider); }},
        {QStringLiteral("savedRefinementProvider"), [&] { return store.raw().value(SettingsKeys::RefinementProvider); }},
        {QStringLiteral("refinementFallbacks"),
         [&] { return settings.refinement.services.order.mid(1).join(QLatin1Char(',')); }},
        {QStringLiteral("deliverySteps"), [&] { return DeliveryPlan{settings.output.steps}.route().join(u' '); }},
        {QStringLiteral("terminalDelivery"), [&] { return delivery(terminal); }},
        {QStringLiteral("kateDelivery"), [&] { return delivery(kate); }},
        {QStringLiteral("unruledDelivery"), [&] { return delivery(unruled); }},
        {QStringLiteral("openAiModel"), [&] { return settings.refinement.services.choice(QStringLiteral("openai")).model; }},
        {QStringLiteral("anthropicModel"), [&] { return settings.refinement.services.choice(QStringLiteral("anthropic")).model; }},
        {QStringLiteral("savedShortcut"), [&] { return store.raw().value(SettingsKeys::GlobalShortcut); }},
        {QStringLiteral("shortcut"), [&] { return controller.shortcuts()->binder()->shortcut().toString(); }},
        {QStringLiteral("theme"), [&] { return settings.ui.theme; }},
        {QStringLiteral("workCleanup"),
         [&] { return cleanupLevelOf(profile(settings, WritingProfile::Work), settings.refinement.cleanupLevel); }},
        {QStringLiteral("workTone"), [&] { return profile(settings, QStringLiteral("work")).tone; }},
        {QStringLiteral("aiCodingCleanup"),
         [&] { return cleanupLevelOf(profile(settings, WritingProfile::AiCoding), settings.refinement.cleanupLevel); }},
        {QStringLiteral("aiCodingTone"), [&] { return profile(settings, QStringLiteral("ai_coding")).tone; }},
    };
    const auto field = fields.find(name);
    return field == fields.end() ? QVariant(QStringLiteral("no field ") + name) : field->second();
}

void checkFields(ApplicationController &controller, const QVariantMap &expected)
{
    for (auto it = expected.begin(); it != expected.end(); ++it) {
        QCOMPARE(readField(controller, it.key()).toString(), it.value().toString());
    }
}

} // namespace

class MigrationTests : public QObject {
    Q_OBJECT

private slots:
    void cleanup()
    {
        SettingsStore store;
        removedSecrets(store.secrets());
        store.raw().clear();
        // Only what these tests wrote: other test processes share the folder.
        for (const QString &file :
             {QStringLiteral("insights.jsonl"), QStringLiteral("insights.jsonl.imported"), QStringLiteral("sentinel.txt"),
              QStringLiteral("history.sqlite3"), QStringLiteral("history.sqlite3-wal"), QStringLiteral("history.sqlite3-shm")}) {
            QFile::remove(dataFolder() + QLatin1Char('/') + file);
        }
        for (const QString &id : {QStringLiteral("moonshine-small"), QStringLiteral("moonshine-medium")}) {
            const QString model = dataFolder() + QStringLiteral("/models/") + findLocalModel(id)->fileName;
            QFile::remove(model);
            QFile::remove(model + QStringLiteral(".part"));
        }
    }

    // A 0.2.0 user's file.
    void masterSettingsSurviveTheUpdate()
    {
        loadSettingsFile(QStringLiteral("master-0.2.0.conf"));

        auto controller = launch();
        checkMasterState(*controller);
        if (QTest::currentTestFailed()) return;
        editColorScheme(*controller);
        controller.reset();
        controller = launch();
        checkMasterState(*controller);
        QCOMPARE(controller->settings()->snapshot().ui.colorScheme, QStringLiteral("fixture-scheme"));
        // The edit saved the whole snapshot; the sign-in's accounts went back
        // as the file had them.
        const QSettings fixture(fixtureDir + QStringLiteral("master-0.2.0.conf"), QSettings::IniFormat);
        for (const char *key : {"openai/cliproxyAccount", "anthropic/cliproxyAccount", "cliproxy/oauthDir",
                                "claude/credentialsPath"}) {
            QVERIFY2(fixture.contains(key), key);
            QCOMPARE(controller->settings()->raw().value(key).toString(), fixture.value(key).toString());
        }
    }

    // Other values a 0.2.0 user can have saved, each over the same file.
    void masterVariantsSurviveTheUpdate_data()
    {
        QTest::addColumn<QVariantMap>("saved");
        QTest::addColumn<QVariantMap>("expected");
        const auto method = [](const char *name) { return QVariantMap{{QStringLiteral("output/method"), name}}; };
        QTest::newRow("fast mode without a speed")
            << QVariantMap{{QStringLiteral("openai/fastMode"), true}}
            << QVariantMap{{QStringLiteral("openAiSpeed"), QStringLiteral("fast")}};
        // Every provider a file names keeps its key. Local, endpoint and the
        // fallbacks came after 0.2.0, in builds that saved the same keys.
        for (const char *provider : {"claude", "codex", "local", "endpoint"}) {
            QTest::addRow("speech provider %s", provider)
                << QVariantMap{{QStringLiteral("stt/provider"), provider}}
                << QVariantMap{{QStringLiteral("speechProvider"), provider},
                               {QStringLiteral("savedSpeechProvider"), provider}};
        }
        for (const char *provider : {"none", "openai", "anthropic", "local", "endpoint"}) {
            QTest::addRow("refinement provider %s", provider)
                << QVariantMap{{QStringLiteral("refinement/provider"), provider}}
                << QVariantMap{{QStringLiteral("refinementProvider"), provider},
                               {QStringLiteral("savedRefinementProvider"), provider}};
        }
        QTest::newRow("fallback providers")
            << QVariantMap{{QStringLiteral("stt/fallbackProviders"), QStringList{"local", "endpoint"}},
                           {QStringLiteral("refinement/fallbackProviders"), QStringList{"endpoint", "local"}}}
            << QVariantMap{{QStringLiteral("speechFallbacks"), QStringLiteral("local,endpoint")},
                           {QStringLiteral("refinementFallbacks"), QStringLiteral("endpoint,local")}};
        // The steps the old method never used are off, and no rule turns them
        // back on. The file restores the clipboard, so Keep is off where
        // something else delivers. Its rules have no global one, which
        // copied only.
        QTest::newRow("direct insertion")
            << method("direct_insert")
            << QVariantMap{{QStringLiteral("deliverySteps"), QStringLiteral("keep")},
                           {QStringLiteral("terminalDelivery"), QStringLiteral("insert")},
                           {QStringLiteral("kateDelivery"), QStringLiteral("insert")},
                           {QStringLiteral("unruledDelivery"), QStringLiteral("keep")}};
        QTest::newRow("direct insertion with the default rules")
            << QVariantMap{{QStringLiteral("output/method"), QStringLiteral("direct_insert")},
                           {QStringLiteral("output/pasteRules"), QVariant()}}
            << QVariantMap{{QStringLiteral("deliverySteps"), QStringLiteral("insert")},
                           {QStringLiteral("terminalDelivery"), QStringLiteral("insert")},
                           {QStringLiteral("unruledDelivery"), QStringLiteral("insert")}};
        QTest::newRow("Qt clipboard")
            << method("qt-clipboard")
            << QVariantMap{{QStringLiteral("deliverySteps"), QStringLiteral("keep")},
                           {QStringLiteral("terminalDelivery"), QStringLiteral("keep")},
                           {QStringLiteral("kateDelivery"), QStringLiteral("keep")},
                           {QStringLiteral("unruledDelivery"), QStringLiteral("keep")}};
        QTest::newRow("automatic")
            << method("automatic")
            << QVariantMap{{QStringLiteral("deliverySteps"), QStringLiteral("keep")},
                           {QStringLiteral("terminalDelivery"), QStringLiteral("insert press")},
                           {QStringLiteral("kateDelivery"), QStringLiteral("insert press")},
                           {QStringLiteral("unruledDelivery"), QStringLiteral("keep")}};
        QTest::newRow("models chosen over the defaults")
            << QVariantMap{{QStringLiteral("openai/model"), QStringLiteral("gpt-6-sol")},
                           {QStringLiteral("anthropic/model"), QStringLiteral("claude-fable-5")}}
            << QVariantMap{{QStringLiteral("openAiModel"), QStringLiteral("gpt-6-sol")},
                           {QStringLiteral("anthropicModel"), QStringLiteral("claude-fable-5")}};
        // On Linux the desktop keeps the combination, not this file; the
        // AppImage update script checks KGlobalAccel's.
        QVariantMap shortcut{{QStringLiteral("savedShortcut"), QStringLiteral("Meta+Alt+K")}};
#ifndef Q_OS_LINUX
        shortcut.insert(QStringLiteral("shortcut"), QStringLiteral("Meta+Alt+K"));
#endif
        QTest::newRow("saved global shortcut")
            << QVariantMap{{SettingsKeys::GlobalShortcut, QStringLiteral("Meta+Alt+K")}} << shortcut;
        QTest::newRow("light theme")
            << QVariantMap{{QStringLiteral("ui/theme"), QStringLiteral("light")}}
            << QVariantMap{{QStringLiteral("theme"), QStringLiteral("light")}};
        QTest::newRow("AI coding tuned apart from work")
            << QVariantMap{{QStringLiteral("refinement/writingProfiles"),
                            QByteArray(R"([{"cleanupStrength":"light_cleanup","profile":"work","tone":"formal"},)"
                                       R"({"cleanupStrength":"balanced","profile":"ai_coding","tone":"casual"}])")}}
            << QVariantMap{{QStringLiteral("workCleanup"), QStringLiteral("light_cleanup")},
                           {QStringLiteral("workTone"), QStringLiteral("formal")},
                           {QStringLiteral("aiCodingCleanup"), QStringLiteral("balanced")},
                           {QStringLiteral("aiCodingTone"), QStringLiteral("casual")}};
    }

    void masterVariantsSurviveTheUpdate()
    {
        QFETCH(QVariantMap, saved);
        QFETCH(QVariantMap, expected);
        loadSettingsFile(QStringLiteral("master-0.2.0.conf"), saved);

        auto controller = launch();
        checkFields(*controller, expected);
        if (QTest::currentTestFailed()) return;
        editColorScheme(*controller);
        controller.reset();
        controller = launch();
        checkFields(*controller, expected);
    }

    void migratedCleanupDefaultSurvivesSavingProfilesAlone()
    {
        loadSettingsFile(QStringLiteral("master-0.2.0.conf"),
                         {{SettingsKeys::RefinementStyle, QStringLiteral("light_cleanup")},
                          {SettingsKeys::WritingProfiles,
                           QByteArray(R"([{"profile":"work","cleanupStrength":"strong_polish","rules":{"headings":false}},)"
                                      R"({"profile":"personal","cleanupStrength":"light_cleanup"},)"
                                      R"({"profile":"other","cleanupStrength":"strong_polish"}])")}});
        auto controller = launch();
        const AppSettings settings = controller->settings()->dictationSnapshot();
        QCOMPARE(settings.refinement.cleanupLevel, QStringLiteral("strong_polish"));
        QCOMPARE(controller->settings()->raw().value(SettingsKeys::RefinementCleanupLevel).toString(),
                 QStringLiteral("strong_polish"));
        const WritingProfileSettings work = profile(settings, WritingProfile::Work);
        QCOMPARE(work.cleanupStrength, QString());
        QCOMPARE(work.rules, (QMap<QString, bool>{{QStringLiteral("headings"), false}}));
        QCOMPARE(profile(settings, WritingProfile::Other).cleanupStrength, QString());
        QCOMPARE(profile(settings, WritingProfile::Personal).cleanupStrength, QStringLiteral("light_cleanup"));
        QCOMPARE(profile(settings, WritingProfile::Email).cleanupStrength, QStringLiteral("balanced"));
        controller.reset();

        {
            SettingsCodecs codecs;
            QList<WritingProfileSettings> profiles = codecs.writingProfileSettings();
            for (WritingProfileSettings &entry : profiles) {
                if (entry.profile == WritingProfile::Other) {
                    entry.cleanupStrength = QStringLiteral("light_cleanup");
                }
            }
            codecs.setWritingProfileSettings(profiles);
        }
        controller = launch();
        const AppSettings reloaded = controller->settings()->dictationSnapshot();
        QCOMPARE(reloaded.refinement.cleanupLevel, QStringLiteral("strong_polish"));
        QCOMPARE(profile(reloaded, WritingProfile::Work).cleanupStrength, QString());
        QCOMPARE(profile(reloaded, WritingProfile::Other).cleanupStrength, QStringLiteral("light_cleanup"));
    }

    void otherWithNoCleanupKeepsItsOwnLevel()
    {
        loadSettingsFile(QStringLiteral("master-0.2.0.conf"),
                         {{SettingsKeys::WritingProfiles,
                           QByteArray(R"([{"profile":"work","cleanupStrength":"balanced"},)"
                                      R"({"profile":"other","cleanupStrength":"none"}])")}});
        const auto controller = launch();
        const AppSettings settings = controller->settings()->dictationSnapshot();
        QCOMPARE(settings.refinement.cleanupLevel, QStringLiteral("balanced"));
        QCOMPARE(profile(settings, WritingProfile::Work).cleanupStrength, QString());
        QCOMPARE(profile(settings, WritingProfile::Other).cleanupStrength, QStringLiteral("none"));
    }

    // The old reader took a missing or unknown level, such as an orphaned
    // custom level, as Medium, whatever Other's level was.
    void profileWithoutABuiltInLevelKeepsMedium()
    {
        loadSettingsFile(QStringLiteral("master-0.2.0.conf"),
                         {{SettingsKeys::WritingProfiles,
                           QByteArray(R"([{"profile":"work","cleanupStrength":"custom_x"},{"profile":"email"},)"
                                      R"({"profile":"other","cleanupStrength":"light_cleanup"}])")}});
        const auto controller = launch();
        const AppSettings settings = controller->settings()->dictationSnapshot();
        QCOMPARE(settings.refinement.cleanupLevel, QStringLiteral("light_cleanup"));
        QCOMPARE(profile(settings, WritingProfile::Work).cleanupStrength, QStringLiteral("balanced"));
        QCOMPARE(profile(settings, WritingProfile::Email).cleanupStrength, QStringLiteral("balanced"));
        QCOMPARE(profile(settings, WritingProfile::Other).cleanupStrength, QString());
    }

    void legacyCleanupWithoutProfiles_data()
    {
        QTest::addColumn<QString>("savedLevel");
        QTest::addColumn<QString>("defaultLevel");
        QTest::addColumn<QString>("profileLevel");
        QTest::newRow("Light") << QStringLiteral("light_cleanup") << QStringLiteral("light_cleanup") << QString();
        // The old reader took a legacy none, like any value it didn't offer, as Medium.
        QTest::newRow("None") << QStringLiteral("none") << QStringLiteral("balanced") << QString();
    }

    void legacyCleanupWithoutProfiles()
    {
        QFETCH(QString, savedLevel);
        QFETCH(QString, defaultLevel);
        QFETCH(QString, profileLevel);
        loadSettingsFile(QStringLiteral("master-0.2.0.conf"),
                         {{SettingsKeys::WritingProfiles, QVariant()}, {SettingsKeys::RefinementStyle, savedLevel}});
        const auto controller = launch();
        const auto refinement = controller->settings()->dictationSnapshot().refinement;
        QCOMPARE(refinement.cleanupLevel, defaultLevel);
        QCOMPARE(refinement.writingProfiles.size(), 6);
        for (const WritingProfileSettings &entry : refinement.writingProfiles) {
            // Meetings came later, with a level of its own.
            QCOMPARE(entry.cleanupStrength,
                     entry.profile == WritingProfile::Meeting ? QStringLiteral("balanced") : profileLevel);
        }
        QCOMPARE(controller->settings()->raw().value(SettingsKeys::RefinementStyle).toString(), savedLevel);
    }

    void whatSpeecherKeepsFollowsKeepInsights_data()
    {
        QTest::addColumn<QVariantMap>("saved");
        QTest::addColumn<HistoryKeep>("keeps");
        QTest::newRow("insights on") << QVariantMap{{QStringLiteral("insights/enabled"), true}} << HistoryKeep::Stats;
        QTest::newRow("insights off") << QVariantMap{{QStringLiteral("insights/enabled"), false}} << HistoryKeep::Nothing;
        QTest::newRow("never set, after setup") << QVariantMap{{QStringLiteral("app/setupCompleted"), true}}
                                                << HistoryKeep::Stats;
        // Chose a service and quit before finishing setup.
        QTest::newRow("never set, setup unfinished")
            << QVariantMap{{QStringLiteral("app/setupCompleted"), false}, {QStringLiteral("stt/provider"), QStringLiteral("codex")}}
            << HistoryKeep::Stats;
        QTest::newRow("new install") << QVariantMap() << HistorySettings().keeps;
    }

    // An upgrade never starts keeping text behind Keep insights' promise of
    // "never text or audio", finished setup or not; a new install, with no
    // settings at all, keeps the default.
    void whatSpeecherKeepsFollowsKeepInsights()
    {
        QFETCH(QVariantMap, saved);
        QFETCH(HistoryKeep, keeps);
        {
            SettingsStore store;
            store.raw().clear();
            for (auto it = saved.cbegin(); it != saved.cend(); ++it) {
                store.raw().setValue(it.key(), it.value());
            }
            store.raw().sync();
        }
        migrateSavedSettings();
        QCOMPARE(SettingsStore().snapshot().history.keeps, keeps);
    }

    void chatGptSignInUpgrade_data()
    {
        QTest::addColumn<QString>("codexDictation");
        // Where the speech order names Codex dictation: "order", the legacy
        // stt/provider key, or nowhere.
        QTest::addColumn<QString>("codexInOrder");
        QTest::addColumn<bool>("planUsed");
        QTest::addColumn<bool>("codexLogin");
        QTest::addColumn<SignInMethod>("signIn");
        const QString codex = QStringLiteral("codex");
        const QString cliproxy = QStringLiteral("cliproxy");
        const QString order = QStringLiteral("order");
        QTest::newRow("Speecher's sign-in was used") << cliproxy << order << true << true << SignInMethod::Speecher;
        QTest::newRow("Codex dictation used CLI Proxy API") << cliproxy << order << false << true
                                                            << SignInMethod::Cliproxy;
        QTest::newRow("Codex dictation in the order") << codex << order << false << false << SignInMethod::Cli;
        QTest::newRow("Codex dictation, before orders") << codex << QStringLiteral("legacy") << false << false
                                                        << SignInMethod::Cli;
        QTest::newRow("Codex CLI login") << codex << QString() << false << true << SignInMethod::Cli;
        QTest::newRow("OpenAI used CLI Proxy API") << QString() << QString() << false << false << SignInMethod::Cliproxy;
        QTest::newRow("none of these") << codex << QString() << false << false << SignInMethod::Speecher;
    }

    // The one ChatGPT sign-in an upgrade starts with, from the Codex
    // dictation sign-in it replaces. Migrating again changes nothing.
    void chatGptSignInUpgrade()
    {
        QFETCH(QString, codexDictation);
        QFETCH(QString, codexInOrder);
        QFETCH(bool, planUsed);
        QFETCH(bool, codexLogin);
        QFETCH(SignInMethod, signIn);
        QTemporaryDir codexHome;
        QVERIFY(codexHome.isValid());
        if (codexLogin) {
            QVERIFY(writeFile(codexHome.filePath(QStringLiteral("auth.json")), "unread"));
        }
        const QByteArray oldHome = qgetenv("CODEX_HOME");
        const auto restore = qScopeGuard([&] {
            oldHome.isNull() ? qunsetenv("CODEX_HOME") : qputenv("CODEX_HOME", oldHome);
            QDir(ChatGptProfile::path()).removeRecursively();
        });
        qputenv("CODEX_HOME", QFile::encodeName(codexHome.path()));
        QDir(ChatGptProfile::path()).removeRecursively();
        if (planUsed) {
            QVERIFY(writeFile(ChatGptProfile::path() + QStringLiteral("/speecher-plan"), {}));
        }
        {
            SettingsStore store;
            store.raw().clear();
            // Before Codex dictation had a sign-in of its own, it used OpenAI's.
            const bool shared = codexDictation.isNull();
            store.raw().setValue(SettingsKeys::OpenAiAuthMode, shared ? QStringLiteral("cliproxy") : QStringLiteral("api_key_env"));
            if (!shared) store.raw().setValue(SettingsKeys::CodexSpeechAuthMode, codexDictation);
            if (codexInOrder == QStringLiteral("order")) {
                store.raw().setValue(SettingsKeys::SpeechServices, QByteArray(R"({"order":["claude","codex"]})"));
            } else if (codexInOrder == QStringLiteral("legacy")) {
                store.raw().setValue(SettingsKeys::SpeechProvider, QStringLiteral("codex"));
            }
            store.raw().sync();
        }
        migrateSavedSettings();
        QCOMPARE(SettingsStore().dictationSnapshot().accounts.chatGptSignIn, signIn);
        QVERIFY(!SettingsStore().raw().contains(SettingsKeys::CodexSpeechAuthMode));

        const auto other = signIn == SignInMethod::Cliproxy ? SignInMethod::Cli : SignInMethod::Cliproxy;
        SettingsStore().edit([other](AppSettings &draft) {
            draft.accounts.chatGptSignIn = other;
            return true;
        });
        migrateSavedSettings();
        QCOMPARE(SettingsStore().dictationSnapshot().accounts.chatGptSignIn, other);
    }

    void signInMethodsReplaceTheAuthModes_data()
    {
        QTest::addColumn<QString>("oldKey");
        QTest::addColumn<QString>("oldValue");
        QTest::addColumn<QString>("newKey");
        QTest::addColumn<QString>("newValue");
        const auto row = [](const char *oldKey, const char *oldValue, const char *newKey, const char *newValue) {
            QTest::addRow("%s=%s", oldKey, oldValue) << QString(oldKey) << QString(oldValue) << QString(newKey) << QString(newValue);
        };
        row("openai/signIn", "speecher", "openai/signIn", "speecher");
        row("openai/signIn", "codex", "openai/signIn", "cli");
        row("openai/signIn", "cliproxy", "openai/signIn", "cliproxy");
        row("anthropic/auth/mode", "oauth", "anthropic/signIn", "cli");
        row("anthropic/auth/mode", "cliproxy", "anthropic/signIn", "cliproxy");
        row("gemini/auth/mode", "antigravity", "gemini/signIn", "cli");
        row("gemini/auth/mode", "cliproxy", "gemini/signIn", "cliproxy");
        row("gemini/auth/mode", "apiKey", "gemini/signIn", "cli");
    }

    // Each provider's sign-in method as stored, from its old auth mode. The
    // modes, and the keys and server they could name, go. Once is all it
    // runs.
    void signInMethodsReplaceTheAuthModes()
    {
        QFETCH(QString, oldKey);
        QFETCH(QString, oldValue);
        QFETCH(QString, newKey);
        QFETCH(QString, newValue);
        const QStringList retired{QStringLiteral("openai/auth/mode"), QStringLiteral("anthropic/auth/mode"),
                                  QStringLiteral("gemini/auth/mode"), QStringLiteral("openai/apiKey"),
                                  QStringLiteral("cliproxy/baseUrl"), QStringLiteral("cliproxy/apiKey"),
                                  QStringLiteral("endpoint/refinement/useCliproxyKey")};
        {
            SettingsStore store;
            store.raw().clear();
            for (const QString &key : retired) {
                store.raw().setValue(key, QStringLiteral("old"));
            }
            store.raw().setValue(oldKey, oldValue);
            store.raw().sync();
        }

        migrateSavedSettings();

        {
            SettingsStore store;
            QCOMPARE(store.raw().value(newKey).toString(), newValue);
            for (const QString &key : retired) {
                QVERIFY2(!store.raw().contains(key), qPrintable(key));
            }
            store.raw().setValue(newKey, QStringLiteral("cliproxy"));
            store.raw().sync();
        }
        migrateSavedSettings();
        QCOMPARE(SettingsStore().raw().value(newKey).toString(), QStringLiteral("cliproxy"));
    }

    void aServerOnTheProxyKeepsTheKeyItSent_data()
    {
        QTest::addColumn<QString>("server");
        QTest::addColumn<QString>("ownKey");
        QTest::addColumn<bool>("keyring");
        QTest::addColumn<QString>("expected");
        const QString proxy = QStringLiteral("http://proxy.example:8317/v1");
        const QString other = QStringLiteral("http://other.example:8317/v1");
        for (const bool keyring : {false, true}) {
            const char *place = keyring ? "keyring" : "settings file";
            QTest::addRow("%s", place) << proxy << QString() << keyring << QStringLiteral("proxy-key");
            QTest::addRow("%s, a key of its own", place) << proxy << QStringLiteral("own-key") << keyring
                                                         << QStringLiteral("own-key");
            QTest::addRow("%s, another server", place) << other << QString() << keyring << QString();
        }
    }

    // A refinement server at the CLI Proxy API server's address, with no key
    // of its own, sent the proxy's. That key becomes its own, and nobody
    // else's, before the proxy's goes.
    void aServerOnTheProxyKeepsTheKeyItSent()
    {
        QFETCH(QString, server);
        QFETCH(QString, ownKey);
        QFETCH(bool, keyring);
        QFETCH(QString, expected);
        test::FakeKeyring stored;
        {
            SettingsStore store;
            store.raw().clear();
            store.raw().setValue(QStringLiteral("migration/serviceOrderVersion"), 2);
            store.raw().setValue(QStringLiteral("cliproxy/baseUrl"), QStringLiteral("http://proxy.example:8317"));
            store.raw().setValue(QStringLiteral("endpoint/refinement/baseUrl"), server);
            QStringList entries;
            const auto keep = [&](const QString &entry, const QString &setting, const QString &key) {
                if (key.isEmpty()) return;
                if (!keyring) {
                    store.raw().setValue(setting, key);
                    return;
                }
                stored.entries.insert(entry, key);
                entries.append(entry);
            };
            keep(QStringLiteral("cliproxy-api-key"), QStringLiteral("cliproxy/apiKey"), QStringLiteral("proxy-key"));
            keep(QStringLiteral("refinement-endpoint-key"), QStringLiteral("endpoint/refinement/apiKey"), ownKey);
            if (keyring) store.raw().setValue(QStringLiteral("secrets/inKeyring"), entries);
            store.raw().sync();
        }

        migrateSavedSettings();
        // A keyring locked at the first start gives the key up at a later one.
        if (keyring) {
            stored.refuseReads = true;
            ApplicationController locked(true);
            QTest::qWait(50);
            QVERIFY(stored.entries.contains(QStringLiteral("cliproxy-api-key")) || expected != QStringLiteral("proxy-key"));
            stored.refuseReads = false;
        }
        ApplicationController controller(true);

        QTRY_VERIFY(!stored.entries.contains(QStringLiteral("cliproxy-api-key")));
        QTRY_COMPARE(stored.entries.value(QStringLiteral("refinement-endpoint-key")), expected);
        SecretStore *secrets = controller.settings()->secrets();
        QVERIFY(test::writesSettle(secrets));
        QCOMPARE(readSecret(secrets, SecretStore::Secret::RefinementEndpointKey), expected);
        for (const char *key : {"cliproxy/baseUrl", "cliproxy/apiKey"}) {
            QTRY_VERIFY2(!controller.settings()->raw().contains(QLatin1String(key)), key);
        }
    }

    void claudesInheritedFastGoes_data()
    {
        QTest::addColumn<QString>("mode");
        QTest::addColumn<QString>("expected");
        QTest::newRow("Claude Code") << "oauth" << "standard";
        QTest::newRow("Claude Code, by default") << QString() << "standard";
        QTest::newRow("CLI Proxy API server") << "cliproxy" << "fast";
    }

    // Fast was the default, saved with every order, and did nothing through
    // Claude Code. Where it did something, it stays, as does one chosen since.
    void claudesInheritedFastGoes()
    {
        QFETCH(QString, mode);
        QFETCH(QString, expected);
        const auto save = [](const QByteArray &services) {
            SettingsStore().raw().setValue(QStringLiteral("refinement/services"), services);
        };
        const auto claude = [] { return SettingsStore().snapshot().refinement.services.choice(QStringLiteral("anthropic")); };
        {
            SettingsStore store;
            store.raw().clear();
            store.raw().setValue(QStringLiteral("migration/serviceOrderVersion"), 2);
            if (!mode.isEmpty()) store.raw().setValue(QStringLiteral("anthropic/auth/mode"), mode);
        }
        const QByteArray fast = R"({"order":["openai"],"choices":{"anthropic":{"model":"claude-sonnet-5-5","effort":"high","speed":"fast"},"openai":{"speed":"fast"}}})";
        save(fast);

        migrateSavedSettings();
        QCOMPARE(claude().speed, expected);
        QCOMPARE(claude().model, QStringLiteral("claude-sonnet-5-5"));
        QCOMPARE(claude().effort, QStringLiteral("high"));
        const ServiceOrder services = SettingsStore().snapshot().refinement.services;
        QCOMPARE(services.order, QStringList{QStringLiteral("openai")});
        QCOMPARE(services.choice(QStringLiteral("openai")).speed, QStringLiteral("fast"));

        save(fast);
        migrateSavedSettings();
        QCOMPARE(claude().speed, QStringLiteral("fast"));
    }

    // A new install saves recordings in the default, Documents/Speecher; one
    // that recorded already keeps the data folder's recordings, and a folder
    // chosen stays chosen.
    void recordingsStayWhereAnUpgradeKeptThem()
    {
        const QString older = dataFolder() + QStringLiteral("/recordings");
        QDir(older).removeRecursively();
        const auto migrated = [](const QString &chosen) {
            {
                SettingsStore store;
                store.raw().clear();
                if (!chosen.isEmpty()) {
                    store.raw().setValue(QStringLiteral("recording/folder"), chosen);
                }
                store.raw().sync();
            }
            migrateSavedSettings();
            return SettingsStore().snapshot().recording.folder;
        };
        QCOMPARE(migrated({}), QString());
        QVERIFY(QDir().mkpath(older));
        const auto cleanup = qScopeGuard([older] { QDir(older).removeRecursively(); });
        QCOMPARE(migrated({}), older);
        QCOMPARE(migrated(QStringLiteral("/calls")), QStringLiteral("/calls"));
    }

    // Global and profile instructions become rules that write the prompt
    // they wrote before: the Android golden recorded from it.
    void migratedInstructionsKeepTheirPrompt()
    {
        SettingsStore store;
        store.raw().setValue(SettingsKeys::AdditionalInstructions,
                             QStringLiteral("Spell it Speecher.\nKeep British spelling.\n"));
        store.raw().setValue(
            SettingsKeys::WritingProfiles,
            QByteArray(R"([{"profile":"other","cleanupStrength":"balanced","tone":"casual",)"
                       R"("instructions":" Sign off with Best, Enzo"}])"));
        migrateRules(store.raw());

        const DictationPlan plan = planDictation(store.snapshot(), Target{}, {});
        const TranscriptPipelineResult pipeline =
            TranscriptPipeline::prepare(QStringLiteral("hello"), plan, Target{}, QStringLiteral("en"));
        QFile golden(QStringLiteral(SPEECHER_SOURCE_DIR
                                    "/android/protocol/src/test/resources/refinement-prompt/balanced-instructions.txt"));
        QVERIFY(golden.open(QIODevice::ReadOnly | QIODevice::Text));
        QCOMPARE(dictationRefinementSystemPrompt(pipeline.refinementSettings.style, pipeline.refinementContext),
                 QString::fromUtf8(golden.readAll()));
    }

    // Voice display's Level bars is a popup style now.
    void levelBarsStayAsThePopupStyle()
    {
        SettingsStore settings;
        settings.raw().clear();
        QCOMPARE(settings.snapshot().ui.popupStyle, QStringLiteral("ridges"));
        settings.raw().setValue(QStringLiteral("ui/boringMode"), true);
        QCOMPARE(SettingsStore().snapshot().ui.popupStyle, QStringLiteral("bars"));
        settings.raw().setValue(QStringLiteral("ui/popupStyle"), QStringLiteral("trace"));
        QCOMPARE(SettingsStore().snapshot().ui.popupStyle, QStringLiteral("trace"));
        settings.raw().setValue(QStringLiteral("ui/popupStyle"), QStringLiteral("no such style"));
        QCOMPARE(SettingsStore().snapshot().ui.popupStyle, QStringLiteral("ridges"));
    }

    void nativeSettingsHistoryAndModelsSurviveTheUpdate()
    {
        loadSettingsFile(QStringLiteral("native.conf"));
        const QByteArray history = readAll(fixtureDir + QStringLiteral("native-insights.jsonl"));
        QVERIFY(writeFile(dataFolder() + QStringLiteral("/insights.jsonl"), history));
        const LocalModel *small = findLocalModel(QStringLiteral("moonshine-small"));
        const LocalModel *medium = findLocalModel(QStringLiteral("moonshine-medium"));
        QVERIFY(small && medium);
        const QString models = dataFolder() + QStringLiteral("/models/");
        QVERIFY(writeFile(models + small->fileName, {}));
        QVERIFY(QFile::resize(models + small->fileName, small->sizeBytes));
        const QByteArray partial(4096, 'x');
        QVERIFY(writeFile(models + medium->fileName + QStringLiteral(".part"), partial));
        QVERIFY(writeFile(dataFolder() + QStringLiteral("/sentinel.txt"), "kept"));

        const auto checkFiles = [&](ApplicationController &controller) {
            const QList<DictationRecord> &records = controller.history()->records();
            QCOMPARE(records.size(), 3);
            QCOMPARE(records[0].appName, QStringLiteral("Kate"));
            QCOMPARE(records[0].profile, QStringLiteral("work"));
            QVERIFY(records[0].speechProviders.isEmpty());
            QCOMPARE(records[1].profile, customProfile);
            QCOMPARE(records[1].profileName, QStringLiteral("Lab notes"));
            QCOMPARE(records[1].speechProviders, QStringList{QStringLiteral("local")});
            QCOMPARE(records[1].refinementProviders, QStringList{QStringLiteral("anthropic")});
            QCOMPARE(records[2].audioMs, 2100);
            // Imported once into History, and kept under another name.
            QVERIFY(!QFile::exists(dataFolder() + QStringLiteral("/insights.jsonl")));
            QCOMPARE(readAll(dataFolder() + QStringLiteral("/insights.jsonl.imported")), history);
            QVERIFY(controller.localModelStore()->isDownloaded(*small));
            QCOMPARE(readAll(models + medium->fileName + QStringLiteral(".part")), partial);
            QCOMPARE(readAll(dataFolder() + QStringLiteral("/sentinel.txt")), QByteArray("kept"));
        };

        auto controller = launch();
        checkNativeState(*controller);
        checkFiles(*controller);
        if (QTest::currentTestFailed()) return;
        editColorScheme(*controller);
        controller.reset();
        controller = launch();
        checkNativeState(*controller);
        checkFiles(*controller);
    }

private:
    void checkMasterState(ApplicationController &controller)
    {
        SettingsStore &store = *controller.settings();
        const AppSettings settings = store.snapshot();
        QVERIFY(settings.setupCompleted);
        QVERIFY(settings.launchAtLogin);

        QVERIFY(!settings.ui.transcriptionPreviewEnabled);
        QVERIFY(!settings.ui.refinementPreviewEnabled);
        QCOMPARE(settings.ui.previewWords, 12);
        QVERIFY(settings.ui.pauseMediaDuringTranscription);
        QVERIFY(!settings.ui.soundsEnabled);
        QCOMPARE(settings.ui.theme, QStringLiteral("system"));
        // The old window's layout is left alone, unread.
        QVERIFY(store.raw().contains(QStringLiteral("ui/appWindow/a/geometry")));

        QCOMPARE(settings.speech.services.main(), QStringLiteral("codex"));
        QVERIFY(!settings.speech.codexFinalRetranscribe);
        QCOMPARE(settings.accounts.claudeCredentialsPath, QStringLiteral("/tmp/speecher-fixture-claude/.credentials.json"));
        QCOMPARE(settings.speech.claudeEndpointBase, QStringLiteral("https://claude.fixture.test"));
        QCOMPARE(settings.speech.claudeVoicePath, QStringLiteral("/v1/voice-fixture"));

        QCOMPARE(settings.audio.deviceId, QStringLiteral("alsa_input.fixture-mic"));
        QCOMPARE(settings.audio.mode, QStringLiteral("warm"));
        QVERIFY(settings.audio.vadEnabled);
        QCOMPARE(settings.audio.preRollMs, 400);
        QCOMPARE(settings.audio.postRollMs, 300);
        QCOMPARE(settings.audio.readinessTimeoutMs, 1200);
        QCOMPARE(settings.audio.vadThresholdPercent, 5);

        // Every term is kept, past what a request carries, beside the
        // replacement and the Learned Correction.
        QCOMPARE(settings.vocabulary.size(), 264);
        QCOMPARE(test::spellingEntries(settings.vocabulary).size(), 262);
        QCOMPARE(settings.vocabulary[0].term, QStringLiteral("Speecher"));
        QVERIFY(settings.vocabulary[0].starred);
        QCOMPARE(settings.vocabulary[0].frequency, 7);
        QCOMPARE(settings.vocabulary[0].lastUsedMs, 1757200000000);
        QCOMPARE(settings.vocabulary[1].source, QStringLiteral("learned"));
        QVERIFY(settings.vocabulary[1].keyTerm);

        // The override and the paste rule for Kate are one App matched by its
        // id; the ones turned off are gone. Each recognition rule is an App
        // matched by name, and by title where it set a profile.
        QCOMPARE(settings.apps.apps.size(), 3);
        QCOMPARE(withoutId(settings.apps.apps[0]),
                 (AppEntry{{}, QStringLiteral("Kate"), {}, {{AppMatchKind::Id, QStringLiteral("org.kde.kate")}},
                           std::nullopt, QStringLiteral("personal"),
                           {std::nullopt, shiftKeysDiffer ? std::optional(PasteKeyCombo::Standard) : std::nullopt}}));
        QCOMPARE(withoutId(settings.apps.apps[1]),
                 (AppEntry{{}, QStringLiteral("Konsole"), {},
                           {{AppMatchKind::Name, QStringLiteral("org.kde.konsole")},
                            {AppMatchKind::WindowTitle, QStringLiteral("org.kde.konsole")}},
                           QStringLiteral("terminal"), QStringLiteral("ai_coding"), {}}));
        QCOMPARE(withoutId(settings.apps.apps[2]),
                 (AppEntry{{}, QStringLiteral("Thunderbird"), {},
                           {{AppMatchKind::Name, QStringLiteral("thunderbird")},
                            {AppMatchKind::WindowTitle, QStringLiteral("thunderbird")}},
                           std::nullopt, QStringLiteral("email"), {}}));
        // The default profile is Other apps'.
        QCOMPARE(fallbackWritingProfile(settings.apps), QStringLiteral("work"));
        const QList<VocabularyEntry> replacements = test::replacementEntries(settings.vocabulary);
        QCOMPARE(replacements.size(), 1);
        QCOMPARE(replacements[0].term, QStringLiteral("smiley face"));
        QCOMPARE(replacements[0].replacement, QStringLiteral(":)"));
        QCOMPARE(settings.shortcutActivationMode, ShortcutActivationMode::Toggle);
        QVERIFY(!settings.correctionLearningEnabled);
        const QList<VocabularyEntry> learned = test::learnedEntries(settings.vocabulary);
        QCOMPARE(learned.size(), 2);
        QCOMPARE(learned[0], settings.vocabulary[1]);
        QCOMPARE(learned[1].replacement, QStringLiteral("Speecher"));
        QCOMPARE(learned[1].evidenceCount, 3);
        QCOMPARE(learned[1].lastObservedAtMs, 1757100000000);

        QCOMPARE(settings.refinement.services.main(), QStringLiteral("anthropic"));
        QCOMPARE(profile(settings, QStringLiteral("work")).cleanupStrength, QStringLiteral("light_cleanup"));
        QCOMPARE(profile(settings, QStringLiteral("work")).tone, QStringLiteral("formal"));
        QCOMPARE(profile(settings, QStringLiteral("email")).cleanupStrength, QStringLiteral("strong_polish"));
        QCOMPARE(profile(settings, QStringLiteral("personal")).tone, QStringLiteral("gen_z"));
        QCOMPARE(profile(settings, QStringLiteral("ai_coding")).tone, QStringLiteral("formal"));
        QVERIFY(!settings.refinement.useTargetContext);
        QVERIFY(settings.refinement.includeScreenshotContext);

        // 0.2.0's default models move to the ones that replaced them.
        QCOMPARE(settings.refinement.services.choice(QStringLiteral("openai")).model, QStringLiteral("gpt-6-luna"));
        QCOMPARE(settings.refinement.services.choice(QStringLiteral("anthropic")).model, QStringLiteral("claude-opus-5-5"));
        QCOMPARE(settings.refinement.services.choice(QStringLiteral("openai")).effort, QStringLiteral("medium"));
        QCOMPARE(settings.refinement.services.choice(QStringLiteral("openai")).speed, QStringLiteral("standard"));
        QCOMPARE(settings.accounts.openAiCliproxyAccount, QStringLiteral("openai-fixture@example.com"));
        QCOMPARE(settings.accounts.claudeSignIn, SignInMethod::Cliproxy);
        QCOMPARE(settings.refinement.services.choice(QStringLiteral("anthropic")).effort, QStringLiteral("high"));
        QCOMPARE(settings.refinement.services.choice(QStringLiteral("anthropic")).speed, QStringLiteral("standard"));
        QCOMPARE(settings.accounts.anthropicCliproxyAccount, QStringLiteral("claude-fixture@example.com"));
        QCOMPARE(settings.accounts.cliproxyOauthDirConfigured, QStringLiteral("/tmp/speecher-fixture-oauth"));

        // Copying only leaves Keep alone on, which no rule can widen; restoring
        // the clipboard meant nothing without a paste.
        QCOMPARE(settings.output.steps, (DeliverySteps{.insert = false, .press = false, .keep = true}));
        // Terminals' rule is their Pasting choice; macOS has none.
        QCOMPARE(appTypeSettings(settings.apps, AppCategory::Terminal).pasting,
                 (shiftKeysDiffer ? PastingChoice{std::nullopt, PasteKeyCombo::WithShift} : PastingChoice{}));
        QCOMPARE(settings.output.format, OutputFormat::Html);
        QCOMPARE(settings.output.completionStatusDurationMs, 1500);

        QCOMPARE(settings.updates.channel, UpdateChannel::Stable);
        QVERIFY(settings.updates.autoCheck);
        QVERIFY(settings.updates.autoInstall);
        QCOMPARE(settings.updates.checkIntervalMinutes, 120);
    }

    void checkNativeState(ApplicationController &controller)
    {
        SettingsStore &store = *controller.settings();
        const AppSettings settings = store.snapshot();
        QVERIFY(settings.setupCompleted);

        // Chosen again after the first model migration, Sonnet 5 moves to 5.5.
        QCOMPARE(settings.refinement.services.choice(QStringLiteral("anthropic")).model, QStringLiteral("claude-sonnet-5-5"));
        QCOMPARE(settings.refinement.services.choice(QStringLiteral("openai")).model, QStringLiteral("gpt-6-luna"));
        // A saved speed wins over the old fast-mode switch.
        QCOMPARE(settings.refinement.services.choice(QStringLiteral("openai")).speed, QStringLiteral("standard"));

        // What the person never chose stays unchosen.
        QVERIFY(!store.raw().contains(SettingsKeys::RefinementProvider));
        QVERIFY(store.raw().value(SettingsKeys::CliproxyOauthDir).toString().isEmpty());
        QVERIFY(settings.accounts.cliproxyOauthDirConfigured.isEmpty());
        QVERIFY(settings.speech.codexFinalRetranscribe);

        const WritingProfileSettings &lab = profile(settings, customProfile);
        QCOMPARE(lab.name, QStringLiteral("Lab notes"));
        QCOMPARE(lab.outputLanguage, QStringLiteral("Spanish"));
        QCOMPARE(lab.speechFirst, (ServiceChoice{QStringLiteral("local"), QStringLiteral("moonshine-small")}));
        QCOMPARE(lab.refinementFirst, (ServiceChoice{QStringLiteral("anthropic"), QStringLiteral("claude-haiku-5-5")}));
        // Profile instructions, then the custom tone, then the custom level,
        // each a rule on where it was used. Lab notes takes the level's base
        // and no tone. Each id names its source, so the phone makes the same.
        const QList<RefinementRule> &rules = settings.refinement.rules;
        QCOMPARE(rules,
                 (QList<RefinementRule>{
                     {QStringLiteral("custom_rule_work_instructions"), QStringLiteral("Work instructions"),
                      QStringLiteral("Use the team glossary."), false},
                     {QStringLiteral("custom_rule_custom_profile_fixture1_instructions"),
                      QStringLiteral("Lab notes instructions"), QStringLiteral("Write lab notes."), false},
                     {QStringLiteral("custom_rule_custom_tone_fixture1"), QStringLiteral("Pirate tone"),
                      QStringLiteral("Write in this tone: Pirate. Talk like a pirate."), false},
                     {QStringLiteral("custom_rule_custom_level_fixture1"), QStringLiteral("Light plus"),
                      QStringLiteral("Keep the filler words."), false}}));
        QCOMPARE(profile(settings, QStringLiteral("work")).rules, (QMap<QString, bool>{{rules[0].id, true}}));
        QCOMPARE(lab.rules, (QMap<QString, bool>{{rules[1].id, true}, {rules[2].id, true}, {rules[3].id, true}}));
        QCOMPARE(lab.cleanupStrength, QStringLiteral("light_cleanup"));
        QCOMPARE(lab.tone, QStringLiteral("none"));
        for (const QString &other : {QStringLiteral("email"), QStringLiteral("personal"), QStringLiteral("ai_coding"),
                                     QStringLiteral("other")}) {
            QVERIFY2(profile(settings, other).rules.isEmpty(), qPrintable(other));
        }
        // Once is all it runs.
        migrateRules(store.raw());
        QCOMPARE(store.snapshot().refinement, settings.refinement);
        QCOMPARE(fallbackWritingProfile(settings.apps), customProfile);
        QCOMPARE(settings.apps.apps.size(), 2);
        QCOMPARE(withoutId(settings.apps.apps[0]),
                 (AppEntry{{}, QStringLiteral("Kate"), {}, {{AppMatchKind::Id, QStringLiteral("org.kde.kate")}},
                           std::nullopt, customProfile}));
        QCOMPARE(withoutId(settings.apps.apps[1]),
                 (AppEntry{{}, QStringLiteral("Obsidian"), {},
                           {{AppMatchKind::Name, QStringLiteral("obsidian")},
                            {AppMatchKind::WindowTitle, QStringLiteral("obsidian")}},
                           std::nullopt, customProfile}));

        QCOMPARE(settings.speech.services.main(), QStringLiteral("local"));
        QCOMPARE(settings.speech.services.order.mid(1), QStringList{QStringLiteral("codex")});
        QCOMPARE(settings.speech.language, QStringLiteral("de"));
        QCOMPARE(localModelId(settings.speech), QStringLiteral("moonshine-small"));
        QVERIFY(settings.speech.local.modelChosen);
        // Read as native read it: the server, without the /v1 its path adds.
        QCOMPARE(settings.speech.server.baseUrl, QStringLiteral("http://127.0.0.1:9"));
        QCOMPARE(settings.speech.services.choice(QStringLiteral("endpoint")).model, QStringLiteral("whisper-fixture"));
        QCOMPARE(store.secrets()->secret(SecretStore::Secret::SpeechEndpointKey), QStringLiteral("fixture-speech-key"));

        QCOMPARE(test::spellingEntries(settings.vocabulary).size(), 262);
        QCOMPARE(settings.vocabulary[0].context, QStringLiteral("The app this fixture tests."));
        QCOMPARE(settings.vocabulary[0].profiles, QStringList{customProfile});
        QVERIFY(!settings.vocabulary[1].keyTerm);

        // Insights were on, and the upgrade keeps their promise: stats only.
        QCOMPARE(settings.history.keeps, HistoryKeep::Stats);
        // A Direct insertion default turns Press off. It copied first and
        // kept the words when insertion failed, so Keep stays on whatever the
        // restore switch said. Terminals' own rule still pastes.
        QCOMPARE(settings.output.steps, (DeliverySteps{.insert = true, .press = false, .keep = true}));
        QCOMPARE(readField(controller, QStringLiteral("terminalDelivery")).toString(), QStringLiteral("insert press"));
        // 45 days, which the interval now caps at 30.
        QCOMPARE(store.dictationSnapshot().updates.checkIntervalMinutes, 30 * 24 * 60);
    }
};

SPEECHER_TEST_SUITE(migration, MigrationTests)

#include "test_migration.moc"
