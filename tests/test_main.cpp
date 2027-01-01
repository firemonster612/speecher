#include "common/test_suites.h"
#include "frontend/quick/host/QuickFrontEnd.h"

#include <QApplication>
#include <QDebug>
#include <QFile>
#include <QScopeGuard>
#include <QStandardPaths>
#include <QTemporaryDir>
#ifndef Q_OS_WIN
#include <QSettings>
#include "core/SettingsStore.h"
#endif

#ifdef Q_OS_WIN
#include <QUuid>
#include <windows.h>
#endif
#ifdef Q_OS_LINUX
#include "common/sign_in_canaries.h"
#endif

int main(int argc, char **argv)
{
#ifdef Q_OS_WIN
    // QTest's plain logger sends stdout to OutputDebugString unless Qt should
    // log to stderr, which it decides without a console only from this
    // variable. Qt reads it once, at the first log message, so set it first.
    qputenv("QT_FORCE_STDERR_LOGGING", "1");
    // Suites run side by side, and a controller binds the Global Shortcut
    // once it starts up; only one process could hold Ctrl+Alt+D.
    qputenv("SPEECHER_TEST_UNREGISTERED_GLOBAL_SHORTCUT", "1");
#endif
#ifdef SPEECHER_WITH_WAYLAND
    // Exercise the background Wayland clipboard path without Qt's offscreen
    // clipboard taking precedence over the command-line clipboard helpers.
    const bool background = argc > 2 && QByteArray(argv[1]) == "--t4-wayland";
#else
    const bool background = false;
#endif
    const QByteArray suite = argc > 2 && (background || QByteArray(argv[1]) == "--suite") ? argv[2] : "";
    const auto run = testSuites().value(suite);
    if (!run) {
        qCritical() << "Usage: speecher_tests --suite <name> [QTest arguments]. Suites:" << testSuites().keys();
        return 1;
    }
    argv[2] = argv[0];
    argc -= 2;
    argv += 2;
    // Default settings list Quick cleanup as a backup; no suite downloads it
    // from GitHub unless it asks to.
    qputenv("SPEECHER_TEST_NO_QUICK_CLEANUP_DOWNLOAD", "1");
    // Online, whatever the machine's network, unless the run asks otherwise.
    if (qEnvironmentVariableIsEmpty("SPEECHER_TEST_REACHABILITY")) {
        qputenv("SPEECHER_TEST_REACHABILITY", "online");
    }
    // Claude's and Codex's sign-ins sit in their homes, and on macOS and
    // Windows in the Keychain or Credential Manager under names made from
    // those homes. Empty ones keep every suite off the developer's own.
    QTemporaryDir signIns;
    if (!signIns.isValid()) {
        qCritical() << "Could not create isolated Claude and Codex homes";
        return 1;
    }
    qputenv("CLAUDE_CONFIG_DIR", QFile::encodeName(signIns.filePath(QStringLiteral("claude"))));
    qputenv("CODEX_HOME", QFile::encodeName(signIns.filePath(QStringLiteral("codex"))));
    // Claude Code uses these before the sign-in in its home.
    qunsetenv("CLAUDE_CODE_OAUTH_TOKEN");
    qunsetenv("CLAUDE_CODE_OAUTH_CLIENT_ID");
    // Codex's own, which say where its sign-in renews.
    qunsetenv("CODEX_REFRESH_TOKEN_URL_OVERRIDE");
    qunsetenv("CODEX_APP_SERVER_LOGIN_CLIENT_ID");
    // The Antigravity CLI's is in the keyring unless this is set.
    qputenv("AGY_CLI_FORCE_FILE_TOKEN_STORAGE", "1");
    // The developer's own may be signed in with an API key from anywhere.
    qputenv("SPEECHER_TEST_ANTIGRAVITY_INSTALLED", "0");
#ifdef Q_OS_LINUX
    const QString home = signIns.filePath(QStringLiteral("home"));
    const speecher::test::SignInCanaries canaries(home);
    if (!canaries.isValid()) {
        qCritical() << "Could not set up canary Claude and Codex sign-ins";
        return 1;
    }
    qputenv("HOME", QFile::encodeName(home));
#endif
#ifndef Q_OS_WIN
    // Test mode shares one settings directory across Linux test processes and
    // does not redirect macOS CFPreferences. Give each process its own store,
    // unless a test started this one to read the test's own.
    QTemporaryDir preferences;
    if (!preferences.isValid()) {
        qCritical() << "Could not create isolated test preferences";
        return 1;
    }
    const QString testsPreferences = qEnvironmentVariable("SPEECHER_TEST_PREFERENCES_DIR");
    const QString preferencesPath = testsPreferences.isEmpty() ? preferences.path() : testsPreferences;
    QSettings::setDefaultFormat(QSettings::IniFormat);
    // NativeFormat too, as a safety net: Speecher opens its settings in the
    // default format, but QSettings(organization, application) uses
    // NativeFormat, which on Linux is a file under the person's ~/.config.
    for (const auto format : {QSettings::IniFormat, QSettings::NativeFormat}) {
        QSettings::setPath(format, QSettings::UserScope, preferencesPath);
        QSettings::setPath(format, QSettings::SystemScope, preferencesPath);
    }
#endif
#ifdef Q_OS_WIN
    // Redirect registry access, including native Startup Apps writes, for this
    // test process only.
    const std::wstring testRegistryPath =
        (QStringLiteral("Software\\SpeecherTests-")
         + QUuid::createUuid().toString(QUuid::Id128)).toStdWString();
    HKEY testRegistry = nullptr;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, testRegistryPath.c_str(), 0, nullptr,
                        REG_OPTION_NON_VOLATILE, KEY_ALL_ACCESS, nullptr, &testRegistry,
                        nullptr) != ERROR_SUCCESS) {
        qCritical() << "Could not create isolated Windows test registry";
        return 1;
    }
    const auto registryCleanup = qScopeGuard([&] {
        RegOverridePredefKey(HKEY_CURRENT_USER, nullptr);
        RegCloseKey(testRegistry);
        RegDeleteTreeW(HKEY_CURRENT_USER, testRegistryPath.c_str());
    });
    if (RegOverridePredefKey(HKEY_CURRENT_USER, testRegistry) != ERROR_SUCCESS) {
        qCritical() << "Could not isolate Windows test registry";
        return 1;
    }
#endif
    QStandardPaths::setTestModeEnabled(true);
    const auto finish = [&](int result) {
#ifdef Q_OS_LINUX
        if (const QStringList touched = canaries.touched(); !touched.isEmpty()) {
            qCritical() << "A test reached past CLAUDE_CONFIG_DIR or CODEX_HOME to HOME's sign-ins:" << touched;
            return 1;
        }
#endif
        return result;
    };
    if (background) {
        return finish(run(argc, argv));
    }
    speecher::QuickFrontEnd::configureQmlEngine();
    QApplication app(argc, argv);
#ifndef Q_OS_WIN
    // Refuse to run mutating suites if the production store ignores isolation.
    speecher::SettingsStore isolatedSettings;
    if (isolatedSettings.raw().format() != QSettings::IniFormat) {
        qCritical() << "Tests must use isolated INI preferences";
        return 1;
    }
#endif
    // Test mode gives every test process one data, cache and config root
    // (~/.qttest, or qttest under AppData). A folder of its own under it lets
    // suites run in parallel without sharing models, Insights logs or caches.
    QCoreApplication::setApplicationName(QCoreApplication::applicationName() + QLatin1Char('-')
                                         + QString::fromLatin1(suite));
    return finish(run(argc, argv));
}
