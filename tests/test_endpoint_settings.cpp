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
    return resolvedRefinementEndpoint(settings.refinement);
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

    // A Custom endpoint's key stays only while its server does: a new path
    // keeps it, a new scheme, host or port drops it.
    void aKeyStaysOnlyOnItsServer_data()
    {
        QTest::addColumn<QString>("url");
        QTest::addColumn<QString>("sent");
        const QString own = QStringLiteral("own-key");
        QTest::newRow("another path") << QStringLiteral("http://localhost:11434/api/v1") << own;
        QTest::newRow("another port") << QStringLiteral("http://localhost:11435/v1") << QString();
        QTest::newRow("another scheme") << QStringLiteral("https://localhost:11434/v1") << QString();
        QTest::newRow("another host") << QStringLiteral("http://other.example/v1") << QString();
    }

    void aKeyStaysOnlyOnItsServer()
    {
        QFETCH(QString, url);
        QFETCH(QString, sent);
        AppSettings settings;
        settings.refinement.server.baseUrl = QStringLiteral("http://localhost:11434/v1");
        settings.refinement.server.apiKey = QStringLiteral("own-key");

        editRefinementEndpoint(settings, {.baseUrl = url});

        QCOMPARE(sentEndpoint(settings).apiKey, sent);
    }

    // Moving the speech endpoint to another server drops the key entered for
    // the old one, a save of it still waiting its turn too, but keeps a key
    // entered with the move.
    void aKeyStaysWithTheServerItWasEnteredFor()
    {
        const auto speech = SecretStore::Secret::SpeechEndpointKey;
        SettingsStore settings;
        settings.raw().clear();
        SecretStore *secrets = settings.secrets();
        const auto restore = qScopeGuard([secrets] { savedSecret(secrets, speech, {}); });
        settings.edit([](AppSettings &draft) {
            draft.speech.server.baseUrl = QStringLiteral("http://server-a.example");
            return true;
        });
        QSignalSpy finished(secrets, &SecretStore::saveFinished);
        secrets->saveSecret(speech, QStringLiteral("speech-key-a"));

        settings.edit([](AppSettings &draft) {
            draft.speech.server.baseUrl = QStringLiteral("http://server-b.example");
            return true;
        });

        QTRY_COMPARE(finished.count(), 1);
        QCOMPARE(readSecret(SettingsStore().secrets(), speech), QString());

        settings.edit([](AppSettings &draft) {
            draft.speech.server.baseUrl = QStringLiteral("http://server-c.example");
            draft.speech.server.apiKey = QStringLiteral("speech-key-c");
            return true;
        });
        QVERIFY(writesSettle(secrets));
        QCOMPARE(readSecret(SettingsStore().secrets(), speech), QStringLiteral("speech-key-c"));
    }

#ifndef Q_OS_WIN
    // A key entered with a server move is saved once the keyring answers, so
    // the old server's key is hidden first: another process reading the new
    // server before the save lands finds no key, not the old one.
    void aKeyEnteredWithAServerMoveNeverShowsTheOldKey()
    {
        const auto key = SecretStore::Secret::SpeechEndpointKey;
        const auto moveTo = [](const QString &server, const QString &enteredKey) {
            return [server, enteredKey](AppSettings &draft) {
                draft.speech.server.baseUrl = server;
                draft.speech.server.apiKey = enteredKey;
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
