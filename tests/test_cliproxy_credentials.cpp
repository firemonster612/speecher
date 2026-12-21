#include "common/test_suites.h"
#include "common/test_auth.h"
#include "common/test_http.h"

#include "providers/CliProxyCredentials.h"

#include <QDir>
#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>
#include <QScopeGuard>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTemporaryDir>
#include <QThread>
#include <QTimer>

using namespace speecher;
using namespace speecher::test;

class CliProxyCredentialTests : public QObject {
    Q_OBJECT

private slots:
    void cliproxyLoadResolvesAccounts()
    {
        QTemporaryDir dir;
        const QDateTime valid = QDateTime::currentDateTimeUtc().addSecs(3600);
        QVERIFY(writeCliProxyAccount(dir.path(), QStringLiteral("claude-a@example.com.json"), QStringLiteral("claude"),
                                     QStringLiteral("claude-token-a"), valid));
        QVERIFY(writeCliProxyAccount(dir.path(), QStringLiteral("claude-b@example.com.json"), QStringLiteral("claude"),
                                     QStringLiteral("claude-token-b"), valid));
        QVERIFY(writeCliProxyAccount(dir.path(), QStringLiteral("codex-c@example.com.json"), QStringLiteral("codex"),
                                     QStringLiteral("codex-token-c"), valid));

        const CliProxyCredentialResult ambiguous = CliProxyCredentials::load(dir.path(), QStringLiteral("claude"), QString());
        QVERIFY(!ambiguous.ok);
        QVERIFY(ambiguous.error.contains(QStringLiteral("Multiple")));

        const CliProxyCredentialResult selected =
            CliProxyCredentials::load(dir.path(), QStringLiteral("claude"), QStringLiteral("claude-b@example.com.json"));
        QVERIFY2(selected.ok, qPrintable(selected.error));
        QCOMPARE(selected.accessToken, QStringLiteral("claude-token-b"));

        const CliProxyCredentialResult single = CliProxyCredentials::load(dir.path(), QStringLiteral("codex"), QString());
        QVERIFY2(single.ok, qPrintable(single.error));
        QCOMPARE(single.accessToken, QStringLiteral("codex-token-c"));
        QCOMPARE(single.accountId, QStringLiteral("acct"));
    }

    void cliproxyLoadRejectsExpiredAndDisabled()
    {
        QTemporaryDir dir;
        QVERIFY(writeCliProxyAccount(dir.path(), QStringLiteral("claude-a@example.com.json"), QStringLiteral("claude"),
                                     QStringLiteral("old-token"), QDateTime::currentDateTimeUtc().addSecs(-60)));
        QVERIFY(writeCliProxyAccount(dir.path(), QStringLiteral("codex-c@example.com.json"), QStringLiteral("codex"),
                                     QStringLiteral("codex-token-c"), QDateTime::currentDateTimeUtc().addSecs(3600), true));

        const CliProxyCredentialResult expired = CliProxyCredentials::load(dir.path(), QStringLiteral("claude"), QString());
        QVERIFY(!expired.ok);
        QVERIFY(expired.error.contains(QStringLiteral("expired")));
        QVERIFY(!expired.error.contains(QStringLiteral("old-token")));

        const CliProxyCredentialResult disabled = CliProxyCredentials::load(dir.path(), QStringLiteral("codex"), QString());
        QVERIFY(!disabled.ok);
        QVERIFY(disabled.error.contains(QStringLiteral("disabled")));

        const CliProxyCredentialResult wrongType =
            CliProxyCredentials::load(dir.path(), QStringLiteral("codex"), QStringLiteral("claude-a@example.com.json"));
        QVERIFY(!wrongType.ok);
        QVERIFY(wrongType.error.contains(QStringLiteral("not a codex account")));

        QFile badExpiry(QDir(dir.path()).filePath(QStringLiteral("claude-bad@example.com.json")));
        QVERIFY(badExpiry.open(QIODevice::WriteOnly));
        badExpiry.write(QJsonDocument(QJsonObject{
                                          {QStringLiteral("type"), QStringLiteral("claude")},
                                          {QStringLiteral("access_token"), QStringLiteral("token")},
                                          {QStringLiteral("expired"), QStringLiteral("not-a-date")},
                                      })
                            .toJson());
        badExpiry.close();
        const CliProxyCredentialResult unparsable =
            CliProxyCredentials::load(dir.path(), QStringLiteral("claude"), QStringLiteral("claude-bad@example.com.json"));
        QVERIFY(!unparsable.ok);
        QVERIFY(unparsable.error.contains(QStringLiteral("expiry")));
    }

    void cliproxyExpiredAccountRefreshesAndRewritesFile()
    {
        QTcpServer server;
        QVERIFY(server.listen(QHostAddress::LocalHost));
        QByteArray requestHeaders;
        QByteArray requestBody;
        connect(&server, &QTcpServer::newConnection, this, [&] {
            QTcpSocket *socket = server.nextPendingConnection();
            const QByteArray request = readHttpRequest(socket, 1000);
            requestHeaders = request.left(request.indexOf("\r\n\r\n"));
            requestBody = request.mid(request.indexOf("\r\n\r\n") + 4);
            const QByteArray payload = QJsonDocument(QJsonObject{
                {QStringLiteral("access_token"), QStringLiteral("fresh-token")},
                {QStringLiteral("refresh_token"), QStringLiteral("rotated-refresh")},
                {QStringLiteral("expires_in"), 3600},
            }).toJson(QJsonDocument::Compact);
            socket->write("HTTP/1.1 200 OK\r\nContent-Type: application/json\r\nContent-Length: "
                          + QByteArray::number(payload.size()) + "\r\nConnection: close\r\n\r\n" + payload);
            socket->flush();
        });
        qputenv("SPEECHER_CLIPROXY_CLAUDE_TOKEN_URL",
                QStringLiteral("http://127.0.0.1:%1/v1/oauth/token").arg(server.serverPort()).toUtf8());
        const auto restoreEnv = qScopeGuard([] { qunsetenv("SPEECHER_CLIPROXY_CLAUDE_TOKEN_URL"); });

        QTemporaryDir dir;
        const QDateTime expired = QDateTime::currentDateTimeUtc().addSecs(-60);
        QVERIFY(writeCliProxyAccount(dir.path(), QStringLiteral("claude-a@example.com.json"),
                                     QStringLiteral("claude"), QStringLiteral("stale-token"), expired));
        QVERIFY(CliProxyCredentials::accountNeedsRefresh(dir.path(), QStringLiteral("claude"), {}));

        const CliProxyCredentialResult result =
            CliProxyCredentials::loadWithRefresh(dir.path(), QStringLiteral("claude"), {});
        QVERIFY2(result.ok, qPrintable(result.error));
        QCOMPARE(result.accessToken, QStringLiteral("fresh-token"));
        QVERIFY(requestBody.contains(QByteArrayLiteral("\"grant_type\":\"refresh_token\"")));
        QVERIFY2(requestHeaders.toLower().contains(QByteArrayLiteral("user-agent: axios/1.15.2")),
                 requestHeaders.constData());
        QVERIFY2(requestHeaders.toLower().contains(QByteArrayLiteral("accept: application/json, text/plain, */*")),
                 requestHeaders.constData());

        // Rotated tokens must be written back: refresh tokens rotate, and a
        // stale file would strand CLI Proxy API's copy of the account.
        QFile file(dir.path() + QStringLiteral("/claude-a@example.com.json"));
        QVERIFY(file.open(QIODevice::ReadOnly));
        const QJsonObject updated = QJsonDocument::fromJson(file.readAll()).object();
        QCOMPARE(updated.value(QStringLiteral("access_token")).toString(), QStringLiteral("fresh-token"));
        QCOMPARE(updated.value(QStringLiteral("refresh_token")).toString(), QStringLiteral("rotated-refresh"));
        for (const QString &field : {QStringLiteral("expired"), QStringLiteral("last_refresh")}) {
            const QString timestamp = updated.value(field).toString();
            QVERIFY2(QDateTime::fromString(timestamp, Qt::ISODate).isValid(), qPrintable(timestamp));
            QVERIFY2(QRegularExpression(QStringLiteral("(Z|[+-]\\d{2}:\\d{2})$"))
                         .match(timestamp)
                         .hasMatch(),
                     qPrintable(timestamp));
        }
        QVERIFY(!CliProxyCredentials::accountNeedsRefresh(dir.path(), QStringLiteral("claude"), {}));
    }

    // Two renewals of one account that overlap, as a recording's microphone
    // and system audio streams prepare together, share the first one's
    // result: the second waits out the first's token request, longer than a
    // second, instead of failing to lock the account.
    void overlappingCliproxyRenewalsShareOneRefresh()
    {
        QTcpServer server;
        QVERIFY(server.listen(QHostAddress::LocalHost));
        int requests = 0;
        connect(&server, &QTcpServer::newConnection, this, [&] {
            QTcpSocket *socket = server.nextPendingConnection();
            // Only this account's renewals count, not a stray connection
            // another test process on the machine makes to the port.
            if (readHttpRequest(socket, 1000).contains("refresh-stale-token")) {
                ++requests;
            }
            QTimer::singleShot(1500, socket, [socket] {
                const QByteArray payload = R"({"access_token":"fresh-token","expires_in":3600})";
                socket->write("HTTP/1.1 200 OK\r\nContent-Type: application/json\r\nContent-Length: "
                              + QByteArray::number(payload.size()) + "\r\nConnection: close\r\n\r\n" + payload);
                socket->flush();
            });
        });
        qputenv("SPEECHER_CLIPROXY_CODEX_TOKEN_URL",
                QStringLiteral("http://127.0.0.1:%1/token").arg(server.serverPort()).toUtf8());
        const auto restoreEnv = qScopeGuard([] { qunsetenv("SPEECHER_CLIPROXY_CODEX_TOKEN_URL"); });
        QTemporaryDir dir;
        QVERIFY(writeCliProxyAccount(dir.path(), QStringLiteral("codex-a@example.com.json"), QStringLiteral("codex"),
                                     QStringLiteral("stale-token"), QDateTime::currentDateTimeUtc().addSecs(-60)));

        CliProxyCredentialResult results[2];
        QList<QThread *> renewals;
        for (CliProxyCredentialResult &result : results) {
            renewals << QThread::create([&result, &dir] {
                result = CliProxyCredentials::loadWithRefresh(dir.path(), QStringLiteral("codex"), {});
            });
            renewals.last()->start();
        }
        QTRY_VERIFY_WITH_TIMEOUT(renewals.first()->isFinished() && renewals.last()->isFinished(), 15000);
        qDeleteAll(renewals);

        for (const CliProxyCredentialResult &result : results) {
            QVERIFY2(result.ok, qPrintable(result.error));
            QCOMPARE(result.accessToken, QStringLiteral("fresh-token"));
        }
        QCOMPARE(requests, 1);
    }

    void tokenEndpointThatNeverAnswersTimesOut()
    {
        QTcpServer server;
        QVERIFY(server.listen(QHostAddress::LocalHost));
        const OauthRefreshResult result = CliProxyCredentials::oauthRefresh(
            QStringLiteral("http://127.0.0.1:%1/token").arg(server.serverPort()),
            CliProxyCredentials::codexClientId(), QStringLiteral("refresh"), {}, 200);
        QVERIFY(!result.ok);
        QCOMPARE(result.kind, ProviderFailureKind::Timeout);
    }
};

SPEECHER_TEST_SUITE(cliproxy_credentials, CliProxyCredentialTests)

#include "test_cliproxy_credentials.moc"
