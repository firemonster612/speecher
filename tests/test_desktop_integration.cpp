#include "common/test_suites.h"

#include "app/LinuxComposition.h"
#include "platform/ChromiumLaunchers.h"
#include "platform/LinuxDesktopIntegration.h"
#include "platform/atspi/AtSpiAccess.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QScopeGuard>
#include <QStandardPaths>
#include <QTemporaryDir>

using namespace speecher;

namespace {

// Writes contents to path, making its folder first.
bool writeFixtureFile(const QString &path, const QByteArray &contents)
{
    QFile file(path);
    return QDir().mkpath(QFileInfo(path).path()) && file.open(QIODevice::WriteOnly)
        && file.write(contents) == contents.size();
}

QByteArray readFixtureFile(const QString &path)
{
    QFile file(path);
    return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
}

} // namespace

class DesktopIntegrationTests : public QObject {
    Q_OBJECT

private slots:
    void appImageIntegrationRemovalDeletesWhatAnInstallLeftAndReportsIt()
    {
        const QByteArray oldAppImage = qgetenv("APPIMAGE");
        const auto restoreEnvironment = qScopeGuard([oldAppImage] {
            if (oldAppImage.isNull()) {
                qunsetenv("APPIMAGE");
            } else {
                qputenv("APPIMAGE", oldAppImage);
            }
        });
        qunsetenv("APPIMAGE");

        QTemporaryDir root;
        QVERIFY(root.isValid());
        const QDir home(root.filePath(QStringLiteral("home")));
        const QString appImage = root.filePath(QStringLiteral("Speecher.AppImage"));
        QVERIFY(writeFixtureFile(appImage, "image"));
        // What an earlier release's install left in the home folder.
        const QString desktopFile = home.filePath(
            QStringLiteral(".local/share/applications/io.github.firemonster612.speecher.desktop"));
        const QString icon = home.filePath(
            QStringLiteral(".local/share/icons/hicolor/scalable/apps/io.github.firemonster612.speecher.svg"));
        const QString link = home.filePath(QStringLiteral(".local/bin/speecher"));
        const QString helper = home.filePath(
            QStringLiteral(".local/share/speecher/libexec/speecher-ydotool-setup"));
        QVERIFY(writeFixtureFile(desktopFile, "[Desktop Entry]\nExec=speecher\n"));
        QVERIFY(writeFixtureFile(icon, "<svg/>"));
        QVERIFY(writeFixtureFile(helper, "helper"));
        QVERIFY(QDir().mkpath(QFileInfo(link).path()));
        QVERIFY(QFile::link(appImage, link));

        DesktopIntegrationRemoval removal = removeAppImageIntegration(home.path());
        QCOMPARE(removal.removed,
                 QStringList({QStringLiteral("app menu entry"),
                              QStringLiteral("speecher command"),
                              QStringLiteral("app icon"),
                              QStringLiteral("local ydotool setup helper")}));
        QVERIFY(removal.absent.isEmpty());
        QVERIFY(removal.failed.isEmpty());
        QVERIFY(!QFile::exists(desktopFile));
        QVERIFY(!QFile::exists(icon));
        QVERIFY(!QFile::exists(helper));
        QVERIFY(!QFileInfo(link).isSymLink() && !QFile::exists(link));
        // The program file is the user's to delete.
        QVERIFY(QFile::exists(appImage));

        // A second run finds nothing and says so rather than failing.
        removal = removeAppImageIntegration(home.path());
        QVERIFY(removal.removed.isEmpty());
        QCOMPARE(removal.absent.size(), 4);
        QVERIFY(removal.failed.isEmpty());

        // A real file where the link belongs is not Speecher's to delete.
        QVERIFY(writeFixtureFile(link, "#!/bin/sh\n"));
        removal = removeAppImageIntegration(home.path());
        QCOMPARE(removal.failed.size(), 1);
        QVERIFY(removal.failed.first().startsWith(QStringLiteral("speecher command")));
        QVERIFY(QFile::exists(link));

        QVERIFY(QFile::remove(link));
        const QString renamed = root.filePath(QStringLiteral("dictation"));
        QVERIFY(writeFixtureFile(renamed, "image"));
        QVERIFY(QFile::link(renamed, link));
        qputenv("APPIMAGE", QFile::encodeName(renamed));
        removal = removeAppImageIntegration(home.path());
        QVERIFY(removal.removed.contains(QStringLiteral("speecher command")));
        QVERIFY(!QFileInfo(link).isSymLink());

        qunsetenv("APPIMAGE");
        const QString unrelated = home.filePath(QStringLiteral("SomeoneElse.AppImage"));
        QVERIFY(writeFixtureFile(unrelated, "image"));
        QVERIFY(QFile::link(unrelated, link));
        removal = removeAppImageIntegration(home.path());
        QVERIFY(removal.failed.contains(QStringLiteral(
            "speecher command: the link does not point to a Speecher AppImage")));
        QVERIFY(QFileInfo(link).isSymLink());
    }

    // A custom XDG_DATA_HOME is where this desktop looked for user-installed
    // launchers, so the install put the menu entry and icon there.
    void appImageIntegrationRemovalFollowsXdgDataHome()
    {
        const QByteArray oldDataHome = qgetenv("XDG_DATA_HOME");
        const bool hadDataHome = qEnvironmentVariableIsSet("XDG_DATA_HOME");
        const auto restore = qScopeGuard([&] {
            hadDataHome ? qputenv("XDG_DATA_HOME", oldDataHome) : qunsetenv("XDG_DATA_HOME");
        });

        QTemporaryDir root;
        QVERIFY(root.isValid());
        const QString home = root.filePath(QStringLiteral("home"));
        const QString dataHome = root.filePath(QStringLiteral("elsewhere/data"));
        QVERIFY(QDir().mkpath(home));
        qputenv("XDG_DATA_HOME", QFile::encodeName(dataHome));

        const QString desktopFile = QDir(dataHome).filePath(
            QStringLiteral("applications/io.github.firemonster612.speecher.desktop"));
        const QString icon = QDir(dataHome).filePath(
            QStringLiteral("icons/hicolor/scalable/apps/io.github.firemonster612.speecher.svg"));
        QVERIFY(writeFixtureFile(desktopFile, "[Desktop Entry]\nExec=speecher\n"));
        QVERIFY(writeFixtureFile(icon, "<svg/>"));

        const DesktopIntegrationRemoval removal = removeAppImageIntegration(home);
        QVERIFY(removal.removed.contains(QStringLiteral("app menu entry")));
        QVERIFY(removal.removed.contains(QStringLiteral("app icon")));
        QVERIFY(removal.failed.isEmpty());
        QVERIFY(!QFile::exists(desktopFile));
        QVERIFY(!QFile::exists(icon));
    }

    // A Chromium or Electron app is known by Chromium's files beside the
    // program its launcher starts, or, for a Flatpak, by its id.
    void chromiumAppsAreKnownByTheirFiles()
    {
        QTemporaryDir root;
        QVERIFY(root.isValid());
        const QString chrome = root.filePath(QStringLiteral("opt/chrome/chrome"));
        QVERIFY(writeFixtureFile(chrome, "binary"));
        QVERIFY(QFile::setPermissions(chrome, QFile::permissions(chrome) | QFile::ExeOwner));
        QVERIFY(writeFixtureFile(root.filePath(QStringLiteral("opt/chrome/chrome_100_percent.pak")), "pak"));
        QVERIFY(writeFixtureFile(root.filePath(QStringLiteral("opt/My App/app")), "binary"));
        QVERIFY(writeFixtureFile(root.filePath(QStringLiteral("opt/My App/resources/app.asar")), "asar"));
        QVERIFY(writeFixtureFile(root.filePath(QStringLiteral("opt/editor/editor")), "binary"));
        QVERIFY(QDir().mkpath(root.filePath(QStringLiteral("bin"))));
        QVERIFY(QFile::link(chrome, root.filePath(QStringLiteral("bin/google-chrome"))));

        QVERIFY(launchesChromium(root.filePath(QStringLiteral("bin/google-chrome")) + QStringLiteral(" %U")));
        QVERIFY(launchesChromium(QLatin1Char('"') + root.filePath(QStringLiteral("opt/My App/app"))
                                 + QStringLiteral("\" %F")));
        QVERIFY(!launchesChromium(root.filePath(QStringLiteral("opt/editor/editor")) + QStringLiteral(" %F")));
        QVERIFY(launchesChromium(QStringLiteral("chromium-browser %U")));
        QVERIFY(launchesChromium(QStringLiteral(
            "/usr/bin/flatpak run --branch=stable --arch=x86_64 --command=brave --file-forwarding "
            "com.brave.Browser @@u %U @@")));
        QVERIFY(!launchesChromium(QStringLiteral("/usr/bin/flatpak run --branch=stable org.kde.kate %U")));
        QVERIFY(launchesChromium(QStringLiteral("env -u GTK_THEME BAMF_DESKTOP_FILE_HINT=/x.desktop ")
                                 + root.filePath(QStringLiteral("bin/google-chrome")) + QStringLiteral(" %U")));
    }

    void accessibilityFlagGoesBeforeFieldCodes()
    {
        QCOMPARE(withAccessibilityFlag(QStringLiteral("/opt/google/chrome/google-chrome %U")),
                 QStringLiteral("/opt/google/chrome/google-chrome --force-renderer-accessibility %U"));
        QCOMPARE(withAccessibilityFlag(QStringLiteral("\"/opt/My App/app\" --open-url -- %u")),
                 QStringLiteral("\"/opt/My App/app\" --open-url --force-renderer-accessibility -- %u"));
        QCOMPARE(withAccessibilityFlag(QStringLiteral("/opt/app/app --label %% %U")),
                 QStringLiteral("/opt/app/app --label %% --force-renderer-accessibility %U"));
        QCOMPARE(withAccessibilityFlag(QStringLiteral(
                     "/usr/bin/flatpak run --branch=stable --arch=x86_64 --command=brave --file-forwarding "
                     "com.brave.Browser @@u %U @@")),
                 QStringLiteral("/usr/bin/flatpak run --branch=stable --arch=x86_64 --command=brave --file-forwarding "
                                "com.brave.Browser --force-renderer-accessibility @@u %U @@"));
        QCOMPARE(withAccessibilityFlag(QStringLiteral("env -C \"/opt/My App\" ./app %U")),
                 QStringLiteral("env -C \"/opt/My App\" ./app --force-renderer-accessibility %U"));
        QCOMPARE(withAccessibilityFlag(QStringLiteral("chromium --force-renderer-accessibility %U")),
                 QStringLiteral("chromium --force-renderer-accessibility %U"));
    }

    // Speecher copies a Chromium app's launcher into the user's applications
    // with the flag, leaves alone a launcher the user has there, and on
    // removal deletes only its own copies that no one changed.
    void accessibleLaunchersAreSpeechersOwnCopies()
    {
        QTemporaryDir root;
        QVERIFY(root.isValid());
        const QString home = root.filePath(QStringLiteral("home"));
        const QString system = root.filePath(QStringLiteral("system"));
        QVERIFY(writeFixtureFile(system + QStringLiteral("/applications/chromium-browser.desktop"),
                                 "[Desktop Entry]\nName=Chromium\nExec=chromium-browser %U\n\n"
                                 "[Desktop Action new-window]\nName=New Window\nExec=chromium-browser --new-window\n\n"
                                 "[Desktop Action help]\nName=Help\nExec=xdg-open https://example.org/help\n"));
        QVERIFY(writeFixtureFile(system + QStringLiteral("/applications/chromium.desktop"),
                                 "[Desktop Entry]\nName=Chromium\nExec=chromium %U\n"));
        QVERIFY(writeFixtureFile(system + QStringLiteral("/applications/org.chromium.Chromium.desktop"),
                                 "[Desktop Entry]\nName=Chromium\nExec=flatpak run org.chromium.Chromium @@u %U @@\n"));
        QVERIFY(writeFixtureFile(system + QStringLiteral("/applications/org.kde.kate.desktop"),
                                 "[Desktop Entry]\nName=Kate\nExec=kate %U\n"));
        const QByteArray usersOwn = "[Desktop Entry]\nName=My Chromium\nExec=flatpak run org.chromium.Chromium --incognito\n";
        QVERIFY(writeFixtureFile(home + QStringLiteral("/applications/org.chromium.Chromium.desktop"), usersOwn));

        QString error;
        QVERIFY2(writeAccessibleLaunchers({home, system}, &error), qPrintable(error));

        const QString copy = home + QStringLiteral("/applications/chromium-browser.desktop");
        QCOMPARE(readFixtureFile(copy),
                 QByteArray("[Desktop Entry]\n"
                            "X-Speecher-Accessibility=ac711947152403ac97147b933d03a8abdc1d3f8982d3ffaf14bf17e2f96b7a9b\n"
                            "Name=Chromium\nExec=chromium-browser --force-renderer-accessibility %U\n\n"
                            "[Desktop Action new-window]\nName=New Window\n"
                            "Exec=chromium-browser --new-window --force-renderer-accessibility\n\n"
                            "[Desktop Action help]\nName=Help\nExec=xdg-open https://example.org/help\n"));
        QCOMPARE(readFixtureFile(home + QStringLiteral("/applications/org.chromium.Chromium.desktop")), usersOwn);
        QVERIFY(!QFile::exists(home + QStringLiteral("/applications/org.kde.kate.desktop")));

        const QString changed = home + QStringLiteral("/applications/chromium.desktop");
        QVERIFY(writeFixtureFile(changed, readFixtureFile(changed) + "NoDisplay=true\n"));
        DesktopIntegrationRemoval removal;
        removeAccessibleLaunchers(home, removal);
        QCOMPARE(removal.removed, QStringList{QStringLiteral("Chromium app launchers")});
        QCOMPARE(removal.failed,
                 QStringList{QStringLiteral("Chromium app launchers: %1 has changed since Speecher wrote it")
                                 .arg(changed)});
        QVERIFY(!QFile::exists(copy));
        QVERIFY(QFile::exists(changed));
        QCOMPARE(readFixtureFile(home + QStringLiteral("/applications/org.chromium.Chromium.desktop")), usersOwn);
    }

    // A launcher in the user's applications that is a symlink is theirs, even
    // one to a copy of Speecher's or to nothing: never written through or
    // deleted.
    void accessibleLaunchersLeaveSymlinksAlone()
    {
        QTemporaryDir root;
        QVERIFY(root.isValid());
        const QString home = root.filePath(QStringLiteral("home"));
        const QString other = root.filePath(QStringLiteral("other"));
        const QString system = root.filePath(QStringLiteral("system"));
        QVERIFY(writeFixtureFile(system + QStringLiteral("/applications/chromium.desktop"),
                                 "[Desktop Entry]\nName=Chromium\nExec=chromium %U\n"));
        QVERIFY(writeFixtureFile(system + QStringLiteral("/applications/chromium-browser.desktop"),
                                 "[Desktop Entry]\nName=Chromium\nExec=chromium-browser %U\n"));
        QString error;
        QVERIFY2(writeAccessibleLaunchers({other, system}, &error), qPrintable(error));
        const QString otherCopy = other + QStringLiteral("/applications/chromium.desktop");
        const QByteArray otherContents = readFixtureFile(otherCopy);
        const QString link = home + QStringLiteral("/applications/chromium.desktop");
        const QString dangling = home + QStringLiteral("/applications/chromium-browser.desktop");
        QVERIFY(QDir().mkpath(home + QStringLiteral("/applications")));
        QVERIFY(QFile::link(otherCopy, link));
        QVERIFY(QFile::link(root.filePath(QStringLiteral("missing.desktop")), dangling));
        QVERIFY(writeFixtureFile(system + QStringLiteral("/applications/chromium.desktop"),
                                 "[Desktop Entry]\nName=Chromium Web\nExec=chromium %U\n"));

        QVERIFY2(writeAccessibleLaunchers({home, system}, &error), qPrintable(error));
        DesktopIntegrationRemoval removal;
        removeAccessibleLaunchers(home, removal);

        QVERIFY(QFileInfo(link).isSymLink());
        QVERIFY(QFileInfo(dangling).isSymLink());
        QCOMPARE(readFixtureFile(otherCopy), otherContents);
        QVERIFY(!QFile::exists(root.filePath(QStringLiteral("missing.desktop"))));
        QCOMPARE(removal.absent, QStringList{QStringLiteral("Chromium app launchers")});
    }

    // Written again, Speecher's copies follow their entries, and a copy whose
    // entry is gone, or no longer starts a Chromium app, goes too; the user's
    // own launchers stay.
    void accessibleLaunchersFollowTheirEntries()
    {
        QTemporaryDir root;
        QVERIFY(root.isValid());
        const QString home = root.filePath(QStringLiteral("home"));
        const QString system = root.filePath(QStringLiteral("system"));
        QVERIFY(writeFixtureFile(system + QStringLiteral("/applications/chromium.desktop"),
                                 "[Desktop Entry]\nName=Chromium\nExec=chromium %U\n"));
        QVERIFY(writeFixtureFile(system + QStringLiteral("/applications/chromium-browser.desktop"),
                                 "[Desktop Entry]\nName=Chromium\nExec=chromium-browser %U\n"));
        QVERIFY(writeFixtureFile(system + QStringLiteral("/applications/web.desktop"),
                                 "[Desktop Entry]\nName=Web\nExec=chromium --app=https://example.org\n"));
        const QByteArray usersOwn = "[Desktop Entry]\nName=Mine\nExec=chromium --app=https://example.org\n";
        QVERIFY(writeFixtureFile(home + QStringLiteral("/applications/mine.desktop"), usersOwn));
        QString error;
        QVERIFY2(writeAccessibleLaunchers({home, system}, &error), qPrintable(error));

        QVERIFY(writeFixtureFile(system + QStringLiteral("/applications/chromium.desktop"),
                                 "[Desktop Entry]\nName=Chromium Web\nExec=chromium %U\n"));
        QVERIFY(QFile::remove(system + QStringLiteral("/applications/chromium-browser.desktop")));
        QVERIFY(QFile::exists(home + QStringLiteral("/applications/web.desktop")));
        QVERIFY(writeFixtureFile(system + QStringLiteral("/applications/web.desktop"),
                                 "[Desktop Entry]\nName=Web\nExec=firefox https://example.org\n"));
        QVERIFY2(writeAccessibleLaunchers({home, system}, &error), qPrintable(error));

        QVERIFY(readFixtureFile(home + QStringLiteral("/applications/chromium.desktop")).contains("Name=Chromium Web\n"));
        QVERIFY(!QFile::exists(home + QStringLiteral("/applications/chromium-browser.desktop")));
        QVERIFY(!QFile::exists(home + QStringLiteral("/applications/web.desktop")));
        QCOMPARE(readFixtureFile(home + QStringLiteral("/applications/mine.desktop")), usersOwn);
    }

    // A daemon started from a systemd user service may lack Flatpak's
    // export directory in its data directories; the copy of an app exported
    // there stays.
    void accessibleLaunchersKeepExportedApps()
    {
        QTemporaryDir root;
        QVERIFY(root.isValid());
        const QString home = root.filePath(QStringLiteral("home"));
        const QString exports = home + QStringLiteral("/flatpak/exports/share");
        QVERIFY(writeFixtureFile(exports + QStringLiteral("/applications/com.slack.Slack.desktop"),
                                 "[Desktop Entry]\nName=Slack\nExec=flatpak run com.slack.Slack\n"));
        QString error;
        QVERIFY2(writeAccessibleLaunchers({home, exports}, &error), qPrintable(error));
        const QString copy = home + QStringLiteral("/applications/com.slack.Slack.desktop");
        QVERIFY(QFile::exists(copy));

        QVERIFY2(writeAccessibleLaunchers(withAppExportDirs({home, root.filePath(QStringLiteral("system"))}), &error),
                 qPrintable(error));
        QVERIFY(QFile::exists(copy));
    }

    // Copies stay when a directory that may hold their entries can't be listed.
    void accessibleLaunchersStayWhileEntriesCannotBeListed()
    {
        QTemporaryDir root;
        QVERIFY(root.isValid());
        const QString home = root.filePath(QStringLiteral("home"));
        const QString system = root.filePath(QStringLiteral("system"));
        QVERIFY(writeFixtureFile(system + QStringLiteral("/applications/chromium.desktop"),
                                 "[Desktop Entry]\nName=Chromium\nExec=chromium %U\n"));
        QString error;
        QVERIFY2(writeAccessibleLaunchers({home, system}, &error), qPrintable(error));
        const QString applications = system + QStringLiteral("/applications");
        QVERIFY(QFile::setPermissions(applications, QFile::ExeOwner | QFile::ExeGroup | QFile::ExeOther));
        auto restore = qScopeGuard([&] {
            QFile::setPermissions(applications, QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner);
        });

        QVERIFY2(writeAccessibleLaunchers({home, system}, &error), qPrintable(error));
        QVERIFY(QFile::exists(home + QStringLiteral("/applications/chromium.desktop")));
    }

    // Stopping is offered while a file Speecher wrote for it is left, and not
    // for accessibility the user's own settings keep on.
    void stoppingAccessibilityFollowsSpeechersFiles()
    {
        const QString environment = QStandardPaths::writableLocation(QStandardPaths::GenericConfigLocation)
            + QStringLiteral("/environment.d/");
        const QString dataHome = QStandardPaths::writableLocation(QStandardPaths::GenericDataLocation);
        QTemporaryDir system;
        QVERIFY(system.isValid());
        const auto cleanUp = qScopeGuard([&] {
            QFile::remove(environment + QStringLiteral("50-mine.conf"));
            QFile::remove(environment + QStringLiteral("90-speecher-atspi.conf"));
            QFile::remove(dataHome + QStringLiteral("/applications/chromium.desktop"));
        });
        const auto platform = linuxComposition();
        QVERIFY(writeFixtureFile(environment + QStringLiteral("50-mine.conf"), "QT_LINUX_ACCESSIBILITY_ALWAYS_ON=1\n"));
        QVERIFY(!platform->canDisablePermanentAccessibility());

        QVERIFY(writeFixtureFile(system.filePath(QStringLiteral("applications/chromium.desktop")),
                                 "[Desktop Entry]\nName=Chromium\nExec=chromium %U\n"));
        QString error;
        QVERIFY2(writeAccessibleLaunchers({dataHome, system.path()}, &error), qPrintable(error));
        QVERIFY(platform->canDisablePermanentAccessibility());

        QVERIFY(QFile::remove(dataHome + QStringLiteral("/applications/chromium.desktop")));
        QVERIFY(writeFixtureFile(environment + QStringLiteral("90-speecher-atspi.conf"),
                                 "# Enable AT-SPI for Speecher target-aware desktop integration.\n"
                                 "QT_LINUX_ACCESSIBILITY_ALWAYS_ON=1\n"));
        QVERIFY(platform->canDisablePermanentAccessibility());
    }

    // Removal takes back the session-wide accessibility switch Speecher
    // turned on, but not a file someone has since added their own settings to.
    void removalDeletesSpeechersAccessibilitySettingOnly()
    {
        const QString path = QStandardPaths::writableLocation(QStandardPaths::GenericConfigLocation)
            + QStringLiteral("/environment.d/90-speecher-atspi.conf");
        const auto cleanUp = qScopeGuard([path] { QFile::remove(path); });
        QVERIFY(writeFixtureFile(path,
                                 "# Enable AT-SPI for Speecher target-aware desktop integration.\n"
                                 "QT_LINUX_ACCESSIBILITY_ALWAYS_ON=1\n"));
        DesktopIntegrationRemoval removal;
        atspi::removePermanentAccessibility(removal);
        QCOMPARE(removal.removed, QStringList{QStringLiteral("accessibility setting")});
        QVERIFY(!QFile::exists(path));

        QVERIFY(writeFixtureFile(path, "QT_LINUX_ACCESSIBILITY_ALWAYS_ON=1\nGTK_THEME=Adwaita\n"));
        removal = {};
        atspi::removePermanentAccessibility(removal);
        QVERIFY(removal.removed.isEmpty());
        QCOMPARE(removal.failed.size(), 1);
        QVERIFY(QFile::exists(path));
    }
};

SPEECHER_TEST_SUITE(desktop_integration, DesktopIntegrationTests)

#include "test_desktop_integration.moc"
