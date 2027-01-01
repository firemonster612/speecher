#include "common/test_prelude.h"
#include "common/test_auth.h"
#include "core/ProviderReadiness.h"
#include "providers/AstraPlanTranscriber.h"
#include "providers/ChatGptRoute.h"
#include "providers/CodexAppServer.h"
#include "providers/OpenAiTranscriptRefiner.h"
#include "providers/PreparationRunner.h"

#include <QElapsedTimer>
#include <QScopeGuard>

static bool writeFakeCodexTurnScript(QFile &cli, const QByteArray &turnHandling)
{
    const QByteArray script = R"py(#!/usr/bin/env python3
import json
import sys

def send(**message):
    print(json.dumps(message), flush=True)

for line in sys.stdin:
    request = json.loads(line)
    method = request["method"]
    if method == "initialized":
        continue
    reply = dict(id=request["id"])
    if method == "initialize":
        send(**reply, result=dict(userAgent="fake-codex", codexHome="/tmp",
                                  platformFamily="unix", platformOs="linux"))
    elif method == "account/read":
        send(**reply, result=dict(account=dict(type="chatgpt"), requiresOpenaiAuth=True))
    elif method == "thread/start":
        instructions = request["params"]["baseInstructions"]
        service_tier = request["params"].get("serviceTier")
        send(**reply, result=dict(thread=dict(id="thread")))
    elif method == "turn/start":
        turn = dict(id="turn", status="inProgress", items=[], error=None)
        send(**reply, result=dict(turn=turn))
)py" + turnHandling + R"py(    elif method == "thread/unsubscribe":
        send(**reply, result=dict(status="unsubscribed"))
    else:
        raise AssertionError(method)
)py";
    if (!cli.open(QIODevice::WriteOnly)) return false;
    const auto written = cli.write(script);
    cli.close();
    return written == script.size()
        && cli.setPermissions(QFileDevice::ReadOwner | QFileDevice::WriteOwner | QFileDevice::ExeOwner);
}

static constexpr auto fakeCodexScript = R"py(#!/usr/bin/env python3
import json
import os
import sys
import time

kind = os.environ["FAKE_CODEX"]
installed = os.environ["CODEX_HOME"] == os.environ["FAKE_CODEX_HOME"]
assert "OPENAI_API_KEY" not in os.environ and "CODEX_API_KEY" not in os.environ
assert os.listdir(os.getcwd()) == [] or not installed
if installed and kind == "ancient":
    sys.exit(2)
assert not (installed and kind == "absent")
overrides = dict(value.split("=", 1) for flag, value in zip(sys.argv, sys.argv[1:]) if flag == "-c")
if installed:
    assert os.path.samefile(overrides["log_dir"][1:-1], os.getcwd())
    with open(__file__ + ".starts", "a") as starts:
        print("start", file=starts)
else:
    # Requests go where the person's own Codex sends them.
    assert json.loads(overrides["openai_base_url"]) == "https://gateway.example/v1"

def send(**message):
    print(json.dumps(message), flush=True)

for line in sys.stdin:
    request = json.loads(line)
    method = request["method"]
    params = request.get("params", {})
    if method == "initialized" or (installed and kind == "never answers"):
        continue
    if installed and kind == "panics" and method == "account/read":
        sys.exit(101)
    result = {}
    if method == "initialize":
        assert params["capabilities"]["experimentalApi"]
    elif method == "account/login/start":
        assert not installed and params["accessToken"] == "cli-token"
        result = dict(type="chatgptAuthTokens")
    elif method == "account/read":
        result = dict(account=dict(type="chatgpt"))
    elif method == "model/list":
        hears = ["text"] if installed and kind == "deaf" else ["text", "audio"]
        result = dict(data=[dict(model="gpt-6-luna", inputModalities=["text"]),
                            dict(model="gpt-6.3-astra", inputModalities=hears)])
    elif method == "thread/start":
        assert params["ephemeral"] is True and params["approvalPolicy"] == "never"
        assert params.get("isolatedDynamicTools", False) == installed
        if installed:
            assert params["environments"] == [] and params["dynamicTools"] == []
        result = dict(thread=dict(id="thread"))
        if installed and kind != "old":
            result["isolatedDynamicTools"] = True
    elif method == "turn/start":
        audio = [item["url"] for item in params["input"] if item["type"] == "audio"]
        assert all(url.startswith("data:audio/wav;base64,UklGR") for url in audio)
        result = dict(turn=dict(id="turn"))
    send(id=request["id"], result=result)
    if method == "turn/start" and kind != "slow":
        item = dict(id="a", type="agentMessage", phase="final_answer", text="installed" if installed else "token")
        if installed and kind == "crashes mid-answer":
            send(method="item/started", params=dict(threadId="thread", turnId="turn", item=item))
            send(method="item/agentMessage/delta", params=dict(threadId="thread", turnId="turn", itemId="a", delta="inst"))
            os.abort()
        if installed and kind == "fails, then crashes":
            send(method="turn/completed", params=dict(threadId="thread", turn=dict(id="turn", status="failed")))
            time.sleep(0.5)
            os.abort()
        send(method="item/completed", params=dict(threadId="thread", turnId="turn", item=item))
        send(method="turn/completed", params=dict(threadId="thread", turn=dict(id="turn", status="completed")))
if kind == "slow":
    time.sleep(0.3)
    open(__file__ + ".tidied", "w").close()
)py";

// A Codex CLI that is signed in, and that kind says how it behaves. Without its
// home it stands in for Speecher's helper, which answers turns with "token".
struct FakeCodex {
    explicit FakeCodex(const QByteArray &kind)
    {
        const QByteArray home = QFile::encodeName(dir.filePath(QStringLiteral(".codex")));
        test::writeCodexAuth(dir.path(), QStringLiteral("cli-token"));
        QFile config(dir.filePath(QStringLiteral(".codex/config.toml")));
        if (config.open(QIODevice::WriteOnly)) config.write("openai_base_url = \"https://gateway.example/v1\" # ours\n");
        QFile cli(path);
        if (cli.open(QIODevice::WriteOnly)) cli.write(fakeCodexScript);
        cli.close();
        cli.setPermissions(QFileDevice::ReadOwner | QFileDevice::WriteOwner | QFileDevice::ExeOwner);
        for (const auto &[name, value] : std::initializer_list<std::pair<QByteArray, QByteArray>>{
                 {"SPEECHER_TEST_CODEX_EXECUTABLE", QFile::encodeName(path)},
                 {"SPEECHER_TEST_CODEX_INSTALLED", kind == "absent" ? "0" : "1"},
                 {"CODEX_HOME", home},
                 {"CODEX_API_KEY", "sk-unused"},
                 {"FAKE_CODEX", kind},
                 {"FAKE_CODEX_HOME", home}}) {
            previous.insert(name, qgetenv(name.constData()));
            qputenv(name.constData(), value);
        }
        accounts.chatGptSignIn = SignInMethod::Cli;
    }
    ~FakeCodex()
    {
        for (const auto &[name, value] : previous.asKeyValueRange()) {
            value.isNull() ? qunsetenv(name.constData()) : qputenv(name.constData(), value);
        }
    }
    int starts() const
    {
        QFile log(path + QStringLiteral(".starts"));
        return log.open(QIODevice::ReadOnly) ? int(log.readAll().count('\n')) : 0;
    }

    QTemporaryDir dir;
    const QString path = dir.filePath(QStringLiteral("codex"));
    QHash<QByteArray, QByteArray> previous;
    AccountSettings accounts;
};

class ChatGptPlanTests : public QObject {
    Q_OBJECT

private slots:
    void initTestCase()
    {
        if (QStandardPaths::findExecutable(QStringLiteral("python3")).isEmpty()) {
            QSKIP("The fake Codex helper requires python3.");
        }
    }

    void astraUsesWarmHelperAndIsolatesAudioTurns()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        QFile cli(dir.filePath(QStringLiteral("codex")));
        QVERIFY(cli.open(QIODevice::WriteOnly));
        const QByteArray script = R"py(#!/usr/bin/env python3
import base64
import json
import sys
import os

assert sys.argv[1] == "app-server" and "--stdio" in sys.argv
thread = 0
subscribed = None
authenticated = False

def send(**message):
    print(json.dumps(message), flush=True)

for line in sys.stdin:
    request = json.loads(line)
    method = request["method"]
    params = request.get("params", {})
    with open(__file__ + ".log", "a") as log:
        print(method, file=log)
    if method == "initialized":
        assert "id" not in request
        continue
    request_id = request["id"]
    if method == "initialize":
        send(id=request_id, result=dict(userAgent="fake-codex", codexHome="/tmp",
                                        platformFamily="unix", platformOs="linux"))
    elif method == "account/read":
        send(id=request_id, result=dict(account=dict(type="chatgpt", email="test@example.invalid", planType="plus"),
                                        requiresOpenaiAuth=True))
        authenticated = True
    elif method == "model/list":
        if not params.get("cursor"):
            send(id=request_id, result=dict(data=[], nextCursor="next-page"))
        else:
            assert params["cursor"] == "next-page"
            modes = ["text"] if os.path.isfile(__file__ + ".text-only") else ["text", "audio"]
            send(id=request_id, result=dict(data=[dict(model="gpt-6.3-astra", inputModalities=modes)]))
    elif method == "thread/start":
        assert authenticated and subscribed is None
        thread += 1
        subscribed = f"thread-{thread}"
        assert params["model"] == "gpt-6.3-astra" and params["modelProvider"] == "openai"
        assert params["ephemeral"] is True and params["approvalPolicy"] == "never"
        assert params["sandbox"] == "read-only"
        assert params["serviceTier"] == ("default" if thread < 3 else "priority")
        instructions = params["baseInstructions"]
        assert "[SPEECHER_NO_SPEECH]" in instructions and "Never use tools" in instructions
        assert ("Keep the project name." in instructions) == (thread >= 3)
        send(id=request_id, result=dict(thread=dict(id=subscribed)))
    elif method == "turn/start":
        assert params["threadId"] == subscribed and params["effort"] == "low"
        reference, audio, *images = params["input"]
        assert reference["type"] == "text" and '"spoken_language":"pt"' in reference["text"]
        assert ("Speecher" in reference["text"]) == (thread >= 3)
        assert audio["type"] == "audio" and audio["url"].startswith("data:audio/wav;base64,")
        wav = base64.b64decode(audio["url"].split(",", 1)[1], validate=True)
        assert wav[:4] == b"RIFF" and wav[8:12] == b"WAVE" and wav[44:] == bytes([1]) * 320
        assert images == ([dict(type="image", url="data:image/png;base64,c2NyZWVu")] if thread >= 3 else [])
        turn = dict(id=f"turn-{thread}", status="inProgress", items=[], error=None)
        send(id=request_id, result=dict(turn=turn))
        if thread == 1:
            send(method="error", params=dict(threadId=subscribed, turnId=turn["id"], willRetry=True,
                 error=dict(message="Reconnecting", codexErrorInfo="other")))
        send(method="item/completed", params=dict(threadId=subscribed, turnId=turn["id"],
             item=dict(type="agentMessage", id="comment", phase="commentary", text="Ignore this message.")))
        answer = ["First words.", "[SPEECHER_NO_SPEECH]", "Speecher."][thread - 1]
        send(method="item/completed", params=dict(threadId=subscribed, turnId=turn["id"],
             item=dict(type="agentMessage", id="answer", phase="final_answer", text=answer)))
        turn["status"] = "completed"
        send(method="turn/completed", params=dict(threadId=subscribed, turn=turn))
    elif method == "thread/unsubscribe":
        assert params["threadId"] == subscribed
        subscribed = None
        send(id=request_id, result=dict(status="unsubscribed"))
    else:
        raise AssertionError(method)
)py";
        QCOMPARE(cli.write(script), script.size());
        cli.close();
        QVERIFY(cli.setPermissions(QFileDevice::ReadOwner | QFileDevice::WriteOwner | QFileDevice::ExeOwner));
        constexpr auto executableVariable = "SPEECHER_TEST_CODEX_EXECUTABLE";
        const QByteArray previous = qgetenv(executableVariable);
        const auto restore = qScopeGuard([&] {
            previous.isNull() ? qunsetenv(executableVariable) : qputenv(executableVariable, previous);
        });
        QVERIFY(qputenv(executableVariable, QFile::encodeName(cli.fileName())));

        QVERIFY(QDir().mkpath(QStandardPaths::writableLocation(QStandardPaths::AppConfigLocation) + "/astra-speech"));
        AstraPlanTranscriber transcriber;
        SpeechSettings settings;
        settings.language = QStringLiteral("pt");
        QSignalSpy completed(&transcriber, &SpeechTranscriber::attemptCompleted);
        QSignalSpy finals(&transcriber, &SpeechTranscriber::finalTranscript);
        QSignalSpy whole(&transcriber, &SpeechTranscriber::attemptTranscript);
        QSignalSpy failed(&transcriber, &SpeechTranscriber::failed);
        // A shortcut arriving during deferred startup joins the same helper.
        // No turn starts until there is audio to send.
        QVERIFY(!transcriber.prepare(settings, {}));
        PreparationRunner first;
        QSignalSpy ready(&first, &PreparationRunner::speechPrepared);
        first.prepareSpeech(transcriber.createPrepareJob(settings, {}), {});
        QTRY_COMPARE(ready.size(), 1);
        QVERIFY(!ready.first().first().value<std::optional<ProviderFailure>>());
        const auto log = [&] {
            QFile file(cli.fileName() + QStringLiteral(".log"));
            return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
        };
        const QByteArray startup("initialize\ninitialized\naccount/read\nmodel/list\nmodel/list\n");
        QCOMPARE(log(), startup);

        const QByteArray pcm(320, '\1');
        transcriber.startAttempt(1, settings, {.cutIntoUtterances = true});
        for (int i = 0; i < 2; ++i) {
            transcriber.beginUtterance(1);
            transcriber.sendAudio(1, pcm);
            transcriber.endUtterance(1);
        }
        transcriber.finishInput(1);
        QTRY_COMPARE(completed.size(), 1);
        QCOMPARE(finals.size(), 2);
        QCOMPARE(finals.at(0).at(1).toString(), QStringLiteral("First words."));
        QVERIFY(finals.at(1).at(1).toString().isEmpty());
        QVERIFY(whole.isEmpty());

        settings.services.choice(QStringLiteral("chatgpt-astra")).speed = QStringLiteral("fast");
        SpeechCleanup cleanup{.style = QStringLiteral("balanced"), .vocabulary = {QStringLiteral("Speecher")}};
        cleanup.context.userRules = {QStringLiteral("Keep the project name.")};
        cleanup.addScreenshotContext = [](RefinementContext &context) {
            context.screenshotMediaType = QStringLiteral("image/png");
            context.screenshotData = "screen";
        };
        QVERIFY(!transcriber.prepare(settings, {}));
        transcriber.startAttempt(2, settings, {.cleanup = cleanup});
        transcriber.sendAudio(2, pcm);
        transcriber.finishInput(2);
        QTRY_COMPARE(completed.size(), 2);
        QCOMPARE(whole.size(), 1);
        QCOMPARE(whole.first().at(1).toString(), QStringLiteral("Speecher."));
        QVERIFY(failed.isEmpty());

        const QByteArray turnRequests("thread/start\nturn/start\nthread/unsubscribe\n");
        QTRY_COMPARE(log(), startup + turnRequests.repeated(3));

        QFile textOnly(cli.fileName() + QStringLiteral(".text-only"));
        QVERIFY(textOnly.open(QIODevice::WriteOnly));
        textOnly.close();
        AstraPlanTranscriber unavailable;
        PreparationRunner runner;
        QSignalSpy prepared(&runner, &PreparationRunner::speechPrepared);
        runner.prepareSpeech(unavailable.createPrepareJob(settings, {}), {});
        QTRY_COMPARE(prepared.size(), 1);
        const auto failure = prepared.first().first().value<std::optional<ProviderFailure>>();
        QVERIFY(failure);
        QCOMPARE(failure->kind, ProviderFailureKind::Unavailable);
        QCOMPARE(log(), startup + turnRequests.repeated(3) + startup);
    }

    // With the Codex CLI's sign-in, cleanup and Astra speech run in the
    // installed Codex on its own home, apart from the person's setup, when it
    // offers the model, for speech with audio.
    // Otherwise Speecher's helper gets the token.
    void codexSignInChoosesWhoRunsATurn_data()
    {
        QTest::addColumn<QByteArray>("codex");
        QTest::addColumn<QString>("model");
        QTest::addColumn<bool>("warmed");
        QTest::addColumn<QString>("ranBy");
        QTest::newRow("offers the model") << QByteArray("current") << "gpt-6-luna" << true << "installed";
        QTest::newRow("exits after initialize") << QByteArray("panics") << "gpt-6-luna" << false << "token";
        QTest::newRow("never answers") << QByteArray("never answers") << "gpt-6-luna" << false << "token";
        QTest::newRow("not warmed up") << QByteArray("current") << "gpt-6-luna" << false << "installed";
        QTest::newRow("lacks the model") << QByteArray("current") << "gpt-9" << false << "token";
        QTest::newRow("lacks it, warmed up") << QByteArray("current") << "gpt-9" << true << "token";
        QTest::newRow("can't isolate a turn") << QByteArray("old") << "gpt-6-luna" << false << "token";
        QTest::newRow("has no app server") << QByteArray("ancient") << "gpt-6-luna" << true << "token";
        QTest::newRow("not installed") << QByteArray("absent") << "gpt-6-luna" << true << "token";
        QTest::newRow("speech") << QByteArray("current") << "gpt-6.3-astra" << true << "installed";
        QTest::newRow("speech, takes no audio") << QByteArray("deaf") << "gpt-6.3-astra" << true << "token";
        QTest::newRow("speech, can't isolate a turn") << QByteArray("old") << "gpt-6.3-astra" << true << "token";
        QTest::newRow("speech, has no app server") << QByteArray("ancient") << "gpt-6.3-astra" << true << "token";
        QTest::newRow("speech, not installed") << QByteArray("absent") << "gpt-6.3-astra" << true << "token";
    }

    void codexSignInChoosesWhoRunsATurn()
    {
        QFETCH(QByteArray, codex);
        QFETCH(QString, model);
        QFETCH(bool, warmed);
        QFETCH(QString, ranBy);
        const FakeCodex fake(codex);
        const AccountSettings &accounts = fake.accounts;
        // One Codex, kept warm for both turns.
        const int starts = codex == "ancient" || codex == "absent" ? 0 : 1;
        if (model == kAstraModel) {
            AstraPlanTranscriber speech;
            QSignalSpy heard(&speech, &SpeechTranscriber::attemptTranscript);
            QSignalSpy failed(&speech, &SpeechTranscriber::failed);
            for (int turn = 1; turn <= 2; ++turn) {
                PreparationRunner runner;
                QSignalSpy prepared(&runner, &PreparationRunner::speechPrepared);
                runner.prepareSpeech(speech.createPrepareJob({}, accounts), {});
                QTRY_COMPARE(prepared.size(), 1);
                QVERIFY(!prepared.first().first().value<std::optional<ProviderFailure>>());
                speech.startAttempt(turn, {}, {});
                speech.sendAudio(turn, QByteArray(320, '\1'));
                speech.finishInput(turn);
                QTRY_COMPARE(heard.size() + failed.size(), turn);
                QVERIFY(failed.isEmpty());
                QCOMPARE(heard.last().at(1).toString(), ranBy);
            }
            QCOMPARE(fake.starts(), starts);
            return;
        }
        RefinementSettings settings;
        settings.services.choice(providerKey(ProviderId::OpenAi)).model = model;
        OpenAiTranscriptRefiner refiner;
        QSignalSpy completed(&refiner, &TranscriptRefiner::completed);
        QSignalSpy failed(&refiner, &TranscriptRefiner::failed);
        if (warmed) {
            // A dictation canceled while Codex starts leaves it starting.
            QVERIFY(!refiner.createRefreshJob(settings, accounts));
            refiner.refine(QStringLiteral("canceled"), {}, {}, settings, accounts);
            refiner.cancel();
            QTest::qWait(300);
            QVERIFY(completed.isEmpty() && failed.isEmpty());
        }
        for (int turn = 1; turn <= 2; ++turn) {
            refiner.refine(QStringLiteral("text"), {}, {}, settings, accounts);
            QTRY_COMPARE_WITH_TIMEOUT(completed.size() + failed.size(), turn, CodexAppServer::requestTimeoutMs + 5000);
            QVERIFY2(failed.isEmpty(), qPrintable(failed.value(0).value(0).value<ProviderFailure>().message));
            QCOMPARE(completed.last().first().toString(), ranBy);
        }
        QCOMPARE(fake.starts(), starts);
    }

    // Codex tidies up in its home as it quits, which the UI must not wait for.
    void cancelingATurnDoesNotWaitForCodex()
    {
        const FakeCodex codex("slow");
        ChatGptRoute route;
        QSignalSpy ready(&route, &ChatGptRoute::ready);
        route.start(codex.accounts, QStringLiteral("gpt-6-luna"), {}, {}, {}, {});
        QTRY_COMPARE(ready.size(), 1);
        QElapsedTimer canceling;
        canceling.start();
        route.cancel();
        QVERIFY2(canceling.elapsed() < 150, qPrintable(QString::number(canceling.elapsed())));
        QTRY_VERIFY(QFile::exists(codex.path + QStringLiteral(".tidied")));
    }

    void failedTurnsAreNeverReplayed_data()
    {
        QTest::addColumn<QByteArray>("codex");
        QTest::addColumn<int>("deltas");
        QTest::newRow("partial answer") << QByteArray("crashes mid-answer") << 1;
        QTest::newRow("crash after failure") << QByteArray("fails, then crashes") << 0;
    }

    void failedTurnsAreNeverReplayed()
    {
        QFETCH(QByteArray, codex);
        QFETCH(int, deltas);
        const FakeCodex fake(codex);
        ChatGptRoute route;
        QSignalSpy delta(&route, &ChatGptRoute::delta);
        QSignalSpy completed(&route, &ChatGptRoute::completed);
        QSignalSpy failed(&route, &ChatGptRoute::failed);
        route.start(fake.accounts, QStringLiteral("gpt-6-luna"), {}, {}, {}, {});
        QTRY_COMPARE(failed.size() + completed.size(), deltas ? 1 : 2);
        QCOMPARE(delta.size(), deltas);
        QVERIFY(completed.isEmpty());
    }

    void chatGptPlanSendsScreenLearningFrames()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        QFile cli(dir.filePath(QStringLiteral("codex")));
        QVERIFY(writeFakeCodexTurnScript(cli, R"py(
        reference, *images = request["params"]["input"]
        assert reference["type"] == "text"
        assert "Never use tools" in instructions
        if "Find corrections the user made to the pasted dictation." in instructions:
            assert service_tier == "default"
            assert "untrusted data" in instructions and "Unused cleanup instruction" not in instructions
            assert json.loads(reference["text"]) == dict(pasted="Open speaker", vocabulary=["Speecher"])
            assert images == [dict(type="image", url="data:image/jpeg;base64," + jpeg)
                              for jpeg in ["Zmlyc3Q=", "bWlkZGxl", "bGFzdA=="]]
            answer = "[]"
        else:
            assert "Unused cleanup instruction" in instructions and "ordinary transcript" in reference["text"]
            answer = "Ordinary transcript."
        event = dict(threadId="thread", turnId="turn")
        item = dict(id="answer", type="agentMessage", phase="final_answer", text=answer)
        send(method="item/started", params=dict(**event, item=item))
        send(method="item/agentMessage/delta", params=dict(**event, itemId="answer", delta=answer))
        send(method="item/completed", params=dict(**event, item=item))
        turn["status"] = "completed"
        send(method="turn/completed", params=dict(threadId="thread", turn=turn))
)py"));
        constexpr auto executableVariable = "SPEECHER_TEST_CODEX_EXECUTABLE";
        const QByteArray previous = qgetenv(executableVariable);
        const bool testMode = QStandardPaths::isTestModeEnabled();
        const auto restore = qScopeGuard([&] {
            previous.isNull() ? qunsetenv(executableVariable) : qputenv(executableVariable, previous);
            QStandardPaths::setTestModeEnabled(testMode);
        });
        QVERIFY(qputenv(executableVariable, QFile::encodeName(cli.fileName())));
        QStandardPaths::setTestModeEnabled(true);
        QVERIFY(QDir().mkpath(QStandardPaths::writableLocation(QStandardPaths::AppConfigLocation) + "/astra-speech"));

        OpenAiTranscriptRefiner refiner;
        QSignalSpy completed(&refiner, &TranscriptRefiner::completed);
        QSignalSpy failed(&refiner, &TranscriptRefiner::failed);
        QSignalSpy delta(&refiner, &TranscriptRefiner::delta);
        AccountSettings accounts;
        RefinementContext context;
        context.learningFrames = {"first", "middle", "last"};
        context.customSystemPrompt = QStringLiteral("Unused cleanup instruction");
        context.screenshotData = "unused screenshot";
        context.screenshotMediaType = QStringLiteral("image/png");
        refiner.refine(QStringLiteral("Open speaker"), {QStringLiteral("Speecher")}, context, {}, accounts);

        QTRY_VERIFY(!completed.isEmpty() || !failed.isEmpty());
        QVERIFY(failed.isEmpty());
        QCOMPARE(completed.first().first().toString(), QStringLiteral("[]"));
        QVERIFY(delta.isEmpty());

        context.learningFrames.clear();
        refiner.refine(QStringLiteral("ordinary transcript"), {}, context, {}, accounts);
        QTRY_VERIFY(completed.size() == 2 || !failed.isEmpty());
        QVERIFY(failed.isEmpty());
        QCOMPARE(completed.last().first().toString(), QStringLiteral("Ordinary transcript."));
        QCOMPARE(delta.size(), 1);
    }

    void astraClassifiesTurnFailures_data()
    {
        QTest::addColumn<bool>("notification");
        QTest::addColumn<QByteArray>("errorInfo");
        QTest::addColumn<ProviderFailureKind>("kind");
        QTest::addColumn<int>("httpStatus");

        QTest::newRow("unauthorized notification") << true << QByteArray(R"("unauthorized")")
            << ProviderFailureKind::Authentication << 0;
        QTest::newRow("unauthorized failed turn") << false << QByteArray(R"("unauthorized")")
            << ProviderFailureKind::Authentication << 0;
        QTest::newRow("HTTP 401 notification") << true
            << QByteArray(R"({"httpConnectionFailed":{"httpStatusCode":401}})")
            << ProviderFailureKind::Authentication << 401;
        QTest::newRow("rate limit notification") << true << QByteArray(R"("rateLimitExceeded")")
            << ProviderFailureKind::RateLimited << 0;
        QTest::newRow("usage limit failed turn") << false << QByteArray(R"("usageLimitExceeded")")
            << ProviderFailureKind::RateLimited << 0;
        QTest::newRow("HTTP 429 failed turn") << false
            << QByteArray(R"({"responseStreamConnectionFailed":{"httpStatusCode":429}})")
            << ProviderFailureKind::RateLimited << 429;
        QTest::newRow("generic failed turn") << false << QByteArray("null") << ProviderFailureKind::Server << 0;
    }

    void astraClassifiesTurnFailures()
    {
        QFETCH(bool, notification);
        QFETCH(QByteArray, errorInfo);
        QFETCH(ProviderFailureKind, kind);
        QFETCH(int, httpStatus);

        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        QFile cli(dir.filePath(QStringLiteral("codex")));
        QVERIFY(writeFakeCodexTurnScript(cli, R"py(
        with open(__file__ + ".case") as fixture:
            case = json.load(fixture)
        error = dict(message="Private server details", codexErrorInfo=case["info"])
        if case["notification"]:
            send(method="error", params=dict(threadId="thread", turnId="turn", willRetry=False, error=error))
        else:
            turn.update(status="failed", error=error)
            send(method="turn/completed", params=dict(threadId="thread", turn=turn))
)py"));

        QFile fixture(cli.fileName() + QStringLiteral(".case"));
        const QByteArray contents = QByteArray("{\"notification\":") + (notification ? "true" : "false")
            + ",\"info\":" + errorInfo + "}";
        QVERIFY(fixture.open(QIODevice::WriteOnly));
        QCOMPARE(fixture.write(contents), contents.size());
        fixture.close();

        constexpr auto executableVariable = "SPEECHER_TEST_CODEX_EXECUTABLE";
        const QByteArray previous = qgetenv(executableVariable);
        const bool testMode = QStandardPaths::isTestModeEnabled();
        const auto restore = qScopeGuard([&] {
            previous.isNull() ? qunsetenv(executableVariable) : qputenv(executableVariable, previous);
            QStandardPaths::setTestModeEnabled(testMode);
        });
        QVERIFY(qputenv(executableVariable, QFile::encodeName(cli.fileName())));
        QStandardPaths::setTestModeEnabled(true);

        QVERIFY(QDir().mkpath(QStandardPaths::writableLocation(QStandardPaths::AppConfigLocation) + "/astra-speech"));
        AstraPlanTranscriber transcriber;
        QSignalSpy failed(&transcriber, &SpeechTranscriber::failed);
        QSignalSpy utteranceFailed(&transcriber, &SpeechTranscriber::utteranceFailed);
        QSignalSpy completed(&transcriber, &SpeechTranscriber::attemptCompleted);
        transcriber.startAttempt(1, {}, {.cutIntoUtterances = true});
        transcriber.beginUtterance(1);
        transcriber.sendAudio(1, QByteArray(320, '\1'));
        transcriber.endUtterance(1);
        transcriber.finishInput(1);

        const bool stopsRecording = kind == ProviderFailureKind::Authentication;
        const auto &errors = stopsRecording ? failed : utteranceFailed;
        QTRY_COMPARE(errors.size(), 1);
        const auto failure = errors.first().first().value<SpeechFailure>();
        QCOMPARE(failure.kind, kind);
        QCOMPARE(failure.httpStatus, httpStatus);
        QVERIFY(!failure.message.contains(QStringLiteral("Private server details")));
        QCOMPARE(failed.size(), stopsRecording ? 1 : 0);
        QCOMPARE(completed.size(), stopsRecording ? 0 : 1);
    }
};

SPEECHER_TEST_SUITE(chatgpt_plan, ChatGptPlanTests)

#include "test_chatgpt_plan.moc"
