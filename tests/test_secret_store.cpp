#include "common/test_prelude.h"
#include "common/fake_keyring.h"
#include "common/test_doubles.h"
#include "common/test_http.h"
#include "core/CloudSpeechServices.h"
#include "core/settings/SettingsKeys.h"
#include "frontend/quick/host/QuickAccounts.h"
#include "providers/EndpointSpeechTranscriber.h"

#include <QScopeGuard>

#include <optional>

#ifndef Q_OS_WIN
#include <sys/stat.h>
#include <unistd.h>
#endif

using namespace speecher::test;

class SecretStoreTests : public QObject {
    Q_OBJECT

private slots:
    void init() { m_keyring = std::make_unique<FakeKeyring>(); }
    void cleanup() { m_keyring.reset(); }

    // Keys land in the keyring and leave no copy in the settings file; a new
    // store reads them back, the startup prefetch without blocking, and
    // clearing them deletes the entries.
    void endpointKeysRoundTripThroughTheKeyring()
    {
        SettingsStore settings;
        settings.raw().clear();
        AppSettings draft = settings.snapshot();
        draft.speech.server.apiKey = QStringLiteral("speech-secret");
        draft.refinement.server.apiKey = QStringLiteral("refinement-secret");
        QSignalSpy finished(settings.secrets(), &SecretStore::saveFinished);
        settings.applySnapshot(draft);
        QTRY_COMPARE(finished.count(), 2);

        QCOMPARE(keyring().entries.value(QStringLiteral("speech-endpoint-key")), QStringLiteral("speech-secret"));
        QVERIFY(!settings.raw().contains(SettingsKeys::SpeechEndpointApiKey));
        QCOMPARE(readSecret(SettingsStore().secrets(), SecretStore::Secret::RefinementEndpointKey),
                 QStringLiteral("refinement-secret"));
        SettingsStore prefetched;
        prefetched.secrets()->prefetch();
        QTRY_COMPARE(prefetched.dictationSnapshot().speech.server.apiKey, QStringLiteral("speech-secret"));

        draft.speech.server.apiKey.clear();
        draft.refinement.server.apiKey.clear();
        settings.applySnapshot(draft);
        QTRY_VERIFY(keyring().entries.isEmpty());
        QTRY_VERIFY(!settings.raw().contains(SettingsKeys::SecretsInKeyring));
        QCOMPARE(SettingsStore().snapshot().speech.server.apiKey, QString());
    }

#ifndef Q_OS_WIN
    // A key no keyring takes goes to the settings file once the file and its
    // folder are the owner's alone, under a umask that opens new files to
    // everyone, and they stay so when the store writes its last changes as
    // it closes. The OpenAI key never falls back there.
    void aKeyNoKeyringTakesGoesToASettingsFileOfTheOwnersAlone()
    {
        keyring().refuseWrites = true;
        const mode_t umaskBefore = umask(0);
        const auto restoreUmask = qScopeGuard([umaskBefore] { umask(umaskBefore); });
        const auto proxy = SecretStore::Secret::CliproxyApiKey;
        QString file;
        {
            SettingsStore settings;
            settings.raw().clear();
            file = settings.raw().fileName();
            QFile::remove(file);
            QFile::setPermissions(QFileInfo(file).absolutePath(), openToOthers | QFile::ReadOwner
                                      | QFile::WriteOwner | QFile::ExeOwner);

            QVERIFY(savedSecret(settings.secrets(), proxy, QStringLiteral("file-key")));
            QVERIFY(!savedApiKey(settings.secrets(), QStringLiteral("api-key")));

            QCOMPARE(settings.raw().value(SecretStore::settingsKey(proxy)).toString(), QStringLiteral("file-key"));
            QVERIFY(!settings.raw().contains(SecretStore::settingsKey(SecretStore::Secret::OpenAiApiKey)));
            settings.raw().setValue(QStringLiteral("test/closing"), true);
        }
        QVERIFY(QSettings(file, QSettings::IniFormat).value(QStringLiteral("test/closing")).toBool());
        QCOMPARE((QFile::permissions(file) & openToOthers).toInt(), 0);
        QCOMPARE((QFile::permissions(QFileInfo(file).absolutePath()) & openToOthers).toInt(), 0);
    }

    // Migration copies the older settings' keys only into settings of the
    // owner's alone, under a umask that opens new files to everyone, and
    // closes the older file the keys came from too.
    void migratedKeysLandInSettingsOfTheOwnersAlone()
    {
        const mode_t umaskBefore = umask(0);
        const auto restoreUmask = qScopeGuard([umaskBefore] { umask(umaskBefore); });
        const QString key = SecretStore::settingsKey(SecretStore::Secret::CliproxyApiKey);
        QString file;
        {
            SettingsStore settings;
            settings.raw().clear();
            file = settings.raw().fileName();
        }
        QFile::remove(file);
        const QString folder = QFileInfo(file).absolutePath();
        QFile::setPermissions(folder, openToOthers | QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner);
        QString olderFile;
        {
            QSettings older(QSettings::defaultFormat(), QSettings::UserScope, QStringLiteral("local.speecher"),
                            SettingsKeys::application());
            older.setValue(key, QStringLiteral("older-key"));
            older.sync();
            olderFile = older.fileName();
        }
        const auto removeOlder = qScopeGuard([olderFile] {
            QFile::remove(olderFile);
            QDir().rmdir(QFileInfo(olderFile).absolutePath());
        });

        migrateSavedSettings();

        QCOMPARE(QSettings(file, QSettings::IniFormat).value(key).toString(), QStringLiteral("older-key"));
        for (const QString &path : {file, folder, olderFile, QFileInfo(olderFile).absolutePath()}) {
            QCOMPARE((QFile::permissions(path) & openToOthers).toInt(), 0);
        }
    }
#endif

#ifdef Q_OS_LINUX
    // Settings in a folder another user owns can't be made the owner's
    // alone, so nothing is made there for a key to go in.
    void settingsInAnotherUsersFolderAreNotMadePrivate()
    {
        if (getuid() == 0) {
            QSKIP("Root can change any folder");
        }
        const QSettings settings(QStringLiteral("/speecher-test.ini"), QSettings::IniFormat);
        QString error;

        QVERIFY(!makeSettingsPrivate(settings, &error));

        QVERIFY2(error.contains(QStringLiteral("can't be kept from other users")), qPrintable(error));
        QVERIFY(!QFile::exists(settings.fileName()));
    }
#endif

    // A save waiting behind a keyring-only save of the same key replaces the
    // whole request, so one that may fall back to the settings file does.
    void aQueuedSaveKeepsItsOwnFallback()
    {
        keyring().refuseWrites = true;
        const auto openAi = SecretStore::Secret::OpenAiApiKey;
        SettingsStore settings;
        settings.raw().clear();
        SecretStore *secrets = settings.secrets();

        QVERIFY(storedAfter(secrets, openAi, [&] {
            secrets->saveApiKey(QStringLiteral("new-key"));
            secrets->saveSecret(openAi, QStringLiteral("new-key"));
        }));

        QCOMPARE(settings.raw().value(SecretStore::settingsKey(openAi)).toString(), QStringLiteral("new-key"));
#ifdef SPEECHER_WITH_QKEYCHAIN
        QCOMPARE(secrets->status(), QStringLiteral("API key saved in Speecher's settings file, not in the keyring"));
#endif
    }

    // Saving an empty key clears it, whether or not this store read it.
    void anEmptySaveClearsAKeyNeverRead()
    {
        const auto proxy = SecretStore::Secret::CliproxyApiKey;
        SettingsStore saved;
        saved.raw().clear();
        QVERIFY(savedSecret(saved.secrets(), proxy, QStringLiteral("old-key")));

        SettingsStore reopened;
        QVERIFY(!reopened.secrets()->isSecretKnown(proxy));
        QVERIFY(savedSecret(reopened.secrets(), proxy, {}));

        QVERIFY(keyring().entries.isEmpty());
        QCOMPARE(readSecret(SettingsStore().secrets(), proxy), QString());
    }

    // A save asked for while another write of the same key waits on the
    // keyring waits its turn. The save asked for last is the one kept, by
    // this store, the prefetch and another process, whatever the cache held
    // then, and the only one saveFinished answers.
    void theLastSaveOfAKeyWins_data()
    {
        QTest::addColumn<QString>("before");
        QTest::addColumn<QString>("nested");
        QTest::addColumn<bool>("nestedRefused");
        QTest::newRow("newer-key") << QStringLiteral("old-key") << QStringLiteral("nested-key") << false;
        QTest::newRow("back-to-the-cached-key") << QStringLiteral("old-key") << QStringLiteral("old-key") << false;
        QTest::newRow("cleared-first-key") << QString() << QString() << false;
        // The first save reaches the keyring and the nested one is kept in
        // the settings file.
        QTest::newRow("nested-refused") << QString() << QStringLiteral("nested-key") << true;
    }

    void theLastSaveOfAKeyWins()
    {
        QFETCH(QString, before);
        QFETCH(QString, nested);
        QFETCH(bool, nestedRefused);
        const auto proxy = SecretStore::Secret::CliproxyApiKey;
        SettingsStore settings;
        settings.raw().clear();
        SecretStore *secrets = settings.secrets();
        if (before.isEmpty()) {
            QCOMPARE(secrets->secret(proxy), QString());
        } else {
            QVERIFY(savedSecret(secrets, proxy, before));
        }
        QSignalSpy finished(secrets, &SecretStore::saveFinished);

        secrets->saveSecret(proxy, QStringLiteral("outer-key"));
        keyring().refuseWrites = nestedRefused;
        secrets->saveSecret(proxy, nested);

        QCOMPARE(secrets->secret(proxy), nested);
        QTRY_COMPARE(finished.count(), 1);
        QCOMPARE(finished.first().at(2).toBool(), nested.isEmpty());
        QVERIFY(finished.first().at(3).toBool());
        QCOMPARE(secrets->secret(proxy), nested);
        SettingsStore prefetched;
        prefetched.secrets()->prefetch();
        QTRY_COMPARE(prefetched.secrets()->cachedSecret(proxy), nested);
        compareInAnotherProcess(settings, proxy, nested);
    }

    // A save or clear asked for while another write of the same key waits on
    // the keyring answers for both, and its refusal is what saveFinished
    // reports. The key keeps what storage held; a refused clear hides it
    // until a deletion goes through.
    void aRefusedQueuedSaveIsReported_data()
    {
        QTest::addColumn<SecretStore::Secret>("secret");
        QTest::addColumn<QString>("nested");
        QTest::addColumn<QString>("kept");
        QTest::newRow("api-key") << SecretStore::Secret::OpenAiApiKey << QStringLiteral("last-key")
                                 << QStringLiteral("old-key");
        QTest::newRow("clear") << SecretStore::Secret::CliproxyApiKey << QString() << QString();
    }

    void aRefusedQueuedSaveIsReported()
    {
        QFETCH(SecretStore::Secret, secret);
        QFETCH(QString, nested);
        QFETCH(QString, kept);
        SettingsStore settings;
        settings.raw().clear();
        SecretStore *secrets = settings.secrets();
        // As QuickAccounts saves it: the OpenAI key only to the keyring.
        const auto save = [secrets, secret](const QString &value) {
            secret == SecretStore::Secret::OpenAiApiKey ? secrets->saveApiKey(value) : secrets->saveSecret(secret, value);
        };
        QVERIFY(savedSecret(secrets, secret, QStringLiteral("old-key")));
        keyring().refuseWrites = true;
        keyring().refuseDeletes = true;
        QSignalSpy finished(secrets, &SecretStore::saveFinished);

        save(QStringLiteral("middle-key"));
        save(nested);

        QTRY_COMPARE(finished.count(), 1);
        QCOMPARE(finished.first().at(2).toBool(), nested.isEmpty());
        QVERIFY(!finished.first().at(3).toBool());
        QCOMPARE(secrets->secret(secret), kept);
        QCOMPARE(readSecret(SettingsStore().secrets(), secret), kept);
        compareInAnotherProcess(settings, secret, kept);
    }

    // A clear asked for while another clear of the same key is under way
    // isn't misled by the marker that one put in: a key the settings file
    // alone keeps is cleared with no keyring, twice (r382 Opus7).
    void twoClearsOfAKeyOnlyTheSettingsFileKeepsGoThrough()
    {
        const auto proxy = SecretStore::Secret::CliproxyApiKey;
        SettingsStore settings;
        settings.raw().clear();
        SecretStore *secrets = settings.secrets();
        keyring().refuseWrites = true;
        QVERIFY(savedSecret(secrets, proxy, QStringLiteral("file-key")));
        QSignalSpy finished(secrets, &SecretStore::saveFinished);

        secrets->saveSecret(proxy, {});
        const quint64 last = secrets->saveSecret(proxy, {});

        QTRY_VERIFY(!finished.isEmpty() && finished.last().at(1).toULongLong() == last);
        for (const QList<QVariant> &answer : finished) {
            QVERIFY(answer.at(3).toBool());
        }
        QVERIFY(!secrets->deletionPending(proxy));
        QCOMPARE(readSecret(SettingsStore().secrets(), proxy), QString());
    }

    // A saveFinished handler's saves wait their turn behind the one it
    // started first, and the newest is the one kept and answered as stored
    // (r382 Sol 2).
    void savesFromASaveFinishedHandlerWaitTheirTurn()
    {
        const auto key = SecretStore::Secret::RefinementEndpointKey;
        SettingsStore settings;
        settings.raw().clear();
        SecretStore *secrets = settings.secrets();
        quint64 last = 0;
        QMap<quint64, bool> answers;
        QObject handler;
        connect(secrets, &SecretStore::saveFinished, &handler,
                [&](SecretStore::Secret secret, quint64 request, bool, bool stored) {
            if (secret != key) {
                return;
            }
            answers.insert(request, stored);
            if (last == 0) {
                // The first needs no keyring, storage holding it already.
                secrets->saveSecret(key, QStringLiteral("initial"));
                last = secrets->saveSecret(key, QStringLiteral("last"));
            }
        });

        secrets->saveSecret(key, QStringLiteral("initial"));

        QTRY_VERIFY(last != 0 && answers.contains(last));
        QVERIFY(answers.value(last));
        QCOMPARE(secrets->cachedSecret(key), QStringLiteral("last"));
        QCOMPARE(readSecret(SettingsStore().secrets(), key), QStringLiteral("last"));
    }

    // Quitting Speecher waits for a key save the keyring hasn't answered
    // yet, so the key is what the next start reads (r382 Sol 3).
    void quittingWaitsForAKeySaveToSettle()
    {
        const auto proxy = SecretStore::Secret::CliproxyApiKey;
        SettingsStore().raw().clear();
        ApplicationController controller(true);
        SecretStore *secrets = controller.settings()->secrets();
        QSignalSpy quit(&controller, &ApplicationController::quitRequested);
        keyring().hold = true;

        secrets->saveSecret(proxy, QStringLiteral("queued-key"));
        controller.quitApplication();
        QCoreApplication::processEvents();

        QCOMPARE(quit.count(), 0);
        keyring().release();
        QTRY_COMPARE(quit.count(), 1);
        QCOMPARE(readSecret(SettingsStore().secrets(), proxy), QStringLiteral("queued-key"));
    }

    // A read that waits on the keyring gets what the keyring held when it
    // asked. A save made meanwhile is newer: every read from then on returns
    // that, and the read's answer is dropped.
    void aSaveDuringAKeyringReadIsKept_data()
    {
        QTest::addColumn<QString>("nested");
        QTest::addColumn<bool>("writeRefused");
        QTest::newRow("replaced") << QStringLiteral("new-key") << false;
        QTest::newRow("replaced-in-the-settings-file") << QStringLiteral("new-key") << true;
        QTest::newRow("cleared") << QString() << false;
    }

    void aSaveDuringAKeyringReadIsKept()
    {
        QFETCH(QString, nested);
        QFETCH(bool, writeRefused);
        const auto proxy = SecretStore::Secret::CliproxyApiKey;
        {
            SettingsStore saved;
            saved.raw().clear();
            QVERIFY(savedSecret(saved.secrets(), proxy, QStringLiteral("old-key")));
        }
        SettingsStore settings;
        SecretStore *secrets = settings.secrets();
        keyring().hold = true;
        QCOMPARE(secrets->secret(proxy), QString());
        QVERIFY(!secrets->isSecretKnown(proxy));
        keyring().refuseWrites = writeRefused;
        QSignalSpy finished(secrets, &SecretStore::saveFinished);

        secrets->saveSecret(proxy, nested);
        keyring().release();

        QTRY_COMPARE(finished.count(), 1);
        QCOMPARE(secrets->cachedSecret(proxy), nested);
        QCOMPARE(readSecret(SettingsStore().secrets(), proxy), nested);
    }

    // A deletion marker that comes while a worker waits on the keyring hides
    // the key the keyring answers with, as removal's marker does from a
    // worker that opened the settings before it (r382 Sol5).
    void aMarkerDuringAWorkersKeyringReadHidesTheKey()
    {
        const auto openAi = SecretStore::Secret::OpenAiApiKey;
        SettingsStore settings;
        settings.raw().clear();
        QVERIFY(savedApiKey(settings.secrets(), QStringLiteral("hidden-key")));
        keyring().hold = true;
        QString read = QStringLiteral("unread");
        std::unique_ptr<QThread> worker(QThread::create([&read] { read = SettingsStore().secrets()->apiKey(); }));

        worker->start();
        QTRY_COMPARE(keyring().requests, 2);
        settings.raw().setValue(SecretStore::settingsKey(openAi) + QStringLiteral("PendingDeletion"), true);
        keyring().release();

        QTRY_VERIFY(worker->isFinished());
        QCOMPARE(read, QString());
    }

    // A clear the keyring refuses leaves a deletion marker that hides the
    // key, from a new store and another process too, and keeps its own
    // reason whatever a saveFinished handler saves then. The next start
    // deletes the entry and the marker goes.
    void aRefusedClearHidesTheKeyUntilADeletionGoesThrough()
    {
        const auto proxy = SecretStore::Secret::CliproxyApiKey;
        const auto speech = SecretStore::Secret::SpeechEndpointKey;
        {
            SettingsStore settings;
            settings.raw().clear();
            SecretStore *secrets = settings.secrets();
            QVERIFY(savedSecret(secrets, proxy, QStringLiteral("old-key")));
            keyring().refuseDeletes = true;
            QString reason;
            QObject handler;
            connect(secrets, &SecretStore::saveFinished, &handler, [&reason, secrets](SecretStore::Secret secret) {
                if (secret == proxy) {
                    reason = secrets->lastError();
                    secrets->saveSecret(speech, QStringLiteral("speech-key"));
                }
            });

            QVERIFY(!savedSecret(secrets, proxy, {}));

            QCOMPARE(reason, QStringLiteral("Keyring deletion denied"));
            QVERIFY(secrets->deletionPending(proxy));
            QCOMPARE(secrets->secret(proxy), QString());
            QCOMPARE(readSecret(SettingsStore().secrets(), proxy), QString());
            compareInAnotherProcess(settings, proxy, QString());
        }
        keyring().refuseDeletes = false;

        ApplicationController controller(true);

        QTRY_VERIFY(!controller.settings()->secrets()->deletionPending(proxy));
        QVERIFY(!keyring().entries.contains(QStringLiteral("cliproxy-api-key")));
    }

    // A wallet that first asks the person to create or unlock it takes the
    // key long after the store stopped waiting: the settings file keeps the
    // key meanwhile, and gives it up once the keyring has it. A key cleared
    // meanwhile leaves the keyring too, and only the last write counts.
    void aKeyTheKeyringTakesAfterItsTimeoutLeavesTheSettingsFile_data()
    {
        QTest::addColumn<QString>("meanwhile");
        QTest::addColumn<QString>("kept");
        QTest::newRow("nothing else") << QString() << QStringLiteral("late-key");
        QTest::newRow("cleared meanwhile") << QStringLiteral("clear") << QString();
        // Its write waits behind the first one's, and times out as well.
        QTest::newRow("saved again meanwhile") << QStringLiteral("save") << QStringLiteral("newer-key");
    }

    void aKeyTheKeyringTakesAfterItsTimeoutLeavesTheSettingsFile()
    {
        QFETCH(QString, meanwhile);
        QFETCH(QString, kept);
        const auto secret = SecretStore::Secret::CliproxyApiKey;
        SettingsStore settings;
        settings.raw().clear();
        keyring().hold = true;
        QTest::ignoreMessage(QtWarningMsg, QRegularExpression(QStringLiteral("keeping cliproxy-api-key in the settings file")));

        QVERIFY(savedSecret(settings.secrets(), secret, QStringLiteral("late-key")));
        if (meanwhile == QStringLiteral("save")) {
            QVERIFY(savedSecret(settings.secrets(), secret, QStringLiteral("newer-key")));
        }
        if (meanwhile == QStringLiteral("clear")) {
            QVERIFY(savedSecret(settings.secrets(), secret, {}));
        }
        keyring().release();

        QTRY_COMPARE(keyring().entries.value(QStringLiteral("cliproxy-api-key")), kept);
        QVERIFY(!settings.raw().contains(SecretStore::settingsKey(secret)));
        QCOMPARE(settings.raw().value(SettingsKeys::SecretsInKeyring).toStringList(),
                 kept.isEmpty() ? QStringList() : QStringList{QStringLiteral("cliproxy-api-key")});
        QCOMPARE(readSecret(SettingsStore().secrets(), secret), kept);
    }

#ifndef Q_OS_WIN
    // A save is stored once the settings file saved what it changed, judged
    // by that save alone: not while the file won't save, however often the
    // save is retried, nor because QSettings found a malformed line when it
    // read the file. A save that changes nothing in the file needs no save.
    void aSaveIsStoredOnceTheSettingsFileSavesIt_data()
    {
        QTest::addColumn<QByteArray>("malformedLine");
        QTest::newRow("well-formed") << QByteArray();
        QTest::newRow("malformed") << QByteArrayLiteral("[unterminated\n");
    }

    void aSaveIsStoredOnceTheSettingsFileSavesIt()
    {
        QFETCH(QByteArray, malformedLine);
        const auto proxy = SecretStore::Secret::CliproxyApiKey;
        QString file;
        {
            SettingsStore saved;
            saved.raw().clear();
            saved.raw().setValue(SecretStore::settingsKey(proxy), QStringLiteral("old-key"));
            saved.raw().sync();
            file = saved.raw().fileName();
        }
        QFile appended(file);
        QVERIFY(appended.open(QIODevice::Append));
        appended.write(malformedLine);
        appended.close();
        SettingsStore settings;
        SecretStore *secrets = settings.secrets();
        const QFileDevice::Permissions permissions = QFile::permissions(file);
        const auto restore = qScopeGuard([&] { QFile::setPermissions(file, permissions); });
        QVERIFY(QFile::setPermissions(file, QFileDevice::ReadOwner));

        QVERIFY(!savedSecret(secrets, proxy, QStringLiteral("new-key")));
        // The retry finds the key written and only the file left to save, so
        // it writes the key no second time.
        const int requests = keyring().requests;
        QVERIFY(!savedSecret(secrets, proxy, QStringLiteral("new-key")));
        QCOMPARE(keyring().requests, requests);
        compareInAnotherProcess(settings, proxy, QStringLiteral("old-key"));
        // Clearing a key never saved changes nothing, nor does a key the
        // settings file never keeps.
        QVERIFY(savedSecret(secrets, SecretStore::Secret::SpeechEndpointKey, {}));
        QVERIFY(savedApiKey(secrets, QStringLiteral("api-key")));

        QVERIFY(QFile::setPermissions(file, permissions));
        QVERIFY(savedSecret(secrets, proxy, QStringLiteral("new-key")));
        compareInAnotherProcess(settings, proxy, QStringLiteral("new-key"));
    }

    // A save that leaves the settings file saying what its disk copy says is
    // stored though the file can't be saved, and leaves nothing for a later
    // edit to report. Here a refused removal's marker comes and goes before
    // reaching the disk (r389 Sol).
    void aSaveTheSettingsFileAlreadyHoldsIsStored()
    {
        const auto openAi = SecretStore::Secret::OpenAiApiKey;
        SettingsStore settings;
        settings.raw().clear();
        SecretStore *secrets = settings.secrets();
        const QString file = settings.raw().fileName();
        QVERIFY(savedSecret(secrets, openAi, QStringLiteral("alpha")));
        const QFileDevice::Permissions permissions = QFile::permissions(file);
        const auto restore = qScopeGuard([&] { QFile::setPermissions(file, permissions); });
        keyring().refuseDeletes = true;
        QVERIFY(QFile::setPermissions(file, QFileDevice::ReadOwner));
        QVERIFY(!removedSecrets(secrets));
        QVERIFY(secrets->deletionPending(openAi));
        keyring().refuseDeletes = false;

        QVERIFY(savedSecret(secrets, openAi, QStringLiteral("alpha")));

        QVERIFY(QFile::setPermissions(file, permissions));
        QSignalSpy finished(secrets, &SecretStore::saveFinished);
        secrets->saveSecrets({});
        QCOMPARE(finished.count(), 0);
        compareInAnotherProcess(settings, openAi, QStringLiteral("alpha"));
    }

    // A save of the settings file stores every change made before it,
    // whoever saves it, so a key whose own save the file refused is stored
    // once another save went through, though the file won't save a later
    // change.
    void aSaveOfTheSettingsFileStoresEveryEarlierChange_data()
    {
        QTest::addColumn<bool>("byAnotherKey");
        QTest::newRow("another key's save") << true;
        QTest::newRow("the settings' own save") << false;
    }

    void aSaveOfTheSettingsFileStoresEveryEarlierChange()
    {
        QFETCH(bool, byAnotherKey);
        const auto proxy = SecretStore::Secret::CliproxyApiKey;
        const auto speech = SecretStore::Secret::SpeechEndpointKey;
        SettingsStore settings;
        settings.raw().clear();
        settings.raw().setValue(SettingsKeys::VocabularyEntries, QStringLiteral("a term"));
        settings.raw().sync();
        SecretStore *secrets = settings.secrets();
        const QString file = settings.raw().fileName();
        const QFileDevice::Permissions permissions = QFile::permissions(file);
        const auto restore = qScopeGuard([&] { QFile::setPermissions(file, permissions); });
        QVERIFY(QFile::setPermissions(file, QFileDevice::ReadOwner));
        QVERIFY(!savedSecret(secrets, proxy, QStringLiteral("proxy-key")));
        QVERIFY(QFile::setPermissions(file, permissions));
        if (byAnotherKey) {
            QVERIFY(savedSecret(secrets, speech, QStringLiteral("speech-key")));
        } else {
            settings.raw().sync();
        }
        QVERIFY(QFile::setPermissions(file, QFileDevice::ReadOwner));
        settings.raw().setValue(SettingsKeys::VocabularyEntries, QStringLiteral("another term"));

        QVERIFY(savedSecret(secrets, proxy, QStringLiteral("proxy-key")));

        compareInAnotherProcess(settings, proxy, QStringLiteral("proxy-key"));
    }
#endif

    // A draft made while the keyring couldn't be read leaves the key the
    // keyring gives later in place.
    void unreadDraftSurvivesPrefetchCompletion()
    {
        const auto proxy = SecretStore::Secret::CliproxyApiKey;
        SettingsStore saved;
        saved.raw().clear();
        QVERIFY(savedSecret(saved.secrets(), proxy, QStringLiteral("keep-me")));
        SettingsStore settings;
        keyring().refuseReads = true;
        const AppSettings draft = settings.snapshot();
        QTRY_VERIFY(!settings.secrets()->readFailure(proxy).isEmpty());
        keyring().refuseReads = false;
        QVERIFY(draft.accounts.cliproxyApiKey.isEmpty());

        settings.secrets()->prefetch();
        QTRY_COMPARE(settings.secrets()->cachedSecret(proxy), QStringLiteral("keep-me"));
        settings.applySnapshot(draft);

        QCOMPARE(readSecret(SettingsStore().secrets(), proxy), QStringLiteral("keep-me"));
    }

    // Each provider's key is read on the worker when that provider is tried,
    // and one that can't be read fails only that provider: a refiner's never
    // stops dictation from starting.
    void dictationResolvesOnlySelectedSecretsOffThread_data()
    {
        QTest::addColumn<QString>("refiner");
        QTest::addColumn<QString>("speechProvider");
        QTest::addColumn<bool>("remote");
        QTest::addColumn<QString>("unavailable");
        const QString speech = QStringLiteral("speech");
        const QString refinement = QStringLiteral("refinement");
        QTest::newRow("openai-proxy") << QStringLiteral("openai") << QStringLiteral("claude") << true << refinement;
        QTest::newRow("anthropic-proxy") << QStringLiteral("anthropic") << QStringLiteral("claude") << true << refinement;
        QTest::newRow("inherited-proxy-key") << QStringLiteral("endpoint-inherited") << QStringLiteral("claude") << true << refinement;
        QTest::newRow("speech-endpoint") << QStringLiteral("none") << QStringLiteral("endpoint") << true << speech;
        QTest::newRow("none-inactive-proxy") << QStringLiteral("none") << QStringLiteral("claude") << true << QString();
        QTest::newRow("local-inactive-proxy") << QStringLiteral("local") << QStringLiteral("claude") << true << QString();
        QTest::newRow("local-account-files") << QStringLiteral("openai") << QStringLiteral("claude") << false << QString();
    }

    void dictationResolvesOnlySelectedSecretsOffThread()
    {
        QFETCH(QString, refiner);
        QFETCH(QString, speechProvider);
        QFETCH(bool, remote);
        QFETCH(QString, unavailable);
        {
            SettingsStore reset;
            reset.raw().clear();
        }
        SettingsStore settings;
        settings.raw().setValue(SettingsKeys::SecretsInKeyring,
            QStringList{QStringLiteral("cliproxy-api-key"), QStringLiteral("speech-endpoint-key")});
        settings.edit([&](AppSettings &draft) {
            const QString service = refiner == QStringLiteral("endpoint-inherited") ? QStringLiteral("endpoint") : refiner;
            draft.refinement.enabled = service != kNoRefinementProvider;
            draft.refinement.services.order = {service};
            draft.speech.services.order = {speechProvider};
            draft.accounts.openAiAuthMode = OpenAiAuthMode::Cliproxy;
            draft.accounts.anthropicAuthMode = AnthropicAuthMode::Cliproxy;
            draft.accounts.cliproxyBaseUrl = remote ? QStringLiteral("http://proxy.example:8317") : QString();
            return true;
        });
        // Inherited: a server without a key of its own, on the proxy's server.
        settings.raw().setValue(SettingsKeys::RefinementEndpointBaseUrl, QStringLiteral("http://proxy.example:8317/v1"));
        settings.raw().setValue(SettingsKeys::SpeechEndpointBaseUrl, QStringLiteral("http://speech.example"));
        settings.raw().sync();
        keyring().refuseReads = true;
        FakeAudioInput audio;
        FakeMediaController media;
        FakeDelivery delivery;
        ProviderRegistry registry;
        FakeSpeechTranscriber *speech = nullptr;
        registerFakeSpeechProvider(registry, &speech, QStringLiteral("claude"));
        registry.registerSpeechProvider({QStringLiteral("endpoint"), QStringLiteral("Endpoint")},
            [](QObject *parent) { return new EndpointSpeechTranscriber(parent); });
        FakeRefiner *fakeRefiner = nullptr;
        registerFakeRefiner(registry, &fakeRefiner,
                            refiner == QStringLiteral("endpoint-inherited") ? QStringLiteral("endpoint") : refiner);
        DictationSession session(&settings, &audio, &media, &delivery, &registry);
        session.startListening();
        QVERIFY(settings.secrets()->lastError().isEmpty());
        if (unavailable == QStringLiteral("refinement")) {
            QTRY_COMPARE(session.state(), DictationState::Listening);
            speech->emitFinalText(QStringLiteral("spoken words"));
            session.stopListening();
            // The read runs on the worker while the session waits in Refining.
            QTRY_COMPARE(session.state(), DictationState::Refining);
            QTRY_COMPARE(delivery.calls, 1);
            QCOMPARE(delivery.lastText, QStringLiteral("spoken words"));
            QVERIFY2(session.lastMessage().startsWith(QStringLiteral("Used raw transcript")),
                     qPrintable(session.lastMessage()));
            QCOMPARE(fakeRefiner->prepareCalls, 0);
            // No read ran on the GUI thread, where its failure would show.
            QVERIFY(settings.secrets()->lastError().isEmpty());
        } else if (unavailable == QStringLiteral("speech")) {
            // The GUI thread goes on handling events while the worker reads:
            // a call queued now runs before the read's answer arrives.
            QCOMPARE(session.state(), DictationState::Starting);
            std::optional<DictationState> stateWhileReading;
            QMetaObject::invokeMethod(this, [&] { stateWhileReading = session.state(); },
                                      Qt::QueuedConnection);
            // The person may talk whatever the read says.
            QTRY_COMPARE(session.state(), DictationState::Listening);
            QCOMPARE(stateWhileReading, std::optional(DictationState::Starting));
            session.stopListening();
            QTRY_COMPARE(session.state(), DictationState::Error);
            QVERIFY2(session.lastMessage().contains(QStringLiteral("keyring unavailable")),
                     qPrintable(session.lastMessage()));
            QVERIFY2(session.lastMessage().contains(QStringLiteral("timed out")),
                     qPrintable(session.lastMessage()));
            QVERIFY(!session.lastMessage().contains(QStringLiteral("not set")));
        } else {
            QTRY_COMPARE(session.state(), DictationState::Listening);
        }
        session.cancelForShutdown();
    }

    // Dictation starts without waiting on the GUI thread for a key the
    // keyring answers late, and sends that key once the worker has it.
    void dictationUsesTheKeyResolvedDuringStartup()
    {
        FakeServer server;
        server.route("POST /v1/audio/transcriptions",
                     httpResponse("200 OK", "application/json", "{\"text\":\"Hello\"}"));
        {
            SettingsStore saved;
            saved.raw().clear();
            saved.edit([](AppSettings &draft) {
                draft.speech.services.order = {QStringLiteral("endpoint")};
                draft.refinement.enabled = false;
                return true;
            });
            saved.raw().setValue(SettingsKeys::SpeechEndpointBaseUrl, server.origin());
            QVERIFY(savedSecret(saved.secrets(), SecretStore::Secret::SpeechEndpointKey, QStringLiteral("speech-key")));
            saved.raw().sync();
        }
        SettingsStore settings;
        keyring().hold = true;
        const int requestsBefore = keyring().requests;
        FakeAudioInput audio;
        FakeMediaController media;
        FakeDelivery delivery;
        ProviderRegistry registry;
        registry.registerSpeechProvider({QStringLiteral("endpoint"), QStringLiteral("Endpoint")},
            [](QObject *parent) { return new EndpointSpeechTranscriber(parent); });
        DictationSession session(&settings, &audio, &media, &delivery, &registry);

        session.startListening();
        QTRY_VERIFY(keyring().requests > requestsBefore);
        QTRY_COMPARE(session.state(), DictationState::Listening);
        audio.pushAudio(QByteArray(640, '\0'));
        session.stopListening();
        keyring().release();
        QTRY_COMPARE(delivery.calls, 1);
        QCOMPARE(delivery.lastText, QStringLiteral("Hello"));
        QCOMPARE(server.requests.size(), 1);
        QVERIFY(headersOf(server.requests.first()).contains("authorization: bearer speech-key"));
        session.cancelForShutdown();
    }

    // The settings window's snapshot reads a saved key for an endpoint that
    // is not selected; dictation start does not read that key; and when
    // the keyring does not answer, switching to the endpoint and saving the
    // empty field keeps the stored key.
    void onlyTheSettingsSnapshotReadsUnselectedKeys()
    {
        {
            SettingsStore settings;
            settings.raw().clear();
            // As SecretStore records a key it wrote to the keyring.
            settings.raw().setValue(SettingsKeys::SecretsInKeyring,
                                    QStringList{QStringLiteral("speech-endpoint-key")});
            settings.raw().sync();
        }
        keyring().refuseReads = true;

        SettingsStore settings;
        QVERIFY(settings.dictationSnapshot().speech.services.main() != QStringLiteral("endpoint"));
        settings.dictationSnapshot();
        QVERIFY2(settings.secrets()->lastError().isEmpty(), qPrintable(settings.secrets()->lastError()));

        AppSettings draft = settings.snapshot();
        QTRY_VERIFY(settings.secrets()->lastError().contains(QStringLiteral("timed out")));
        QCOMPARE(draft.speech.server.apiKey, QString());

        draft.speech.services.order = {QStringLiteral("endpoint")};
        draft.speech.server.baseUrl = QStringLiteral("http://whisper.local:8080");
        settings.applySnapshot(draft);
        QCOMPARE(settings.dictationSnapshot().speech.services.main(), QStringLiteral("endpoint"));
        QCOMPARE(settings.raw().value(SettingsKeys::SecretsInKeyring).toStringList(),
                 QStringList{QStringLiteral("speech-endpoint-key")});
        QVERIFY(!settings.raw().contains(SettingsKeys::SpeechEndpointApiKey));
    }

    void constructingSettingsDoesNotTouchTheKeyring()
    {
        const QString pendingDeletion = SettingsKeys::RefinementEndpointApiKey + QStringLiteral("PendingDeletion");
        {
            SettingsStore settings;
            settings.raw().clear();
            settings.raw().setValue(SettingsKeys::CliproxyApiKey, QStringLiteral("legacy-proxy-key"));
            settings.raw().setValue(pendingDeletion, true);
            settings.raw().sync();
        }

        SettingsStore settings;

        QCOMPARE(keyring().requests, 0);
        QCOMPARE(settings.raw().value(SettingsKeys::CliproxyApiKey).toString(), QStringLiteral("legacy-proxy-key"));
        QVERIFY(settings.raw().value(pendingDeletion).toBool());
        QVERIFY(!settings.raw().contains(SettingsKeys::SecretsInKeyring));
    }

    // Existing CLI Proxy API users keep their key: it moves from the settings
    // file to the keyring on controller startup when a keyring takes it, and
    // stays in the file when none does.
    void cliproxyKeyMigratesOutOfTheSettingsFile_data()
    {
        QTest::addColumn<bool>("taken");
        QTest::newRow("keyring takes it") << true;
        QTest::newRow("keyring refuses it") << false;
    }

    void cliproxyKeyMigratesOutOfTheSettingsFile()
    {
        QFETCH(bool, taken);
        {
            SettingsStore settings;
            settings.raw().clear();
            settings.raw().setValue(SettingsKeys::CliproxyBaseUrl, QStringLiteral("http://proxy.example:8317"));
            settings.raw().setValue(SettingsKeys::CliproxyApiKey, QStringLiteral(" legacy-proxy-key "));
            settings.raw().sync();
        }
        keyring().refuseWrites = !taken;

        ApplicationController controller(true);

        SettingsStore &settings = *controller.settings();
        QCOMPARE(settings.secrets()->secret(SecretStore::Secret::CliproxyApiKey), QStringLiteral("legacy-proxy-key"));
        QCOMPARE(settings.snapshot().accounts.cliproxyApiKey, QStringLiteral("legacy-proxy-key"));
        QVERIFY(writesSettle(settings.secrets()));
        QCOMPARE(settings.raw().contains(SettingsKeys::CliproxyApiKey), !taken);
        QCOMPARE(keyring().entries.value(QStringLiteral("cliproxy-api-key")),
                 taken ? QStringLiteral("legacy-proxy-key") : QString());
    }

    // A cloud key saved before the keyring has answered for the other
    // services' keys waits for that answer, saving meanwhile, then is saved
    // beside them. A keyring that fails the read fails the save, which
    // would otherwise drop the keys it may hold.
    void aCloudKeySavedBeforeTheKeyringAnswersIsSavedOnceItDoes_data()
    {
        QTest::addColumn<bool>("answers");
        QTest::newRow("the keyring answers") << true;
        QTest::newRow("the read fails") << false;
    }

    void aCloudKeySavedBeforeTheKeyringAnswersIsSavedOnceItDoes()
    {
        QFETCH(bool, answers);
        const auto keys = SecretStore::Secret::CloudSpeechKeys;
        const QString groq = QStringLiteral("groq");
        {
            SettingsStore saved;
            saved.raw().clear();
            QVERIFY(storedAfter(saved.secrets(), keys,
                                [&] { saved.secrets()->saveCloudSpeechKey(QStringLiteral("deepgram"), QStringLiteral("dg_1")); }));
        }
        keyring().hold = true;
        keyring().refuseReads = !answers;
        ApplicationController controller(true);
        QuickAccounts accounts(&controller);
        QSignalSpy settled(&accounts, &QuickAccounts::cloudKeySettled);

        accounts.saveCloudKey(groq, QStringLiteral("gsk_1"));

        QCOMPARE(accounts.cloudKeysSaving(), QStringList{groq});
        QVERIFY(accounts.cloudKeyErrors().isEmpty());
        keyring().release();
        QTRY_VERIFY(accounts.cloudKeysSaving().isEmpty());
        if (!answers) {
            const QVariantMap error = accounts.cloudKeyErrors().value(groq).toMap();
            QCOMPARE(error.value(QStringLiteral("action")).toString(), QStringLiteral("save"));
            QVERIFY2(error.value(QStringLiteral("reason")).toString().startsWith(QStringLiteral("Desktop keyring unavailable")),
                     qPrintable(error.value(QStringLiteral("reason")).toString()));
            return;
        }
        QTRY_COMPARE(settled.size(), 1);
        QCOMPARE(settled.first().first().toString(), groq);
        QCOMPARE(parseCloudSpeechKeys(keyring().entries.value(QStringLiteral("cloud-speech-keys"))),
                 (QMap<QString, QString>{{"deepgram", "dg_1"}, {groq, "gsk_1"}}));
    }

private:
    FakeKeyring &keyring() { return *m_keyring; }

    std::unique_ptr<FakeKeyring> m_keyring;
};

SPEECHER_TEST_SUITE(secret_store, SecretStoreTests)

#include "test_secret_store.moc"
