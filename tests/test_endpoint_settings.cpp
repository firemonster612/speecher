#include "common/test_prelude.h"
#include "common/fake_keyring.h"
#include "core/EndpointSettings.h"
#include "core/settings/SettingsKeys.h"
#include "providers/CustomEndpoints.h"

#include <QScopeGuard>

using namespace speecher::test;

namespace {

// The refinement server as a request reaches it.
RefinementEndpoint sentEndpoint(const AppSettings &settings)
{
    return resolvedRefinementEndpoint(settings.refinement, settings.accounts);
}

} // namespace

class EndpointSettingsTests : public QObject {
    Q_OBJECT

private slots:
    void init() { m_keyring = std::make_unique<FakeKeyring>(); }
    void cleanup() { m_keyring.reset(); }

    void aServersAddressIsTidiedAsItIsSaved()
    {
        SettingsStore settings;
        settings.raw().clear();
        settings.edit([](AppSettings &draft) {
            draft.speech.server = {.baseUrl = QStringLiteral(" http://whisper.local:8080/ "), .path = QStringLiteral("inference")};
            draft.refinement.server.baseUrl = QStringLiteral("http://localhost:11434/v1/");
            return true;
        });

        const AppSettings loaded = settings.snapshot();
        QCOMPARE(loaded.speech.server.baseUrl, QStringLiteral("http://whisper.local:8080"));
        QCOMPARE(loaded.speech.server.path, QStringLiteral("/inference"));
        QCOMPARE(loaded.refinement.server.baseUrl, QStringLiteral("http://localhost:11434/v1"));

        settings.raw().setValue(SettingsKeys::RefinementEndpointFormat, QStringLiteral("bogus"));
        QCOMPARE(settings.snapshot().refinement.server.format, QStringLiteral("openai"));
    }

    // Moving the refinement server off the CLI Proxy API server leaves the
    // proxy's key behind, whether it was read or not.
    void anotherServerDoesNotGetTheProxyKey_data()
    {
        QTest::addColumn<bool>("unread");
        QTest::newRow("read") << false;
        QTest::newRow("unread") << true;
    }

    void anotherServerDoesNotGetTheProxyKey()
    {
        QFETCH(bool, unread);
        AppSettings settings;
        settings.accounts.cliproxyBaseUrl = QStringLiteral("http://127.0.0.1:8317");
        if (unread) {
            settings.unreadSecretKeys = {SecretStore::settingsKey(SecretStore::Secret::CliproxyApiKey)};
        } else {
            settings.accounts.cliproxyApiKey = QStringLiteral("proxy-key");
        }
        useCliproxyServer(settings);

        editRefinementEndpoint(settings, {.baseUrl = QStringLiteral("http://other.example/v1")});

        // As a request reads it, the proxy key read by then.
        settings.accounts.cliproxyApiKey = QStringLiteral("proxy-key");
        QCOMPARE(sentEndpoint(settings).apiKey, QString());
    }

    // So does a server moved off the proxy's after a restart that read
    // neither key yet.
    void anotherServerDoesNotGetTheCopiedProxyKeyAfterARestart()
    {
        const auto restore = qScopeGuard([] { removedSecrets(SettingsStore().secrets()); });
        {
            SettingsStore settings;
            settings.raw().clear();
            settings.edit([](AppSettings &draft) {
                draft.accounts.cliproxyBaseUrl = QStringLiteral("http://127.0.0.1:8317");
                draft.accounts.cliproxyApiKey = QStringLiteral("proxy-key");
                return true;
            });
            settings.edit([](AppSettings &draft) {
                useCliproxyServer(draft);
                return true;
            });
        }

        SettingsStore restarted;
        restarted.edit([](AppSettings &draft) {
            editRefinementEndpoint(draft, {.baseUrl = QStringLiteral("http://other.example/v1")});
            return true;
        });

        QCOMPARE(sentEndpoint(SettingsStore().snapshot()).apiKey, QString());
    }

    // A Custom endpoint's key stays only while its server does: a new path
    // keeps it, a new scheme, host or port drops it, also a plain copy of the
    // proxy's key that an earlier build saved.
    void aKeyStaysOnlyOnItsServer_data()
    {
        QTest::addColumn<QString>("key");
        QTest::addColumn<QString>("url");
        QTest::addColumn<QString>("sent");
        const QString own = QStringLiteral("own-key");
        QTest::newRow("another path") << own << QStringLiteral("http://localhost:11434/api/v1") << own;
        QTest::newRow("another port") << own << QStringLiteral("http://localhost:11435/v1") << QString();
        QTest::newRow("another scheme") << own << QStringLiteral("https://localhost:11434/v1") << QString();
        QTest::newRow("copied proxy key, another host")
            << QStringLiteral("proxy-key") << QStringLiteral("http://other.example/v1") << QString();
    }

    void aKeyStaysOnlyOnItsServer()
    {
        QFETCH(QString, key);
        QFETCH(QString, url);
        QFETCH(QString, sent);
        AppSettings settings;
        settings.accounts.cliproxyApiKey = QStringLiteral("proxy-key");
        settings.refinement.server.baseUrl = QStringLiteral("http://localhost:11434/v1");
        settings.refinement.server.apiKey = key;

        editRefinementEndpoint(settings, {.baseUrl = url});

        QCOMPARE(sentEndpoint(settings).apiKey, sent);
    }

    // An earlier build marked a key typed on the proxy's server as unused
    // (useCliproxyKey); it is sent now, and the next save drops the mark.
    void aTypedKeyAnEarlierBuildMarkedUnusedIsSent()
    {
        SettingsStore settings;
        settings.raw().clear();
        settings.raw().setValue(SettingsKeys::CliproxyBaseUrl, QStringLiteral("http://127.0.0.1:8317"));
        settings.raw().setValue(SettingsKeys::RefinementEndpointBaseUrl, QStringLiteral("http://127.0.0.1:8317/v1"));
        settings.raw().setValue(SettingsKeys::RefinementEndpointUseCliproxyKey, true);
        settings.raw().setValue(SecretStore::settingsKey(SecretStore::Secret::CliproxyApiKey), QStringLiteral("proxy-key"));
        settings.raw().setValue(SecretStore::settingsKey(SecretStore::Secret::RefinementEndpointKey),
                                QStringLiteral("typed-key"));

        QCOMPARE(sentEndpoint(settings.snapshot()).apiKey, QStringLiteral("typed-key"));

        settings.edit([](AppSettings &draft) {
            draft.refinement.services.choice(QStringLiteral("endpoint")).model = QStringLiteral("model");
            return true;
        });
        QVERIFY(!settings.raw().contains(SettingsKeys::RefinementEndpointUseCliproxyKey));
    }

    // Startup reads only the key the endpoint will send: its own, and the
    // proxy's only when it has none and is on the proxy's server. A proxy key
    // left unread then can't stop the endpoint's own. With the endpoint's own
    // key unread too, that key is read first.
    void onlyTheKeyTheEndpointSendsIsRead_data()
    {
        QTest::addColumn<QString>("ownKey");
        QTest::addColumn<QString>("url");
        QTest::addColumn<bool>("ownUnread");
        QTest::addColumn<bool>("readsAKey");
        const QString proxy = QStringLiteral("http://127.0.0.1:8317/v1");
        const QString other = QStringLiteral("http://server.example/v1");
        QTest::newRow("own key, the proxy's server") << QStringLiteral("own-key") << proxy << false << false;
        QTest::newRow("own key, after the proxy moved") << QStringLiteral("own-key") << other << false << false;
        QTest::newRow("no key, another server") << QString() << other << false << false;
        QTest::newRow("no key, the proxy's server") << QString() << proxy << false << true;
        QTest::newRow("both unread, the proxy's server") << QString() << proxy << true << true;
    }

    void onlyTheKeyTheEndpointSendsIsRead()
    {
        QFETCH(QString, ownKey);
        QFETCH(QString, url);
        QFETCH(bool, ownUnread);
        QFETCH(bool, readsAKey);
        AppSettings settings;
        settings.accounts.cliproxyBaseUrl = QStringLiteral("http://127.0.0.1:8317");
        settings.refinement.server.baseUrl = url;
        settings.refinement.server.apiKey = ownKey;
        settings.unreadSecretKeys = {SecretStore::settingsKey(SecretStore::Secret::CliproxyApiKey)};
        if (ownUnread) {
            settings.unreadSecretKeys.append(SecretStore::settingsKey(SecretStore::Secret::RefinementEndpointKey));
        }

        QCOMPARE(SettingsStore::hasUnreadProviderSecrets(settings, ProviderRole::Refinement, QStringLiteral("endpoint")),
                 readsAKey);
    }

    // An endpoint left at the proxy's server stops getting the proxy's key
    // once the proxy moves to another one.
    void anEndpointLeftAtAMovedProxySendsNoKey()
    {
        AppSettings settings;
        settings.accounts.cliproxyBaseUrl = QStringLiteral("http://127.0.0.1:8317");
        settings.accounts.cliproxyApiKey = QStringLiteral("proxy-key");
        useCliproxyServer(settings);
        QCOMPARE(sentEndpoint(settings).apiKey, QStringLiteral("proxy-key"));

        settings.accounts.cliproxyBaseUrl = QStringLiteral("http://proxy-b.example:8317");
        settings.accounts.cliproxyApiKey = QStringLiteral("key-b");

        QCOMPARE(sentEndpoint(settings).apiKey, QString());
    }

    // Moving the speech endpoint or the CLI Proxy API server to another
    // server drops the key entered for the old one, a save of it still
    // waiting its turn too, but keeps a key entered with the move.
    void aKeyStaysWithTheServerItWasEnteredFor()
    {
        const auto speech = SecretStore::Secret::SpeechEndpointKey;
        const auto proxy = SecretStore::Secret::CliproxyApiKey;
        SettingsStore settings;
        settings.raw().clear();
        SecretStore *secrets = settings.secrets();
        const auto restore = qScopeGuard([secrets] {
            savedSecret(secrets, speech, {});
            savedSecret(secrets, proxy, {});
        });
        settings.edit([](AppSettings &draft) {
            draft.speech.server.baseUrl = QStringLiteral("http://server-a.example");
            draft.accounts.cliproxyBaseUrl = QStringLiteral("http://proxy-a.example:8317");
            return true;
        });
        QVERIFY(savedSecret(secrets, proxy, QStringLiteral("proxy-key-a")));
        QSignalSpy finished(secrets, &SecretStore::saveFinished);
        secrets->saveSecret(speech, QStringLiteral("speech-key-a"));

        settings.edit([](AppSettings &draft) {
            draft.speech.server.baseUrl = QStringLiteral("http://server-b.example");
            draft.accounts.cliproxyBaseUrl = QStringLiteral("http://proxy-b.example:8317");
            draft.accounts.cliproxyApiKey = QStringLiteral("proxy-key-b");
            return true;
        });

        QTRY_COMPARE(finished.count(), 2);
        QCOMPARE(readSecret(SettingsStore().secrets(), speech), QString());
        QCOMPARE(readSecret(SettingsStore().secrets(), proxy), QStringLiteral("proxy-key-b"));
    }

#ifndef Q_OS_WIN
    // A key entered with a server move is saved once the keyring answers, so
    // the old server's key is hidden first: another process reading the new
    // server before the save lands finds no key, not the old one.
    void aKeyEnteredWithAServerMoveNeverShowsTheOldKey_data()
    {
        QTest::addColumn<int>("secret");
        QTest::newRow("speech endpoint") << int(SecretStore::Secret::SpeechEndpointKey);
        QTest::newRow("CLI Proxy API") << int(SecretStore::Secret::CliproxyApiKey);
    }

    void aKeyEnteredWithAServerMoveNeverShowsTheOldKey()
    {
        QFETCH(int, secret);
        const auto key = SecretStore::Secret(secret);
        const auto moveTo = [key](const QString &server, const QString &enteredKey) {
            return [key, server, enteredKey](AppSettings &draft) {
                if (key == SecretStore::Secret::SpeechEndpointKey) {
                    draft.speech.server.baseUrl = server;
                    draft.speech.server.apiKey = enteredKey;
                } else {
                    draft.accounts.cliproxyBaseUrl = server;
                    draft.accounts.cliproxyApiKey = enteredKey;
                }
                return true;
            };
        };
        SettingsStore settings;
        settings.raw().clear();
        SecretStore *secrets = settings.secrets();
        settings.edit(moveTo(QStringLiteral("http://server-a.example"), QString()));
        QVERIFY(savedSecret(secrets, key, QStringLiteral("key-a")));
        keyring().hold = true;

        settings.edit(moveTo(QStringLiteral("http://server-b.example"), QStringLiteral("key-b")));
        settings.raw().sync();

        compareInAnotherProcess(settings, key, QString());
        keyring().release();
        QVERIFY(writesSettle(secrets));
        compareInAnotherProcess(settings, key, QStringLiteral("key-b"));
    }
#endif

private:
    FakeKeyring &keyring() { return *m_keyring; }

    std::unique_ptr<FakeKeyring> m_keyring;
};

SPEECHER_TEST_SUITE(endpoint_settings, EndpointSettingsTests)

#include "test_endpoint_settings.moc"
