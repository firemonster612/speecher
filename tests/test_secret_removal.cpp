#include "common/test_prelude.h"
#include "common/fake_keyring.h"
#include "core/settings/SettingsKeys.h"
#ifdef Q_OS_LINUX
#include "app/ApplicationController.h"
#include "app/SpeecherRemoval.h"
#include "providers/BrowserSignIn.h"
#endif

#include <QDesktopServices>
#include <QScopeGuard>

using namespace speecher::test;

#ifdef Q_OS_LINUX
namespace {

// A removal of Speecher whose keyring and settings steps act on this store;
// the other steps find nothing to remove.
SpeecherRemoval::Steps removalSteps(SettingsStore &settings)
{
    SpeecherRemoval::Steps steps;
    steps.removeDesktopIntegration = [] { return DesktopIntegrationRemoval{}; };
    steps.removeShortcutRegistration = [](QString *) { return true; };
    steps.virtualKeyboardInstalled = [] { return false; };
    steps.keyHelperInstalled = [] { return false; };
    steps.deleteSecrets = [&settings](SpeecherRemoval::Steps::SecretsDeleted done) {
        settings.secrets()->deleteKeyringSecrets(std::move(done));
    };
    steps.settingsHideKeys = [&settings] { return !settings.secrets()->deletionMarkers().isEmpty(); };
    steps.deleteSettings = [&settings](QString *path) { return settings.deleteAll(path); };
    steps.deleteSettingsButMarkers = [&settings](QString *path) { return settings.deleteAllButDeletionMarkers(path); };
    return steps;
}

} // namespace
#endif

class SecretRemovalTests : public QObject {
    Q_OBJECT

public slots:
    void ignoreUrl(const QUrl &) {}

private slots:
    void init() { m_keyring = std::make_unique<FakeKeyring>(); }
    void cleanup() { m_keyring.reset(); }

    // Removing Speecher's secrets drops every save of them under way or
    // waiting its turn and refuses one asked for while it runs, so what it
    // deleted stays deleted. A removal asked for meanwhile finishes with it.
    // Each refusal is logged, as every refused save is.
    void removingSecretsDropsTheirSaves()
    {
        const auto speech = SecretStore::Secret::SpeechEndpointKey;
        SettingsStore settings;
        settings.raw().clear();
        SecretStore *secrets = settings.secrets();
        QSignalSpy finished(secrets, &SecretStore::saveFinished);
        for (int refusal = 0; refusal < 2; ++refusal) {
            QTest::ignoreMessage(QtWarningMsg, "Could not save speech-endpoint-key: Speecher's secrets are being removed");
        }
        secrets->saveSecret(speech, QStringLiteral("first-key"));
        secrets->saveSecret(speech, QStringLiteral("queued-key"));

        QList<bool> removals;
        secrets->deleteKeyringSecrets([&removals](bool deleted, const QString &) { removals.append(deleted); });
        secrets->deleteKeyringSecrets([&removals](bool deleted, const QString &) { removals.append(deleted); });
        secrets->saveSecret(speech, QStringLiteral("late-key"));

        // The removal settled the queued save, and the late one at once.
        QTRY_COMPARE(removals, (QList<bool>{true, true}));
        QCOMPARE(finished.count(), 2);
        QVERIFY(!finished.at(0).at(3).toBool());
        QVERIFY(!finished.at(1).at(3).toBool());
        QVERIFY(keyring().entries.isEmpty());
        compareInAnotherProcess(settings, speech, QString());
    }

    // A key Speecher no longer keeps is removed with the rest, and one the
    // keyring won't give up fails the removal.
    void removalTakesRetiredKeysToo()
    {
        SettingsStore settings;
        settings.raw().clear();
        settings.raw().setValue(SettingsKeys::SecretsInKeyring, QStringList{QStringLiteral("openai-api-key")});
        keyring().entries.insert(QStringLiteral("openai-api-key"), QStringLiteral("old-key"));
        keyring().refuseDeletes = true;
        QVERIFY(!removedSecrets(settings.secrets()));
        keyring().refuseDeletes = false;

        QVERIFY(removedSecrets(settings.secrets()));

        QVERIFY(keyring().entries.isEmpty());
    }

#ifdef Q_OS_LINUX
    // Finished in the browser afterwards, it would save a login again.
    void removalCancelsASignInUnderWay()
    {
        QDesktopServices::setUrlHandler(QStringLiteral("https"), this, "ignoreUrl");
        const auto restore = qScopeGuard([] { QDesktopServices::unsetUrlHandler(QStringLiteral("https")); });
        ApplicationController controller(true);
        BrowserSignIn *claude = BrowserSignIn::claude();
        claude->signIn();
        QVERIFY2(claude->signingIn(), qPrintable(claude->error()));

        QString error;
        QVERIFY2(SpeecherRemoval::onThisComputer(&controller)->deleteSettings(&error), qPrintable(error));

        QVERIFY(!claude->signingIn());
    }

    // Removal keeps the settings while the keyring keeps a key they hide, so
    // a clear the keyring refused stays hidden, for another process too. It
    // keeps nothing else: no other key the settings file holds, no other
    // setting.
    void removalKeepsOnlyWhatHidesAKey()
    {
        const auto speech = SecretStore::Secret::SpeechEndpointKey;
        const auto refinement = SecretStore::Secret::RefinementEndpointKey;
        SettingsStore settings;
        settings.raw().clear();
        SecretStore *secrets = settings.secrets();
        const auto kept = keepSettingsHere(settings);
        QVERIFY(savedSecret(secrets, speech, QStringLiteral("hidden-key")));
        keyring().refuseDeletes = true;
        QVERIFY(!savedSecret(secrets, speech, {}));
        keyring().refuseWrites = true;
        QVERIFY(savedSecret(secrets, refinement, QStringLiteral("plain-key")));
        settings.raw().setValue(SettingsKeys::VocabularyEntries, QStringLiteral("a term"));
        SpeecherRemoval removal(removalSteps(settings));
        QSignalSpy finished(&removal, &SpeecherRemoval::finished);

        removal.start(true);

        QTRY_COMPARE(finished.count(), 1);
        QCOMPARE(finished.first().first().value<RemovalReport>().steps.last().outcome,
                 RemovalStep::Outcome::KeptHidingKeys);
        QVERIFY(!settings.raw().contains(SettingsKeys::VocabularyEntries));
        compareInAnotherProcess(settings, speech, QString());
        compareInAnotherProcess(settings, refinement, QString());
    }

    // Removal deletes the settings an older Speecher left under its old app
    // id too, which the next start would import again, keys and all, and
    // their emptied folder, though QSettings can't write their file. When
    // they won't go, it says so, naming the current file too when that won't
    // keep only its markers, and keeps the next start from importing them:
    // either way, Speecher starting again reads none of their keys. Tried
    // again once they can go, removal deletes them (r382 Opus5).
    void removalLeavesNoOlderSettingsToImport_data()
    {
        QTest::addColumn<bool>("olderReadOnly");
        QTest::addColumn<QByteArray>("malformedLine");
        QTest::addColumn<bool>("olderStay");
        QTest::addColumn<bool>("currentStays");
        QTest::addColumn<bool>("folderHidden");
        QTest::newRow("deleted") << false << QByteArray() << false << false << false;
        QTest::newRow("read-only") << true << QByteArray() << false << false << false;
        QTest::newRow("malformed") << false << QByteArrayLiteral("[unterminated\n") << false << false << false;
        QTest::newRow("won't go") << false << QByteArray() << true << false << false;
        QTest::newRow("won't go, nor the current") << false << QByteArray() << true << true << false;
        QTest::newRow("folder can't be searched") << false << QByteArray() << true << false << true;
    }

    void removalLeavesNoOlderSettingsToImport()
    {
        QFETCH(bool, olderReadOnly);
        QFETCH(QByteArray, malformedLine);
        QFETCH(bool, olderStay);
        QFETCH(bool, currentStays);
        QFETCH(bool, folderHidden);
        const auto refinement = SecretStore::Secret::RefinementEndpointKey;
        SettingsStore settings;
        settings.raw().clear();
        settings.raw().setValue(SecretStore::settingsKey(refinement), QStringLiteral("key"));
        settings.raw().sync();
        const QString file = settings.raw().fileName();
        const auto kept = keepSettingsHere(settings);
        QString olderFile;
        {
            QSettings older(QSettings::defaultFormat(), QSettings::UserScope, QStringLiteral("local.speecher"),
                            SettingsKeys::application());
            older.setValue(SecretStore::settingsKey(refinement), QStringLiteral("older-key"));
            older.sync();
            olderFile = older.fileName();
        }
        QFile appended(olderFile);
        QVERIFY(appended.open(QIODevice::Append));
        appended.write(malformedLine);
        appended.close();
        const QString olderFolder = QFileInfo(olderFile).absolutePath();
        const QFileDevice::Permissions permissions = QFile::permissions(olderFolder);
        const QFileDevice::Permissions filePermissions = QFile::permissions(file);
        const auto restore = qScopeGuard([&] {
            QFile::setPermissions(olderFolder, permissions);
            QFile::setPermissions(file, filePermissions);
            QFile::remove(olderFile);
            QDir().rmdir(olderFolder);
        });
        if (olderReadOnly) {
            QVERIFY(QFile::setPermissions(olderFile, QFileDevice::ReadOwner));
        }
        if (olderStay) {
            QVERIFY(QFile::setPermissions(olderFolder, QFileDevice::ReadOwner
                                                           | (folderHidden ? QFileDevice::WriteOwner
                                                                           : QFileDevice::ExeOwner)));
        }
        if (currentStays) {
            QVERIFY(QFile::setPermissions(file, QFileDevice::ReadOwner));
        }
        SpeecherRemoval removal(removalSteps(settings));
        QSignalSpy finished(&removal, &SpeecherRemoval::finished);

        removal.start(true);

        QTRY_COMPARE(finished.count(), 1);
        const RemovalStep step = finished.first().first().value<RemovalReport>().steps.last();
        QCOMPARE(step.outcome, olderStay ? RemovalStep::Outcome::Failed : RemovalStep::Outcome::Removed);
        const QString error = currentStays ? olderFile + QStringLiteral(" or the one at ") + file : olderFile;
        QCOMPARE(step.error, olderStay ? error : QString());
        QCOMPARE(QFileInfo::exists(olderFolder), olderStay);
        if (!currentStays) {
            compareInAnotherProcess(settings, refinement, QString(), true);
        }
        if (!olderStay) {
            return;
        }
        QFile::setPermissions(olderFolder, permissions);
        QFile::setPermissions(file, filePermissions);
        SpeecherRemoval retry(removalSteps(settings));
        QSignalSpy retried(&retry, &SpeecherRemoval::finished);

        retry.start(true);

        QTRY_COMPARE(retried.count(), 1);
        QCOMPARE(retried.first().first().value<RemovalReport>().steps.last().outcome, RemovalStep::Outcome::Removed);
        QVERIFY(!QFileInfo::exists(olderFile));
        compareInAnotherProcess(settings, refinement, QString(), true);
    }
#endif

    // A build without QtKeychain can't see the keyring, so it never takes a
    // deletion marker away: the key it hides may still be there. With no
    // marker, removal has nothing to keep (r382 Sol4).
    void aBuildWithoutQtKeychainKeepsDeletionMarkers()
    {
#ifdef SPEECHER_WITH_QKEYCHAIN
        QSKIP("Needs a build without QtKeychain");
#else
        // Requests reach the build's own answer, which no keyring backs.
        m_keyring.reset();
        const QByteArray privateKeyringBefore = qgetenv("SPEECHER_TEST_PRIVATE_KEYRING");
        qputenv("SPEECHER_TEST_PRIVATE_KEYRING", "1");
        const auto restore = qScopeGuard([privateKeyringBefore] {
            qputenv("SPEECHER_TEST_PRIVATE_KEYRING", privateKeyringBefore);
        });
        const auto speech = SecretStore::Secret::SpeechEndpointKey;
        const auto refinement = SecretStore::Secret::RefinementEndpointKey;
        SettingsStore settings;
        settings.raw().clear();
        SecretStore *secrets = settings.secrets();
        settings.raw().setValue(SecretStore::settingsKey(speech) + QStringLiteral("PendingDeletion"), true);
        settings.raw().setValue(SecretStore::settingsKey(refinement) + QStringLiteral("PendingDeletion"), true);

        QVERIFY(!removedSecrets(secrets));
        QVERIFY(secrets->deletionPending(speech));
        QVERIFY(secrets->deletionPending(refinement));
        QVERIFY(!savedSecret(secrets, speech, {}));
        QVERIFY(!savedSecret(secrets, refinement, {}));
        QVERIFY(secrets->deletionPending(speech));
        QVERIFY(secrets->deletionPending(refinement));

        settings.raw().clear();
        QVERIFY(removedSecrets(secrets));
        QVERIFY(secrets->deletionMarkers().isEmpty());
#endif
    }

    // Settings deleted while a save waits on the keyring refuse it, though
    // the keyring took it. Once they are deleted, a save is refused before it
    // reaches the keyring or the settings file, so no key comes back, and an
    // edit says it saved nothing.
    void aSaveAfterTheSettingsAreDeletedIsRefused()
    {
        const auto refinement = SecretStore::Secret::RefinementEndpointKey;
        SettingsStore settings;
        settings.raw().clear();
        SecretStore *secrets = settings.secrets();
        const auto kept = keepSettingsHere(settings);
        keyring().hold = true;
        QSignalSpy finished(secrets, &SecretStore::saveFinished);
        secrets->saveSecret(refinement, QStringLiteral("interrupted-key"));

        QVERIFY(settings.deleteAll(nullptr));
        keyring().release();

        QTRY_COMPARE(finished.count(), 1);
        QVERIFY(!finished.first().at(3).toBool());
        QCOMPARE(secrets->lastError(), QStringLiteral("Speecher's settings were deleted"));
        keyring().entries.clear();
        QVERIFY(!savedSecret(secrets, refinement, QStringLiteral("late-key")));
        QVERIFY(!settings.edit([](AppSettings &draft) {
            draft.refinement.server.apiKey = QStringLiteral("late-key");
            return true;
        }));
        QVERIFY(keyring().entries.isEmpty());
        QCOMPARE(secrets->secret(refinement), QString());
    }

#ifndef Q_OS_WIN
    // Readers made after a deletion keep their files in a private folder of
    // the process's own. A link another user left at the name the folder once
    // had, in the shared temporary folder, is neither written through nor
    // emptied.
    void readersAfterADeletionUseAPrivateFolderOfTheirOwn()
    {
        QTemporaryDir linked;
        QFile linkedFile(linked.filePath(QStringLiteral("kept")));
        QVERIFY(linkedFile.open(QIODevice::WriteOnly));
        linkedFile.close();
        const QString oldName =
            QDir::temp().filePath(QStringLiteral("speecher-removed-%1").arg(QCoreApplication::applicationPid()));
        QVERIFY(QFile::link(linked.path(), oldName));
        const auto unlink = qScopeGuard([oldName] { QFile::remove(oldName); });
        {
            SettingsStore settings;
            const auto kept = keepSettingsHere(settings);
            QVERIFY(settings.deleteAll(nullptr));

            QDir home = QFileInfo(QSettings(QSettings::defaultFormat(), QSettings::UserScope,
                                            QString::fromLatin1(SettingsKeys::Organization),
                                            SettingsKeys::application())
                                      .fileName())
                            .absoluteDir();
            QVERIFY(home.cdUp());
            QVERIFY(!QFileInfo(home.path()).isSymLink());
            QCOMPARE((QFile::permissions(home.path()) & openToOthers).toInt(), 0);
        }

        QVERIFY(QFile::exists(linkedFile.fileName()));
    }
#endif

private:
    FakeKeyring &keyring() { return *m_keyring; }

    std::unique_ptr<FakeKeyring> m_keyring;
};

SPEECHER_TEST_SUITE(secret_removal, SecretRemovalTests)

#include "test_secret_removal.moc"
