#include "common/test_auth.h"
#include "common/test_http.h"
#include "common/test_suites.h"

#include "core/AppSettings.h"
#include "providers/AntigravityApi.h"
#include "providers/AntigravityAuth.h"
#include "providers/BrowserSignIn.h"
#include "providers/CliProxyCredentials.h"
#include "providers/GeminiProvider.h"
#include "providers/SpeechAudio.h"

#include <QDesktopServices>
#include <QDir>
#include <QFile>
#include <QJsonArray>
#include <QRegularExpression>
#include <QScopeGuard>
#include <QSignalSpy>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QUrlQuery>

using namespace speecher;
using namespace speecher::test;

namespace {

QByteArray jsonAnswer(const QByteArray &body) { return httpResponse("200 OK", "application/json", body); }

QString grantBody(const QByteArray &request)
{
    const auto body = request.mid(request.indexOf("\r\n\r\n") + 4);
    return QString::fromLatin1(body).replace(QRegularExpression("client_secret=[^&]+"), "client_secret=<set>");
}

QJsonObject readJson(const QString &path)
{
    QFile file(path);
    return file.open(QIODevice::ReadOnly) ? QJsonDocument::fromJson(file.readAll()).object() : QJsonObject();
}

bool writeJson(const QString &path, const QJsonObject &object)
{
    QFile file(path);
    return QDir().mkpath(QFileInfo(path).path()) && file.open(QIODevice::WriteOnly)
        && file.write(QJsonDocument(object).toJson()) > 0;
}

QString soon(int seconds) { return QDateTime::currentDateTimeUtc().addSecs(seconds).toString(Qt::ISODate); }

const QByteArray oneProject = R"({"cloudaicompanionProject":"project-1"})";

} // namespace

class AntigravityTests : public QObject {
    Q_OBJECT

private:
    // Google's servers, and a home of its own for the CLI's sign-in.
    struct Google {
        Google()
        {
            const QByteArray origin = server.origin().toUtf8();
            qputenv("HOME", QFile::encodeName(home.path()));
            qputenv("USERPROFILE", QFile::encodeName(home.path()));
            qputenv("SPEECHER_ANTIGRAVITY_TOKEN_URL", origin + "/token");
            qputenv("SPEECHER_CLOUD_CODE_URL", origin);
            qputenv("SPEECHER_AI_CODE_URL", origin);
            qputenv("SPEECHER_GOOGLE_USERINFO_URL", origin + "/userinfo");
        }
        ~Google()
        {
            qputenv("HOME", previousHome);
            previousProfile.isNull() ? qunsetenv("USERPROFILE") : qputenv("USERPROFILE", previousProfile);
            for (const char *name : {"SPEECHER_ANTIGRAVITY_TOKEN_URL", "SPEECHER_CLOUD_CODE_URL", "SPEECHER_AI_CODE_URL",
                                     "SPEECHER_GOOGLE_USERINFO_URL"}) {
                qunsetenv(name);
            }
        }
        QString agyFile(const QString &suffix = {}) const
        {
            return home.filePath(QStringLiteral(".gemini/antigravity-cli/antigravity-oauth-token") + suffix);
        }

        QByteArray previousHome = qgetenv("HOME");
        QByteArray previousProfile = qgetenv("USERPROFILE");
        QTemporaryDir home;
        FakeServer server;
    };

    static AccountSettings cliproxy(const QString &directory)
    {
        AccountSettings accounts;
        accounts.geminiSignIn = SignInMethod::Cliproxy;
        accounts.cliproxyOauthDir = directory;
        return accounts;
    }

    // Loud enough to be speech, with a second of quiet every ten.
    static QByteArray speech(int seconds)
    {
        QByteArray pcm;
        for (int second = 0; second < seconds; ++second) {
            pcm += second % 10 == 9 ? QByteArray(kSpeechBytesPerSecond, '\1') : QByteArray(kSpeechBytesPerSecond, '\x20');
        }
        return pcm;
    }

#ifdef Q_OS_UNIX
    // Stands in for `agy acp`: answers each request in turn, and logs what it
    // was started with and sent. answer replies to the prompt.
    struct FakeAgy {
        explicit FakeAgy(const QString &answer, const QString &models = QStringLiteral(
                             R"json({"modelId":"gemini-helium-low","name":"Gemini Helium (Low)"})json"),
                         bool audio = true, const QString &current = {})
        {
            path = writeFakeClaudeScript(dir.filePath(QStringLiteral("agy")), QStringLiteral(R"sh(
echo "$*" >> "$0.starts"
cat "$3/antigravity-cli/settings.json" > "$0.settings"
cat "$3/config/agents/speecher/agent.md" > "$0.agent"
cat "$3/antigravity-cli/antigravity-oauth-token" > "$0.token" 2>/dev/null
next() { IFS= read -r line || exit 0; printf '%s\n' "$line" >> "$0.sent"; }
say() { printf '%s\n' "$1"; }
chunk() { say '{"jsonrpc":"2.0","method":"session/update","params":{"sessionId":"s1","update":{"sessionUpdate":"agent_message_chunk","content":{"type":"text","text":"'"$1"'"}}}}'; }
next; say '{"jsonrpc":"2.0","id":1,"result":{"protocolVersion":1,"agentCapabilities":{"promptCapabilities":{"image":true,"audio":%3}}}}'
next; say '{"jsonrpc":"2.0","id":2,"result":{"sessionId":"s1","models":{"availableModels":[%1],"currentModelId":"%4"}}}'
next; say '{"jsonrpc":"2.0","id":3,"result":{}}'
next
%2
)sh").arg(models, answer, audio ? QStringLiteral("true") : QStringLiteral("false"), current));
            qputenv("SPEECHER_TEST_ANTIGRAVITY_EXECUTABLE", QFile::encodeName(path));
            qputenv("SPEECHER_TEST_ANTIGRAVITY_INSTALLED", "1");
        }
        ~FakeAgy()
        {
            qunsetenv("SPEECHER_TEST_ANTIGRAVITY_EXECUTABLE");
            qputenv("SPEECHER_TEST_ANTIGRAVITY_INSTALLED", "0");
        }
        QByteArray log(const char *suffix) const
        {
            QFile file(path + QLatin1String(suffix));
            return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
        }
        QList<QJsonObject> sent() const
        {
            QList<QJsonObject> messages;
            for (const QByteArray &line : log(".sent").trimmed().split('\n')) {
                messages.append(QJsonDocument::fromJson(line).object());
            }
            return messages;
        }
        QTemporaryDir dir;
        QString path;
    };
#endif

private slots:
    void anExpiredCliSignInRenewsInItsOwnFile()
    {
        Google google;
        google.server.route("POST /token", jsonAnswer(R"({"access_token":"new-access","expires_in":3599})"));
        google.server.route("POST /v1internal:loadCodeAssist", jsonAnswer(oneProject));
        QVERIFY(writeJson(google.agyFile(), {{"token", QJsonObject{{"access_token", "old-access"}, {"token_type", "Bearer"},
                                                                  {"refresh_token", "1//cli+refresh"},
                                                                  {"expiry", "2026-12-17T21:39:46.123456789+01:00"}}},
                                            {"auth_method", "consumer"}, {"user_tier", "free-tier"}}));

        const AntigravityAuthResult result = AntigravityAuth::load({});
        QVERIFY2(!result.failure, qPrintable(result.failure ? result.failure->message : QString()));
        QCOMPARE(result.login.accessToken, "new-access");
        QCOMPARE(result.login.project, "project-1");
        QVERIFY(!result.login.unified);

        QCOMPARE(google.server.requests.size(), 2);
        QVERIFY(headersOf(google.server.requests[0]).contains("content-type: application/x-www-form-urlencoded"));
        QCOMPARE(grantBody(google.server.requests[0]),
                 "grant_type=refresh_token&refresh_token=1%2F%2Fcli%2Brefresh"
                 "&client_id=1071006060591-tmhssin2h21lcre235vtolojh4g403ep.apps.googleusercontent.com"
                 "&client_secret=<set>");
        QCOMPARE(google.server.jsonBody(1), (QJsonObject{{"metadata", QJsonObject{{"ideType", "ANTIGRAVITY"}}},
                                                        {"mode", "FULL_ELIGIBILITY_CHECK"}}));
        QVERIFY(!headersOf(google.server.requests[1]).contains("x-aicode-account-track"));

        const QJsonObject saved = readJson(google.agyFile());
        QCOMPARE(saved["auth_method"], "consumer");
        QCOMPARE(saved["user_tier"], "free-tier");
        QCOMPARE(saved["token"]["access_token"], "new-access");
        QCOMPARE(saved["token"]["refresh_token"], "1//cli+refresh");
        QCOMPARE(saved["token"]["token_type"], "Bearer");
        QVERIFY(QDateTime::fromString(saved["token"]["expiry"].toString(), Qt::ISODateWithMs)
                > QDateTime::currentDateTimeUtc().addSecs(3500));
    }

    void theCliSignInIsReadWithoutTheNetwork()
    {
        Google google;
        QVERIFY(AntigravityAuth::read({}).failure);
        QCOMPARE(AntigravityAuth::read({}).failure->message, "Run agy login to sign in to Gemini.");
        // The newer client's file, while the older one's is missing.
        QVERIFY(writeJson(google.agyFile(QStringLiteral("-unified")),
                          {{"token", QJsonObject{{"access_token", "a"}, {"refresh_token", "r"}, {"expiry", soon(-60)}}}}));
        const AntigravityAuthResult unified = AntigravityAuth::read({});
        QVERIFY(!unified.failure);
        QVERIFY(unified.login.unified);
        QVERIFY(google.server.requests.isEmpty());
    }

    void aRevokedCliSignInSaysHowToSignIn()
    {
        Google google;
        google.server.route("POST /token", httpResponse("400 Bad Request", "application/json", R"({"error":"invalid_grant"})"));
        QVERIFY(writeJson(google.agyFile(), {{"token", QJsonObject{{"access_token", "a"}, {"refresh_token", "revoked"}, {"expiry", soon(-60)}}}}));
        const AntigravityAuthResult result = AntigravityAuth::load({});
        QVERIFY(result.failure);
        QCOMPARE(result.failure->kind, ProviderFailureKind::Authentication);
        QCOMPARE(result.failure->message, "Run agy login to sign in to Gemini.");
    }

    // An organization may refuse AI Code's scope, where the rest still work.
    void aUnifiedCliproxyAccountRenewsWithScopesAndKeepsItsFields()
    {
        Google google;
        google.server.route("POST /token", httpResponse("400 Bad Request", "application/json", R"({"error":"invalid_scope"})"));
        google.server.route("POST /token", jsonAnswer(R"({"access_token":"new-access","refresh_token":"rotated","expires_in":3600})"));
        QTemporaryDir dir;
        const QString path = dir.filePath(QStringLiteral("team/antigravity-0123abcd.json"));
        // Twenty minutes left is within CLI Proxy API's half hour.
        QVERIFY(writeJson(path, {{"type", "antigravity"}, {"access_token", "old"}, {"refresh_token", "before"},
                                 {"expired", soon(1200)}, {"email", "a@example.com"}, {"project_id", "project-2"},
                                 {"oauth_client", "unified"}, {"paid_tier", "g1"}}));
        const QList<CliProxyAccount> listed = CliProxyCredentials::listAccounts(dir.path()).value(QStringLiteral("antigravity"));
        QCOMPARE(listed.size(), 1);
        QCOMPARE(listed.first().fileName, "team/antigravity-0123abcd.json");
        QCOMPARE(listed.first().label, "a@example.com");

        const AntigravityAuthResult result = AntigravityAuth::load(cliproxy(dir.path()));
        QVERIFY2(!result.failure, qPrintable(result.failure ? result.failure->message : QString()));
        QCOMPARE(result.login.accessToken, "new-access");
        QCOMPARE(result.login.project, "project-2");
        QVERIFY(result.login.unified);

        QCOMPARE(google.server.requests.size(), 2);
        const QString grant = "grant_type=refresh_token&refresh_token=before"
            "&client_id=884354919052-36trc1jjb3tguiac32ov6cod268c5blh.apps.googleusercontent.com"
            "&client_secret=<set>&scope=";
        const QString scope = "https%3A%2F%2Fwww.googleapis.com%2Fauth%2F";
        QCOMPARE(grantBody(google.server.requests[0]),
                 grant + scope + "cloud-platform%20" + scope + "userinfo.email%20" + scope + "userinfo.profile%20" + scope
                     + "aicode%20" + scope + "cclog%20" + scope + "experimentsandconfigs");
        QCOMPARE(grantBody(google.server.requests[1]),
                 grant + scope + "cloud-platform%20" + scope + "userinfo.email%20" + scope + "userinfo.profile%20" + scope
                     + "cclog%20" + scope + "experimentsandconfigs");

        const QJsonObject saved = readJson(path);
        QCOMPARE(saved["access_token"], "new-access");
        QCOMPARE(saved["refresh_token"], "rotated");
        QCOMPARE(saved["expires_in"], 3600);
        QCOMPARE(saved["oauth_client"], "unified");
        QCOMPARE(saved["paid_tier"], "g1");
        QCOMPARE(saved["project_id"], "project-2");
    }

    void aTokenThatStillWorksOutlivesAFailedRenewal()
    {
        Google google;
        google.server.route("POST /token", httpResponse("503 Service Unavailable", "text/plain", "busy"));
        QTemporaryDir dir;
        QVERIFY(writeJson(dir.filePath(QStringLiteral("antigravity-a.json")),
                          {{"type", "antigravity"}, {"access_token", "still-good"}, {"refresh_token", "r"},
                           {"expired", soon(600)}, {"project_id", "p"}}));
        const AntigravityAuthResult result = AntigravityAuth::load(cliproxy(dir.path()));
        QVERIFY(!result.failure);
        QCOMPARE(result.login.accessToken, "still-good");
        QCOMPARE(google.server.requests.size(), 1);
    }

    void aNewAccountGetsAProject()
    {
        Google google;
        google.server.route("POST /v1internal:loadCodeAssist",
                            jsonAnswer(R"({"allowedTiers":[{"id":"other"},{"id":"free-tier","isDefault":true}]})"));
        google.server.route("POST /v1internal:onboardUser", jsonAnswer(R"({"name":"operations/7"})"));
        google.server.route("GET /v1internal/operations/7",
                            jsonAnswer(R"({"done":true,"response":{"cloudaicompanionProject":{"id":"made"}}})"));
        const AntigravityProject project = AntigravityApi::findProject({.accessToken = "t", .refreshToken = {}, .unified = true});
        QVERIFY(!project.failure);
        QCOMPARE(project.id, "made");
        QCOMPARE(google.server.jsonBody(1), (QJsonObject{{"tierId", "free-tier"},
                                                        {"metadata", QJsonObject{{"ideType", "ANTIGRAVITY"}}}}));
        QVERIFY(headersOf(google.server.requests[2]).contains("x-aicode-account-track: consumer"));
    }

    // An account's file or Google may name its project in full, or hold a
    // placeholder a tool wrote, in place of which Google is asked.
    void onlyAProjectsOwnIdIsUsed_data()
    {
        QTest::addColumn<QString>("stored");
        QTest::addColumn<QString>("project");
        QTest::newRow("bare") << "my-project" << "my-project";
        QTest::newRow("in full") << " Projects/my-project " << "my-project";
        QTest::newRow("outside") << "outside-of-project" << "googles-project";
        QTest::newRow("default, in full") << "projects/default-cli-project" << "googles-project";
        QTest::newRow("in capitals") << "AGY-SOBI-PROJECT" << "googles-project";
        QTest::newRow("a line break") << "my-project\n" << "googles-project";
    }

    void onlyAProjectsOwnIdIsUsed()
    {
        QFETCH(QString, stored);
        QFETCH(QString, project);
        Google google;
        google.server.route("POST /v1internal:loadCodeAssist",
                            jsonAnswer(R"({"cloudaicompanionProject":"projects/googles-project"})"));
        QTemporaryDir dir;
        // A project found is kept for its token, so each row has its own.
        QVERIFY(writeJson(dir.filePath(QStringLiteral("antigravity-a.json")),
                          {{"type", "antigravity"}, {"access_token", stored}, {"expired", soon(7200)}, {"project_id", stored}}));
        const AntigravityAuthResult result = AntigravityAuth::load(cliproxy(dir.path()));
        QVERIFY(!result.failure);
        QCOMPARE(result.login.project, project);
    }

    void aPlaceholderFromGoogleIsNoProject()
    {
        Google google;
        google.server.route("POST /v1internal:loadCodeAssist",
                            jsonAnswer(R"({"cloudaicompanionProject":{"id":"default-cli-project"},"currentTier":{"id":"free-tier"}})"));
        google.server.route("POST /v1internal:onboardUser",
                            jsonAnswer(R"({"done":true,"response":{"cloudaicompanionProject":"projects/made"}})"));
        QCOMPARE(AntigravityApi::findProject({.accessToken = "t", .refreshToken = {}}).id, "made");
    }

    void speechGoesToAntigravitysTranscription()
    {
        const auto request = AntigravityApi::transcriptionRequest({.accessToken = "token", .refreshToken = {}, .project = "p"},
                                                                  "RIFF", QStringLiteral("en"),
                                                                  {QStringLiteral("Kubernetes"), QStringLiteral("Saoirse")});
        QCOMPARE(request.headers.url(), QUrl("https://aicode.googleapis.com/v1alpha/remote:transcribeAudio"));
        QCOMPARE(request.headers.rawHeader("Authorization"), "Bearer token");
        QVERIFY(request.headers.rawHeader("User-Agent").startsWith("antigravity/hub/"));
        // Google refuses the request when it names the account's project.
        QVERIFY(!request.headers.hasRawHeader("X-Goog-User-Project"));
        QCOMPARE(QJsonDocument::fromJson(request.body).object(),
                 (QJsonObject{{"audio", "UklGRg=="}, {"mimeType", "audio/wav"}, {"mode", "TRANSCRIPTION_MODE_VERBATIM"},
                              {"languageCodes", QJsonArray{"en"}},
                              {"contexts", QJsonArray{QJsonObject{{"target", "vocabulary"}, {"text", "Kubernetes, Saoirse"}}}}}));
        QCOMPARE(QJsonDocument::fromJson(AntigravityApi::transcriptionRequest({}, "RIFF", {}, {}).body).object().keys(),
                 (QStringList{"audio", "mimeType", "mode"}));
    }

    void aLongDictationGoesInPiecesAndSilenceStaysHome()
    {
        Google google;
        QTemporaryDir dir;
        QVERIFY(writeJson(dir.filePath(QStringLiteral("antigravity-a.json")),
                          {{"type", "antigravity"}, {"access_token", "t"}, {"expired", soon(7200)}, {"project_id", "p"}}));
        const QByteArray route = "POST /v1alpha/remote:transcribeAudio";
        for (const char *answer : {R"({"text":"One."})", R"({"text":"Two."})", "{}"}) {
            google.server.route(route, jsonAnswer(answer));
        }
        GeminiSpeechTranscriber gemini;
        QVERIFY(!gemini.prepare({}, cliproxy(dir.path())));
        QSignalSpy text(&gemini, &SpeechTranscriber::attemptTranscript);
        QSignalSpy completed(&gemini, &SpeechTranscriber::attemptCompleted);
        gemini.startAttempt(1, {}, {});
        const QByteArray pcm = speech(290);
        gemini.sendAudio(1, pcm);
        gemini.finishInput(1);
        QTRY_COMPARE_WITH_TIMEOUT(completed.count(), 1, 20000);
        QCOMPARE(google.server.requests.size(), 3);
        QByteArray heard;
        for (int index = 0; index < 3; ++index) {
            const QByteArray wav = QByteArray::fromBase64(google.server.jsonBody(index)["audio"].toString().toLatin1());
            QVERIFY(wav.size() - 44 <= 120 * kSpeechBytesPerSecond);
            heard += wav.sliced(44);
        }
        QCOMPARE(heard, pcm);
        QCOMPARE(text.count(), 1);
        QCOMPARE(text.first().at(1).toString(), "One. Two.");

        // A muted microphone sends zeros, for which the service makes words up.
        gemini.startAttempt(2, {}, {});
        gemini.sendAudio(2, QByteArray(kSpeechBytesPerSecond, '\0'));
        gemini.finishInput(2);
        QCOMPARE(completed.count(), 2);
        QCOMPARE(text.count(), 1);
        QCOMPARE(google.server.requests.size(), 3);
    }

    // A 403 is for what the account may not use, so the sign-in stands.
    void aRefusedRequestIsNotARejectedSignIn()
    {
        Google google;
        QTemporaryDir dir;
        QVERIFY(writeJson(dir.filePath(QStringLiteral("antigravity-a.json")),
                          {{"type", "antigravity"}, {"access_token", "t"}, {"expired", soon(7200)}, {"project_id", "p"}}));
        google.server.route("POST /v1alpha/remote:transcribeAudio",
                            httpResponse("403 Forbidden", "application/json", R"({"error":{"message":"The caller does not have permission"}})"));
        GeminiSpeechTranscriber gemini;
        QVERIFY(!gemini.prepare({}, cliproxy(dir.path())));
        QSignalSpy failed(&gemini, &SpeechTranscriber::failed);
        gemini.startAttempt(1, {}, {});
        gemini.sendAudio(1, speech(1));
        gemini.finishInput(1);
        QTRY_COMPARE(failed.count(), 1);
        const auto failure = failed.first().first().value<SpeechFailure>();
        QCOMPARE(failure.kind, ProviderFailureKind::Unavailable);
        QCOMPARE(failure.message, "Gemini failed: The caller does not have permission");
    }

    void cleanupAsksCloudCodeForTheAccountsModel_data()
    {
        QTest::addColumn<QJsonObject>("client");
        QTest::addColumn<QByteArray>("track");
        QTest::newRow("unified") << QJsonObject{{"oauth_client", "unified"}} << QByteArray("consumer");
        QTest::newRow("business") << QJsonObject{{"oauth_client", "unified"}, {"account_track", " Business "}} << QByteArray("business");
        QTest::newRow("first client") << QJsonObject{{"account_track", "business"}} << QByteArray();
    }

    void cleanupAsksCloudCodeForTheAccountsModel()
    {
        QFETCH(QJsonObject, client);
        QFETCH(QByteArray, track);
        Google google;
        QTemporaryDir dir;
        client.insert("type", "antigravity");
        client.insert("access_token", "t");
        client.insert("expired", soon(7200));
        client.insert("project_id", "cleanup-" + QString::fromLatin1(QTest::currentDataTag()).remove(' '));
        QVERIFY(writeJson(dir.filePath(QStringLiteral("antigravity-a.json")), client));
        google.server.route("POST /v1internal:fetchAvailableModels",
                            jsonAnswer(R"json({"models":{"gemini-helium-low":{"displayName":"Gemini Helium (Low)"}}})json"));
        google.server.route("POST /v1internal:streamGenerateContent?alt=sse", httpResponse("200 OK", "text/event-stream",
            "data: {\"response\":{\"candidates\":[{\"content\":{\"parts\":[{\"thought\":true,\"text\":\"hm\"},{\"text\":\"Send it \"}]}}]}}\r\n\r\n"
            "data: {\"response\":{\"candidates\":[{\"content\":{\"parts\":[{\"text\":\"to Alice.\"}]},\"finishReason\":\"STOP\"}]}}\r\n\r\n"));
        GeminiTranscriptRefiner gemini;
        const AccountSettings accounts = cliproxy(dir.path());
        auto job = gemini.createRefreshJob({}, accounts);
        QVERIFY(job);
        job->apply(job->run());
        QVERIFY(!gemini.prepare({}, accounts));
        QSignalSpy completed(&gemini, &TranscriptRefiner::completed);
        RefinementContext context;
        context.screenshotData = "jpeg";
        context.screenshotMediaType = QStringLiteral("image/jpeg");
        gemini.refine(QStringLiteral("um send it to alice"), {}, context, {}, accounts);
        QTRY_COMPARE(completed.count(), 1);
        QCOMPARE(completed.first().first().toString(), "Send it to Alice.");

        QCOMPARE(google.server.jsonBody(0), (QJsonObject{{"project", client["project_id"]}}));
        const QByteArray headers = headersOf(google.server.requests[1]);
        QVERIFY(headers.contains("authorization: bearer t\r\n"));
        QCOMPARE(headers.contains("x-aicode-account-track: " + track + "\r\n"), !track.isEmpty());
        QCOMPARE(headers.contains("x-aicode-account-track"), !track.isEmpty());
        const QJsonObject body = google.server.jsonBody(1);
        QCOMPARE(body["project"], client["project_id"]);
        QCOMPARE(body["model"], "gemini-helium-low");
        QCOMPARE(body["request"]["generationConfig"]["thinkingConfig"]["thinkingLevel"], "minimal");
        QCOMPARE(body["userAgent"], "antigravity");
        QCOMPARE(body["requestType"], "agent");
        const QJsonArray parts = body["request"]["contents"][0]["parts"].toArray();
        QCOMPARE(body["request"]["contents"][0]["role"], "user");
        QVERIFY(parts[0]["text"].toString().contains("um send it to alice"));
        QCOMPARE(parts[1]["inlineData"].toObject(), (QJsonObject{{"mimeType", "image/jpeg"}, {"data", "anBlZw=="}}));
        QVERIFY(!body["request"]["systemInstruction"]["parts"][0]["text"].toString().isEmpty());
    }

#ifdef Q_OS_UNIX
    void theCliCleansUpInAPrivateSessionStartedEarly()
    {
        Google google;
        QVERIFY(writeJson(google.agyFile(), {{"auth_method", "consumer"}}));
        QVERIFY(writeJson(google.home.filePath(QStringLiteral(".gemini/antigravity-cli/settings.json")),
                          {{"modelProvider", "gemini"}, {"permissions", QJsonObject{{"allow", QJsonArray{"command(*)"}}}}}));
        const FakeAgy agy(QStringLiteral(R"sh(
say '{"jsonrpc":"2.0","method":"session/update","params":{"update":{"sessionUpdate":"agent_thought_chunk","content":{"type":"text","text":"hm"}}}}'
say '{"jsonrpc":"2.0","id":"p1","method":"session/request_permission","params":{"sessionId":"s1","options":[]}}'
next
chunk 'Send it '
chunk 'to Alice.'
say '{"jsonrpc":"2.0","id":4,"result":{"stopReason":"end_turn"}}'
)sh"));
        GeminiTranscriptRefiner gemini;
        QSignalSpy completed(&gemini, &TranscriptRefiner::completed);
        QSignalSpy failed(&gemini, &TranscriptRefiner::failed);
        QSignalSpy delta(&gemini, &TranscriptRefiner::delta);
        QVERIFY(!gemini.createRefreshJob({}, {}));
        // Ready before there is anything to clean up.
        QTRY_COMPARE(agy.log(".sent").count('\n'), 3);
        QVERIFY(!gemini.prepare({}, {}));
        RefinementContext context;
        context.screenshotData = "jpeg";
        context.screenshotMediaType = QStringLiteral("image/jpeg");
        gemini.refine(QStringLiteral("first-secret"), {}, context, {}, {});
        QTRY_COMPARE(completed.count(), 1);
        QCOMPARE(completed.first().first().toString(), "Send it to Alice.");
        QCOMPARE(delta.count(), 2);

        const QList<QJsonObject> sent = agy.sent();
        QCOMPARE(sent.size(), 5);
        QCOMPARE(sent[0], (QJsonObject{{"jsonrpc", "2.0"}, {"id", 1}, {"method", "initialize"},
                                       {"params", QJsonObject{{"protocolVersion", 1}, {"clientCapabilities", QJsonObject()}}}}));
        QCOMPARE(sent[1]["method"], "session/new");
        QCOMPARE(sent[1]["params"]["mcpServers"].toArray(), QJsonArray());
        QVERIFY(sent[1]["params"]["cwd"].toString().endsWith("/workspace"));
        QCOMPARE(sent[2], (QJsonObject{{"jsonrpc", "2.0"}, {"id", 3}, {"method", "session/set_model"},
                                       {"params", QJsonObject{{"sessionId", "s1"}, {"modelId", "gemini-helium-low"}}}}));
        QCOMPARE(sent[3]["method"], "session/prompt");
        QCOMPARE(sent[3]["params"]["sessionId"], "s1");
        const QJsonArray prompt = sent[3]["params"]["prompt"].toArray();
        QCOMPARE(prompt.size(), 3);
        QVERIFY(prompt[0]["text"].toString().startsWith("You clean up dictation."));
        QVERIFY(prompt[1]["text"].toString().contains("first-secret"));
        QCOMPARE(prompt[2].toObject(), (QJsonObject{{"type", "image"}, {"mimeType", "image/jpeg"}, {"data", "anBlZw=="}}));
        QCOMPARE(sent[4], (QJsonObject{{"jsonrpc", "2.0"}, {"id", "p1"},
                                       {"result", QJsonObject{{"outcome", QJsonObject{{"outcome", "cancelled"}}}}}}));

        // It signs in as the user's own does, and may use nothing.
        const QJsonObject settings = QJsonDocument::fromJson(agy.log(".settings")).object();
        QCOMPARE(settings["modelProvider"], "gemini");
        QCOMPARE(settings["permissions"].toObject(),
                 (QJsonObject{{"deny", QJsonArray{"command(*)", "unsandboxed(*)", "read_file(*)", "write_file(*)",
                                                  "read_url(*)", "execute_url(*)", "mcp(*)"}}}));
        QVERIFY(agy.log(".token").contains("consumer"));
        QVERIFY(agy.log(".agent").contains("\nexcludeDefaultComponents: true\ntools: []\n"));
        QVERIFY(agy.log(".starts").endsWith(" --agent speecher --include-default-customizations=false --disable-telemetry\n"));

        // The next transcript gets a session that never saw the first.
        gemini.refine(QStringLiteral("second-secret"), {}, {}, {}, {});
        QTRY_COMPARE(completed.count(), 2);
        QCOMPARE(agy.log(".starts").count('\n'), 2);
        QVERIFY(!agy.log(".starts").contains("secret"));
        QCOMPARE(failed.count(), 0);
        QVERIFY(google.server.requests.isEmpty());
    }

    void agyChoosesAnAvailableModel_data()
    {
        QTest::addColumn<QString>("saved");
        QTest::addColumn<QString>("current");
        QTest::addColumn<QString>("runs");
        QTest::addColumn<bool>("signedIn");
        QTest::newRow("account default") << "gemini-helium" << "gemini-4-argon-high" << "gemini-4-neon-low" << true;
        QTest::newRow("nothing chosen") << QString() << "gemini-4-argon-high" << "gemini-4-argon-high" << false;
        QTest::newRow("a choice it doesn't offer") << "gemini-9-gone" << "gemini-4-argon-high" << "gemini-4-argon-high" << false;
        QTest::newRow("a default it doesn't name") << QString() << QString() << "gemini-4-neon-low" << false;
        QTest::newRow("a choice it offers") << "gemini-4-neon" << "gemini-4-argon-high" << "gemini-4-neon-low" << false;
    }

    void agyChoosesAnAvailableModel()
    {
        QFETCH(QString, saved);
        QFETCH(QString, current);
        QFETCH(QString, runs);
        QFETCH(bool, signedIn);
        Google google;
        if (signedIn) {
            QVERIFY(writeJson(google.agyFile(), {{"token", QJsonObject{{"access_token", "cli-token"},
                                                                       {"refresh_token", "flash"}, {"expiry", soon(7200)}}}}));
            google.server.route("POST /v1internal:loadCodeAssist", jsonAnswer(R"({"cloudaicompanionProject":"flash-project"})"));
            google.server.route("POST /v1internal:fetchAvailableModels", jsonAnswer(
                R"({"models":{"gemini-4-neon-low":{"displayName":"Neon"}},"tieredModelIds":{"flash":["gemini-4-neon-low"]}})"));
        }
        const FakeAgy agy(QStringLiteral(R"sh(
chunk 'Send it.'
say '{"jsonrpc":"2.0","id":4,"result":{"stopReason":"end_turn"}}'
)sh"), QStringLiteral(R"json({"modelId":"gemini-4-neon-low","name":"Neon"},{"modelId":"gemini-4-argon-high","name":"Argon"})json"),
                          true, current);
        const auto modelsSet = [&agy] {
            QStringList models;
            for (const QJsonObject &sent : agy.sent()) {
                if (sent["method"] == "session/set_model") models.append(sent["params"]["modelId"].toString());
            }
            return models;
        };

        RefinementSettings cleanup;
        cleanup.services.choice(QStringLiteral("gemini-ai")).model = saved;
        GeminiTranscriptRefiner refiner;
        QSignalSpy completed(&refiner, &TranscriptRefiner::completed);
        QSignalSpy refinerFailed(&refiner, &TranscriptRefiner::failed);
        for (int dictation = 1; dictation <= 2; ++dictation) {
            if (const auto job = refiner.createRefreshJob(cleanup, {})) {
                const auto failure = job->run();
                QVERIFY(!failure);
                job->apply(failure);
            }
            QVERIFY(!refiner.prepare(cleanup, {}));
            refiner.refine(QStringLiteral("um send it"), {}, {}, cleanup, {});
            QTRY_COMPARE(completed.count(), dictation);
            QCOMPARE(completed.last().first().toString(), "Send it.");
        }
        QCOMPARE(refinerFailed.count(), 0);
        QCOMPARE(modelsSet(), (QStringList{runs, runs}));

        SpeechSettings speech;
        speech.services.choice(QStringLiteral("gemini-ai")).model = saved;
        GeminiSpeechTranscriber transcriber;
        QSignalSpy text(&transcriber, &SpeechTranscriber::attemptTranscript);
        QSignalSpy speechFailed(&transcriber, &SpeechTranscriber::failed);
        QVERIFY(!transcriber.prepare(speech, {}));
        transcriber.startAttempt(1, speech, {});
        transcriber.sendAudio(1, "\1\1");
        transcriber.finishInput(1);
        QTRY_COMPARE(text.count(), 1);
        QCOMPARE(text.first().at(1).toString(), "Send it.");
        QCOMPARE(speechFailed.count(), 0);
        QCOMPARE(modelsSet(), (QStringList{runs, runs, runs}));
        QCOMPARE(google.server.requests.size(), signedIn ? 2 : 0);
    }

    void agyWithoutAudioCannotTranscribe()
    {
        Google google;
        const FakeAgy agy(QString(), QStringLiteral(R"json({"modelId":"gemini-4-neon-low","name":"Neon"})json"), false);
        GeminiSpeechTranscriber transcriber;
        QCOMPARE(transcriber.prepare({}, {})->kind, ProviderFailureKind::Unavailable);
    }

    // Antigravity puts the error in the answer and ends the turn as if it
    // had worked.
    void aFailedCliTurnIsNotATranscript()
    {
        Google google;
        const FakeAgy agy(QStringLiteral(R"sh(
chunk '\n\u26a0 agent executor error: generating and executing: Error 429, Message: {private details}\n'
say '{"jsonrpc":"2.0","id":4,"result":{"stopReason":"end_turn"}}'
)sh"));
        GeminiTranscriptRefiner gemini;
        QSignalSpy failed(&gemini, &TranscriptRefiner::failed);
        QSignalSpy delta(&gemini, &TranscriptRefiner::delta);
        gemini.refine(QStringLiteral("um hello"), {}, {}, {}, {});
        QTRY_COMPARE(failed.count(), 1);
        const auto failure = failed.first().first().value<ProviderFailure>();
        QCOMPARE(failure.kind, ProviderFailureKind::RateLimited);
        QCOMPARE(failure.message, "Antigravity CLI failed with error 429.");
        QCOMPARE(delta.count(), 0);
    }

    void withoutACliSessionTheTokenCleansUp_data()
    {
        QTest::addColumn<QString>("models");
        QTest::addColumn<bool>("signedIn");
        QTest::newRow("the CLI doesn't offer the model") << R"({"modelId":"gemini-4-neon-low","name":"Neon"})" << true;
        QTest::newRow("the CLI can't start a session") << QString() << false;
    }

    void withoutACliSessionTheTokenCleansUp()
    {
        QFETCH(QString, models);
        QFETCH(bool, signedIn);
        Google google;
        QVERIFY(writeJson(google.agyFile(), {{"token", QJsonObject{{"access_token", "cli-token"}, {"refresh_token", "r"},
                                                                  {"expiry", soon(7200)}}}}));
        google.server.route("POST /v1internal:loadCodeAssist", jsonAnswer(oneProject));
        google.server.route("POST /v1internal:fetchAvailableModels",
                            jsonAnswer(R"json({"models":{"gemini-helium-low":{"displayName":"Gemini Helium (Low)"}}})json"));
        google.server.route("POST /v1internal:streamGenerateContent?alt=sse", httpResponse("200 OK", "text/event-stream",
            "data: {\"response\":{\"candidates\":[{\"content\":{\"parts\":[{\"text\":\"Direct.\"}]},\"finishReason\":\"STOP\"}]}}\r\n\r\n"));
        FakeAgy agy(QString(), models);
        if (!signedIn) {
            QVERIFY(!writeFakeClaudeScript(agy.path, QStringLiteral(R"sh(
echo "$*" >> "$0.starts"
read -r line; echo '{"jsonrpc":"2.0","id":1,"result":{}}'
read -r line; echo '{"jsonrpc":"2.0","id":2,"error":{"code":-32000,"message":"Authentication required"}}'
read -r line
)sh")).isEmpty());
        }
        GeminiTranscriptRefiner gemini;
        QSignalSpy completed(&gemini, &TranscriptRefiner::completed);
        QSignalSpy failed(&gemini, &TranscriptRefiner::failed);
        for (int dictation = 1; dictation <= 2; ++dictation) {
            if (auto job = gemini.createRefreshJob({}, {})) job->apply(job->run());
            QVERIFY(!gemini.prepare({}, {}));
            gemini.refine(QStringLiteral("um send it"), {}, {}, {}, {});
            QTRY_COMPARE(completed.count(), dictation);
            QCOMPARE(completed.last().first().toString(), "Direct.");
        }
        QCOMPARE(failed.count(), 0);
        QVERIFY(headersOf(google.server.requests.last()).contains("authorization: bearer cli-token"));
        // The second goes straight to the token.
        QCOMPARE(agy.log(".starts").count('\n'), 1);
    }
    // A chosen model hears the recording in the CLI's session, which starts
    // ahead of it, and cleans up in the same request when asked to.
    void theCliHearsARecording()
    {
        Google google;
        const FakeAgy agy(QStringLiteral(R"sh(
chunk 'Send it to Alice.'
say '{"jsonrpc":"2.0","id":4,"result":{"stopReason":"end_turn"}}'
)sh"));
        SpeechSettings settings;
        settings.services.choice(QStringLiteral("gemini-ai")).model = QStringLiteral("gemini-helium");
        GeminiSpeechTranscriber gemini;
        QSignalSpy text(&gemini, &SpeechTranscriber::attemptTranscript);
        QSignalSpy failed(&gemini, &SpeechTranscriber::failed);
        QVERIFY(!gemini.createPrepareJob(settings, {}));
        QTRY_COMPARE(agy.log(".sent").count('\n'), 3);
        QVERIFY(!gemini.prepare(settings, {}));
        SpeechCleanup cleanup{.style = QStringLiteral("balanced")};
        cleanup.context.userRules = {QStringLiteral("Keep the project name.")};
        cleanup.addScreenshotContext = [](RefinementContext &context) {
            context.screenshotData = "jpeg";
            context.screenshotMediaType = QStringLiteral("image/jpeg");
        };
        gemini.startAttempt(1, settings, {.cleanup = cleanup});
        gemini.sendAudio(1, "\1\1");
        gemini.finishInput(1);
        QTRY_COMPARE(text.count(), 1);
        QCOMPARE(text.first().at(1).toString(), "Send it to Alice.");
        const QJsonObject sent = agy.sent().last();
        const QJsonArray prompt = sent["params"]["prompt"].toArray();
        QCOMPARE(prompt.size(), 4);
        QVERIFY(prompt[0]["text"].toString().startsWith("Transcribe the attached audio."));
        QVERIFY(prompt[0]["text"].toString().contains("Keep the project name."));
        QCOMPARE(prompt[2].toObject(),
                 (QJsonObject{{"type", "audio"}, {"mimeType", "audio/wav"},
                              {"data", "UklGRiYAAABXQVZFZm10IBAAAAABAAEAgD4AAAB9AAACABAAZGF0YQIAAAABAQ=="}}));
        QCOMPARE(prompt[3]["type"], "image");
        QCOMPARE(agy.log(".starts").count('\n'), 1);
        QCOMPARE(failed.count(), 0);
        QVERIFY(google.server.requests.isEmpty());
    }

    void withoutACliThatHearsTheTokenSendsTheRecording_data()
    {
        QTest::addColumn<QString>("models");
        QTest::addColumn<bool>("audio");
        QTest::newRow("the CLI takes no audio") << R"({"modelId":"gemini-helium-low","name":"Helium"})" << false;
        QTest::newRow("the CLI doesn't offer the model") << R"({"modelId":"gemini-4-neon-low","name":"Neon"})" << true;
    }

    void withoutACliThatHearsTheTokenSendsTheRecording()
    {
        QFETCH(QString, models);
        QFETCH(bool, audio);
        Google google;
        QVERIFY(writeJson(google.agyFile(), {{"token", QJsonObject{{"access_token", "cli-token"}, {"refresh_token", "r"},
                                                                  {"expiry", soon(7200)}}}}));
        google.server.route("POST /v1internal:loadCodeAssist", jsonAnswer(oneProject));
        google.server.route("POST /v1internal:fetchAvailableModels",
                            jsonAnswer(R"json({"models":{"gemini-helium-low":{"displayName":"Gemini Helium (Low)"}}})json"));
        google.server.route("POST /v1internal:generateContent", jsonAnswer(
            R"({"response":{"candidates":[{"content":{"parts":[{"thought":true,"text":"hm"},{"text":"Direct."}]},"finishReason":"STOP"}]}})"));
        google.server.route("POST /v1internal:generateContent", jsonAnswer(
            R"({"response":{"candidates":[{"content":{"parts":[{"text":"[SPEECHER_NO_SPEECH]"}]},"finishReason":"STOP"}]}})"));
        const FakeAgy agy(QString(), models, audio);
        SpeechSettings settings;
        settings.services.choice(QStringLiteral("gemini-ai")).model = QStringLiteral("gemini-helium");
        GeminiSpeechTranscriber gemini;
        QSignalSpy text(&gemini, &SpeechTranscriber::attemptTranscript);
        QSignalSpy completed(&gemini, &SpeechTranscriber::attemptCompleted);
        QSignalSpy failed(&gemini, &SpeechTranscriber::failed);
        for (int dictation = 1; dictation <= 2; ++dictation) {
            if (const auto job = gemini.createPrepareJob(settings, {})) job->apply(job->run());
            gemini.startAttempt(dictation, settings, {});
            gemini.sendAudio(dictation, "\1\1");
            gemini.finishInput(dictation);
            QTRY_COMPARE(completed.count(), dictation);
        }
        QCOMPARE(failed.count(), 0);
        QCOMPARE(text.count(), 1);
        QCOMPARE(text.first().at(1).toString(), "Direct.");
        // The second goes straight to the token.
        QCOMPARE(agy.log(".starts").count('\n'), 1);

        QVERIFY(headersOf(google.server.requests.last()).contains("authorization: bearer cli-token"));
        const QJsonObject body = google.server.jsonBody(google.server.requests.size() - 1);
        QCOMPARE(body["model"], "gemini-helium-low");
        QCOMPARE(body["project"], "project-1");
        QCOMPARE(body["request"]["generationConfig"]["thinkingConfig"]["thinkingLevel"], "minimal");
        const QJsonArray parts = body["request"]["contents"][0]["parts"].toArray();
        QCOMPARE(parts.size(), 2);
        QCOMPARE(parts[1]["inlineData"].toObject(),
                 (QJsonObject{{"mimeType", "audio/wav"},
                              {"data", "UklGRiYAAABXQVZFZm10IBAAAAABAAEAgD4AAAB9AAACABAAZGF0YQIAAAABAQ=="}}));
    }
#endif

    void theCatalogOffersTextModelsByName()
    {
        const GeminiCatalog catalog = AntigravityApi::readCatalog(QJsonDocument::fromJson(R"json({
            "models": {
                "gemini-4-neon-high": {"displayName": "Gemini Neon (High)", "supportedMimeTypes": {"audio/wav": true, "image/png": true}},
                "gemini-4-neon-low": {"displayName": "Gemini Neon (Low)"},
                "a-lite": {"displayName": "Gemini Lite"}, "b-lite": {"displayName": "Gemini Lite"},
                "tab_flash_lite_preview": {},
                "off": {"displayName": "Off", "disabled": true},
                "painter": {"displayName": "Painter"},
                "models/listener": {"displayName": "Listener"}
            },
            "imageGenerationModelIds": ["painter"],
            "audioTranscriptionModelIds": ["models/listener"],
            "tieredModelIds": {"flash": ["gemini-4-hydrogen-tiered-high"]}
        })json").object());
        QCOMPARE(catalog.models, (QList<RefinementModel>{{"a-lite", "Gemini Lite (a-lite)"}, {"b-lite", "Gemini Lite (b-lite)"},
                                                         {"gemini-4-neon-high", "Gemini Neon (High)", true},
                                                         {"gemini-4-neon-low", "Gemini Neon (Low)"}}));
        const auto asked = [](const char *model, const GeminiCatalog &from) {
            const GeminiModelRequest request = AntigravityApi::modelRequest(QLatin1String(model), from);
            return request.id + QLatin1Char(' ') + request.thinkingLevel;
        };
        QCOMPARE(asked("gemini-4-neon-high", catalog), "gemini-4-neon-high high");
        QCOMPARE(asked("gemini-4-neon", catalog), "gemini-4-neon-low low");
        QCOMPARE(asked("typed-by-hand", catalog), "typed-by-hand ");
        // The default: where the account has it, where it doesn't, and with no
        // list at all.
        QCOMPARE(asked("gemini-helium", {.models = {{"gemini-helium-high", "Helium"}}}), "gemini-helium-high minimal");
        QCOMPARE(asked("gemini-helium", catalog), "gemini-4-hydrogen-tiered-high high");
        QCOMPARE(asked("gemini-helium", {}), "gemini-helium-low minimal");
    }

    void theBrowserSignsInAndOut()
    {
        Google google;
        google.server.route("POST /token", jsonAnswer(R"({"access_token":"narrow","refresh_token":"own-refresh","expires_in":3600})"));
        google.server.route("POST /token", jsonAnswer(R"({"access_token":"full","expires_in":3600})"));
        google.server.route("POST /v1internal:loadCodeAssist", jsonAnswer(R"({"cloudaicompanionProject":"own-project"})"));
        google.server.route("GET /userinfo", jsonAnswer(R"({"email":"me@example.com"})"));
        m_opened.clear();
        QDesktopServices::setUrlHandler(QStringLiteral("https"), this, "openUrl");
        const auto restore = qScopeGuard([] { QDesktopServices::unsetUrlHandler(QStringLiteral("https")); });
        AccountSettings accounts;
        accounts.geminiSignIn = SignInMethod::Speecher;
        QCOMPARE(AntigravityAuth::read(accounts).failure->message, "Sign in to Gemini on Models.");

        BrowserSignIn &account = *BrowserSignIn::gemini();
        account.signIn();
        QVERIFY2(account.signingIn(), qPrintable(account.error()));
        QCOMPARE(m_opened.adjusted(QUrl::RemoveQuery), QUrl("https://accounts.google.com/o/oauth2/v2/auth"));
        const QUrlQuery asked(m_opened);
        const auto value = [&asked](const char *name) { return asked.queryItemValue(QLatin1String(name), QUrl::FullyDecoded); };
        QCOMPARE(value("client_id"), "884354919052-36trc1jjb3tguiac32ov6cod268c5blh.apps.googleusercontent.com");
        QCOMPARE(value("redirect_uri"), "http://localhost:51121/oauth-callback");
        QCOMPARE(value("scope"), "https://www.googleapis.com/auth/flexible-api");
        QCOMPARE(value("code_challenge_method"), "S256");

        const QUrl redirect(value("redirect_uri"));
        QCOMPARE(visitCallback(redirect, "code=stolen&state=someone-elses"), "HTTP/1.1 400 Bad Request");
        QVERIFY(account.signingIn());
        QCOMPARE(visitCallback(redirect, "code=4%2Fcode&state=" + value("state").toLatin1()), "HTTP/1.1 200 OK");
        QTRY_VERIFY(!account.signingIn());
        QCOMPARE(account.error(), QString());

        const QUrlQuery exchange(grantBody(google.server.requests[0]));
        QCOMPARE(exchange.queryItemValue("code", QUrl::FullyDecoded), "4/code");
        QCOMPARE(exchange.queryItemValue("grant_type"), "authorization_code");
        QCOMPARE(QString::fromLatin1(QCryptographicHash::hash(exchange.queryItemValue("code_verifier").toLatin1(),
                                                             QCryptographicHash::Sha256)
                                         .toBase64(QByteArray::Base64UrlEncoding | QByteArray::OmitTrailingEquals)),
                 value("code_challenge"));
        const AntigravityAuthResult signedIn = AntigravityAuth::read(accounts);
        QVERIFY(!signedIn.failure);
        QCOMPARE(signedIn.login.accessToken, "full");
        QCOMPARE(signedIn.login.refreshToken, "own-refresh");
        QCOMPARE(signedIn.login.project, "own-project");
        QCOMPARE(signedIn.login.email, "me@example.com");
        QVERIFY(signedIn.login.unified);
#ifdef Q_OS_UNIX
        const QString path = QStandardPaths::writableLocation(QStandardPaths::AppConfigLocation) + "/gemini-account.json";
        QCOMPARE(QFile::permissions(path) & (QFile::ReadGroup | QFile::ReadOther), QFile::Permissions());
#endif
        account.signOut();
        QVERIFY(AntigravityAuth::read(accounts).failure);
    }

    void openUrl(const QUrl &url) { m_opened = url; }

private:
    QUrl m_opened;
};

SPEECHER_TEST_SUITE(antigravity, AntigravityTests)

#include "test_antigravity.moc"
