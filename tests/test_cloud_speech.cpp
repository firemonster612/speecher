#include "common/test_prelude.h"
#include "common/test_http.h"
#include "common/test_secrets.h"
#include "common/test_settings_paths.h"
#include "app/LocalSetup.h"
#include "core/CloudSpeechServices.h"
#include "core/ProviderRatings.h"
#include "core/ProviderReadiness.h"
#include "core/settings/SettingsKeys.h"
#include "core/settings/SpokenLanguages.h"
#include "dictation/DictationPlan.h"
#include "providers/CloudSpeechRequest.h"
#include "providers/CustomEndpoints.h"
#include "providers/EndpointSpeechTranscriber.h"
#include "providers/GeminiProvider.h"
#include "providers/SpeechAudio.h"

#include <QHttpMultiPart>
#include <QJsonArray>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QScopeGuard>
#include <QSignalSpy>

using namespace speecher::test;

// Every cloud speech service is tested against a fake server only: none was
// called for real. Each row asserts the request as the service's own
// documentation gives it (CloudSpeechServices.cpp names the pages).

namespace {

const QStringList kTerms{QStringLiteral("Speecher"), QStringLiteral("Kubernetes, Helm"), QStringLiteral("a <b>")};
const QString kPrompt = QStringLiteral("prompt=Speecher, Kubernetes, Helm, a <b>");

// The speech settings a dictation through the service runs with: its key,
// the fake server as its address, German, and the terms above.
SpeechSettings cloudSettings(const QString &id, const QString &origin)
{
    SpeechSettings speech;
    speech.services.order = {id};
    speech.language = QStringLiteral("de");
    speech.vocabulary = kTerms;
    speech.cloudKeys.insert(id, QStringLiteral("key-") + id);
    speech.cloudAddresses.insert(id, origin);
    return speech;
}

void dictate(SpeechTranscriber &transcriber, const SpeechSettings &speech, quint64 attempt = 1)
{
    transcriber.startAttempt(attempt, speech, {});
    transcriber.sendAudio(attempt, QByteArray(640, '\0'));
    transcriber.finishInput(attempt);
}

QByteArray bodyOf(const QByteArray &request)
{
    return request.mid(request.indexOf("\r\n\r\n") + 4);
}

QByteArray headerValue(const QByteArray &headers, const QByteArray &name)
{
    for (const QByteArray &line : headers.split('\n')) {
        if (line.toLower().startsWith(name.toLower() + ':')) {
            return line.mid(name.size() + 1).trimmed();
        }
    }
    return {};
}

// A value as the expectations write it: a WAV as <wav>, base64 too.
QString shown(const QByteArray &value)
{
    if (value.startsWith("RIFF") || QByteArray::fromBase64(value).startsWith("RIFF")) {
        return QStringLiteral("<wav>");
    }
    return QString::fromUtf8(value);
}

// JSON with the base64 WAV of an input part shown as <wav>, compact.
QString shownJson(const QByteArray &body)
{
    QJsonObject object = QJsonDocument::fromJson(body).object();
    QJsonArray input = object.value(QStringLiteral("input")).toArray();
    for (int i = 0; i < input.size(); ++i) {
        QJsonObject part = input.at(i).toObject();
        part.insert(QStringLiteral("data"), shown(part.value(QStringLiteral("data")).toString().toLatin1()));
        input.replace(i, part);
    }
    if (!input.isEmpty()) object.insert(QStringLiteral("input"), input);
    return QString::fromUtf8(QJsonDocument(object).toJson(QJsonDocument::Compact));
}

// What a request carried, in order: each multipart part as
// "name=value", with " (type)" after the name for a part with a content
// type, or the whole body as "body (type)=value".
QStringList sentParts(const QByteArray &request)
{
    const QByteArray headers = request.left(request.indexOf("\r\n\r\n"));
    const QByteArray contentType = headerValue(headers, "content-type");
    const QByteArray body = bodyOf(request);
    if (!contentType.startsWith("multipart/form-data")) {
        const QString value = contentType == "application/json" ? shownJson(body) : shown(body);
        return {QStringLiteral("body (%1)=%2").arg(QString::fromLatin1(contentType), value)};
    }
    const QByteArray boundary = "--" + contentType.mid(contentType.indexOf("boundary=") + 9).replace("\"", "");
    QStringList parts;
    qsizetype at = body.indexOf(boundary);
    while (at >= 0) {
        const qsizetype start = at + boundary.size() + 2;
        const qsizetype next = body.indexOf(boundary, start);
        if (next < 0) break;
        const QByteArray part = body.mid(start, next - start - 2);
        const QByteArray partHeaders = part.left(part.indexOf("\r\n\r\n"));
        const QByteArray value = part.mid(part.indexOf("\r\n\r\n") + 4);
        const QByteArray disposition = headerValue(partHeaders, "content-disposition");
        const qsizetype nameAt = disposition.indexOf("name=\"") + 6;
        const QString name = QString::fromUtf8(disposition.mid(nameAt, disposition.indexOf('"', nameAt) - nameAt));
        const QByteArray type = headerValue(partHeaders, "content-type");
        parts.append(type.isEmpty() ? QStringLiteral("%1=%2").arg(name, shown(value))
                                    : QStringLiteral("%1 (%2)=%3").arg(name, QString::fromLatin1(type), shown(value)));
        at = next;
    }
    return parts;
}

// Set by the ctest that runs the suites against a real keyring.
bool privateKeyring()
{
    return qEnvironmentVariableIntValue("SPEECHER_TEST_PRIVATE_KEYRING") == 1;
}

QByteArray json(const char *text)
{
    return QByteArray(text);
}

} // namespace

class CloudSpeechTests : public QObject {
    Q_OBJECT

private slots:
    void theTableHasEveryServiceOnce()
    {
        QStringList ids;
        for (const CloudSpeechService &service : cloudSpeechServices()) {
            QVERIFY2(!ids.contains(service.id), qPrintable(service.id));
            ids.append(service.id);
            QCOMPARE(parseProviderId(service.id), std::optional(ProviderId::Cloud));
            QVERIFY(isChainProviderId(ProviderRole::Speech, service.id));
            QVERIFY(!isChainProviderId(ProviderRole::Refinement, service.id));
            QVERIFY(!service.keyUrl.isEmpty());
        }
        QCOMPARE(ids, (QStringList{"openai-api", "groq", "deepgram", "assemblyai", "elevenlabs", "openrouter", "mistral",
                                   "xai", "gemini", "azure-speech", "cohere", "azure-openai", "together", "deepinfra",
                                   "speechmatics"}));
        // "openai" stays the cleanup service that signs in with ChatGPT.
        QCOMPARE(parseProviderId(QStringLiteral("openai")), std::optional(ProviderId::OpenAi));
        QVERIFY(!findCloudSpeechService(QStringLiteral("openai")));
    }

    void everyServiceSendsItsDocumentedRequest_data()
    {
        QTest::addColumn<QString>("id");
        QTest::addColumn<QByteArray>("route");
        QTest::addColumn<QByteArray>("auth");
        QTest::addColumn<QStringList>("parts");
        QTest::addColumn<QByteArray>("response");

        const QString wav = QStringLiteral("file (audio/wav)=<wav>");
        const QByteArray text = httpResponse("200 OK", "application/json", "{\"text\":\" Hallo Welt \"}");
        QTest::newRow("openai-api")
            << QStringLiteral("openai-api") << QByteArray("POST /v1/audio/transcriptions")
            << QByteArray("authorization: bearer key-openai-api")
            << QStringList{wav, "model=gpt-transcribe", "languages[]=de", "keywords[]=Speecher",
                           "keywords[]=Kubernetes, Helm"}
            << httpResponse("200 OK", "application/json", "{\"text\":\"Hallo Welt\",\"languages\":[{\"code\":\"de\"}]}");
        QTest::newRow("groq") << QStringLiteral("groq") << QByteArray("POST /openai/v1/audio/transcriptions")
                              << QByteArray("authorization: bearer key-groq")
                              << QStringList{wav, "model=whisper-large-v3-turbo", "language=de", kPrompt} << text;
        QTest::newRow("deepgram")
            << QStringLiteral("deepgram")
            << QByteArray("POST /v1/listen?smart_format=true&model=nova-3&language=de&keyterm=Speecher"
                          "&keyterm=Kubernetes%2C%20Helm&keyterm=a%20%3Cb%3E")
            << QByteArray("authorization: token key-deepgram") << QStringList{"body (audio/wav)=<wav>"}
            << httpResponse("200 OK", "application/json",
                            "{\"metadata\":{},\"results\":{\"channels\":[{\"alternatives\":"
                            "[{\"transcript\":\"Hallo Welt\",\"confidence\":0.99}]}]}}");
        QTest::newRow("assemblyai")
            << QStringLiteral("assemblyai") << QByteArray("POST /v1/transcribe")
            << QByteArray("authorization: key-assemblyai")
            << QStringList{"audio (audio/wav)=<wav>",
                           "config (application/json)={\"keyterms_prompt\":[\"Speecher\",\"Kubernetes, Helm\",\"a <b>\"],"
                           "\"language_codes\":[\"de\"]}"}
            << httpResponse("200 OK", "application/json",
                            "{\"text\":\"Hallo Welt\",\"llm_response\":\"Hallo, Welt!\",\"llm_error\":null}");
        QTest::newRow("elevenlabs")
            << QStringLiteral("elevenlabs") << QByteArray("POST /v1/speech-to-text") << QByteArray("xi-api-key: key-elevenlabs")
            << QStringList{wav, "model_id=scribe_v3", "language_code=de", "keyterms=Speecher", "keyterms=Kubernetes, Helm"}
            << httpResponse("200 OK", "application/json",
                            "{\"language_code\":\"de\",\"language_probability\":0.98,\"text\":\"Hallo Welt\",\"words\":[]}");
        QTest::newRow("openrouter") << QStringLiteral("openrouter") << QByteArray("POST /api/v1/audio/transcriptions")
                                    << QByteArray("authorization: bearer key-openrouter")
                                    << QStringList{wav, "model=openai/whisper-large-v3", "language=de", kPrompt}
                                    << httpResponse("200 OK", "application/json",
                                                    "{\"text\":\"Hallo Welt\",\"usage\":{\"seconds\":1,\"cost\":0}}");
        QTest::newRow("mistral")
            << QStringLiteral("mistral") << QByteArray("POST /v1/audio/transcriptions")
            << QByteArray("authorization: bearer key-mistral")
            << QStringList{wav, "model=voxtral-mini-transcribe-3", "language=de", "context_bias=Speecher",
                           "context_bias=Kubernetes, Helm", "context_bias=a <b>"}
            << httpResponse("200 OK", "application/json", "{\"text\":\"Hallo Welt\",\"language\":null,\"segments\":[]}");
        // The file last: fields after it may be ignored.
        QTest::newRow("xai") << QStringLiteral("xai") << QByteArray("POST /v1/stt") << QByteArray("authorization: bearer key-xai")
                             << QStringList{"model=grok-voice-transcribe-2.0", "language=de", "keyterm=Speecher",
                                            "keyterm=Kubernetes, Helm", "keyterm=a <b>", wav}
                             << httpResponse("200 OK", "application/json",
                                             "{\"text\":\"Hallo Welt\",\"language\":\"de\",\"duration\":1.0}");
        QTest::newRow("gemini")
            << QStringLiteral("gemini") << QByteArray("POST /v1beta/interactions") << QByteArray("x-goog-api-key: key-gemini")
            << QStringList{"body (application/json)={\"generation_config\":{\"transcription_config\":{\"custom_vocabulary\":"
                           "[\"Speecher\",\"Kubernetes, Helm\",\"a <b>\"],\"language_codes\":[\"de\"]}},\"input\":"
                           "[{\"data\":\"<wav>\",\"mime_type\":\"audio/wav\",\"type\":\"audio\"}],"
                           "\"model\":\"gemini-transcribe-1\"}"}
            << httpResponse("200 OK", "application/json",
                            "{\"id\":\"interactions/1\",\"status\":\"completed\",\"steps\":[{\"type\":\"model_output\","
                            "\"content\":[{\"type\":\"text\",\"text\":\"Hallo Welt\"}]}]}");
        QTest::newRow("azure-speech")
            << QStringLiteral("azure-speech")
            << QByteArray("POST /speechtotext/transcriptions:transcribe?api-version=2025-10-15")
            << QByteArray("ocp-apim-subscription-key: key-azure-speech")
            << QStringList{"audio (audio/wav)=<wav>",
                           "definition={\"enhancedMode\":{\"enabled\":true,\"model\":\"MAI-Transcribe-2.5\"},"
                           "\"locales\":[\"de\"],\"phraseList\":{\"phrases\":[\"Speecher\",\"Kubernetes, Helm\",\"a <b>\"]}}"}
            << httpResponse("200 OK", "application/json",
                            "{\"durationMilliseconds\":1000,\"combinedPhrases\":[{\"channel\":0,\"text\":\"Hallo Welt\"}],"
                            "\"phrases\":[]}");
        // Takes no vocabulary at all.
        QTest::newRow("cohere") << QStringLiteral("cohere") << QByteArray("POST /v2/audio/transcriptions")
                                << QByteArray("authorization: bearer key-cohere")
                                << QStringList{wav, "model=cohere-transcribe-2.0", "language=de"} << text;
        QTest::newRow("azure-openai") << QStringLiteral("azure-openai") << QByteArray("POST /openai/v1/audio/transcriptions")
                                      << QByteArray("api-key: key-azure-openai")
                                      << QStringList{wav, "model=gpt-transcribe", "languages[]=de", "keywords[]=Speecher",
                                                     "keywords[]=Kubernetes, Helm"}
                                      << text;
        // The model before the file.
        QTest::newRow("together") << QStringLiteral("together") << QByteArray("POST /v1/audio/transcriptions")
                                  << QByteArray("authorization: bearer key-together")
                                  << QStringList{"model=openai/whisper-large-v3", "language=de", kPrompt, wav} << text;
        QTest::newRow("deepinfra") << QStringLiteral("deepinfra") << QByteArray("POST /v1/openai/audio/transcriptions")
                                   << QByteArray("authorization: bearer key-deepinfra")
                                   << QStringList{wav, "model=openai/whisper-large-v3-turbo", "language=de", kPrompt}
                                   << text;
        QTest::newRow("speechmatics")
            << QStringLiteral("speechmatics") << QByteArray("POST /v2/jobs?wait=50&format=txt")
            << QByteArray("authorization: bearer key-speechmatics")
            << QStringList{"data_file (audio/wav)=<wav>",
                           "config={\"transcription_config\":{\"additional_vocab\":[{\"content\":\"Speecher\"},"
                           "{\"content\":\"Kubernetes, Helm\"},{\"content\":\"a <b>\"}],\"language\":\"de\","
                           "\"model\":\"melia-1\"},\"type\":\"transcription\"}"}
            << httpResponse("201 Created", "application/json", "{\"id\":\"a1b2\",\"status\":\"done\",\"txt\":\"Hallo Welt\"}");
    }

    void everyServiceSendsItsDocumentedRequest()
    {
        QFETCH(QString, id);
        QFETCH(QByteArray, route);
        QFETCH(QByteArray, auth);
        QFETCH(QStringList, parts);
        QFETCH(QByteArray, response);
        FakeServer server;
        server.route(route, response);
        CloudSpeechTranscriber transcriber(*findCloudSpeechService(id));
        QSignalSpy transcript(&transcriber, &SpeechTranscriber::attemptTranscript);
        QSignalSpy completed(&transcriber, &SpeechTranscriber::attemptCompleted);
        QSignalSpy failed(&transcriber, &SpeechTranscriber::failed);
        SpeechSettings speech = cloudSettings(id, server.origin());
        if (id == QStringLiteral("gemini")) {
            QCOMPARE(findCloudSpeechService(id)->defaultModel(), QStringLiteral("gemini-3.5-transcribe"));
            speech.services.choice(id).model = QStringLiteral("gemini-transcribe-1");
        }
        QCOMPARE(transcriber.prepare(speech, {}).has_value(), false);

        dictate(transcriber, speech);

        QTRY_COMPARE_WITH_TIMEOUT(completed.size() + failed.size(), 1, 3000);
        QCOMPARE(server.requests.size(), 1);
        const QByteArray request = server.requests.first();
        QCOMPARE(request.left(request.indexOf(" HTTP/1.1")), route);
        QVERIFY2(headersOf(request).contains("\r\n" + auth + "\r\n"), headersOf(request).constData());
        QCOMPARE(sentParts(request), parts);
        QCOMPARE(failed.size(), 0);
        QCOMPARE(transcript.size(), 1);
        QCOMPARE(transcript.first().at(1).toString(), QStringLiteral("Hallo Welt"));
    }

    void geminiSendsAudioAndRefinesTextThroughTheProxy()
    {
        FakeServer server;
        const QByteArray complete = httpResponse("200 OK", "application/json",
            R"({"candidates":[{"finishReason":"STOP","content":{"parts":[{"thought":true,"text":"hidden"},{"text":"    Hallo "},{"text":"Welt!"}]}}]})");
        server.route("POST /v1beta/models/gemini-helium:generateContent", complete);
        server.route("POST /v1beta/models/gemini-4-neon:generateContent", complete);
        AccountSettings accounts;
        accounts.geminiAuthMode = GeminiAuthMode::Cliproxy;
        accounts.cliproxyBaseUrl = server.origin() + QStringLiteral("/v1/");
        accounts.cliproxyApiKey = QStringLiteral("proxy-key");
        accounts.geminiApiKey = QStringLiteral("google-key");

        GeminiSpeechTranscriber transcriber(nullptr);
        SpeechSettings speech;
        speech.language = QStringLiteral("de");
        speech.vocabulary = kTerms;
        QVERIFY(!transcriber.prepare(speech, accounts));
        QSignalSpy words(&transcriber, &SpeechTranscriber::attemptTranscript);
        dictate(transcriber, speech);
        QTRY_COMPARE(words.size(), 1);
        QCOMPARE(words.first().last().toString(), QStringLiteral("Hallo Welt!"));
        QCOMPARE(server.requests.size(), 1);
        QCOMPARE(headerValue(headersOf(server.requests.first()), "x-goog-api-key"), "proxy-key");
        const auto body = server.jsonBody(0);
        QVERIFY(body.contains("systemInstruction"));
        const auto parts = body["contents"].toArray().first().toObject()["parts"].toArray();
        QCOMPARE(parts.size(), 2);
        const auto prompt = parts.first().toObject()["text"].toString();
        QVERIFY(prompt.contains(QStringLiteral("Speecher")));
        QVERIFY(prompt.contains(QStringLiteral("\"spoken_language\":\"de\"")));
        const auto audio = parts.last().toObject()["inlineData"].toObject();
        QCOMPARE(audio["mimeType"].toString(), QStringLiteral("audio/wav"));
        const auto wav = QByteArray::fromBase64(audio["data"].toString().toLatin1());
        QVERIFY(wav.startsWith("RIFF"));
        QCOMPARE(wav.mid(44), QByteArray(640, '\0'));

        GeminiTranscriptRefiner refiner(nullptr);
        RefinementSettings cleanup;
        cleanup.services.choice(QStringLiteral("gemini-ai")).model = QStringLiteral("gemini-4-neon");
        RefinementContext context;
        context.target.secure = true;
        context.screenshotMediaType = QStringLiteral("image/png");
        context.screenshotData = QByteArray("private");
        QSignalSpy result(&refiner, &TranscriptRefiner::completed);
        refiner.refine(QStringLiteral("hallo welt"), {}, context, cleanup, accounts);
        QTRY_COMPARE(result.size(), 1);
        QCOMPARE(result.first().first().toString(), QStringLiteral("    Hallo Welt!"));
        QCOMPARE(server.requests.size(), 2);
        const auto text = server.jsonBody(1)["contents"].toArray().first().toObject()["parts"].toArray();
        QCOMPARE(text.size(), 1);
        QVERIFY(text.first().toObject()["text"].toString().contains(QStringLiteral("hallo welt")));
    }

    void geminiKeyUsesItsSavedAddressAndAllowsBackupForMissingModelsAndInvalidKeys()
    {
        FakeServer server;
        const QByteArray route = "POST /v1beta/models/gemini-helium:generateContent";
        server.route(route, httpResponse("404 Not Found", "application/json", "{}"));
        server.route(route, httpResponse("400 Bad Request", "application/json",
            R"({"error":{"details":[{"reason":"API_KEY_INVALID"}]}})"));
        SettingsStore store;
        store.raw().clear();
        store.raw().setValue(SettingsKeys::CloudSpeechKeys, storedCloudSpeechKeys({{"gemini", "google-key"}}));
        QVERIFY(store.edit([&](AppSettings &draft) {
            draft.accounts.geminiAuthMode = GeminiAuthMode::ApiKey;
            draft.speech.cloudAddresses.insert(QStringLiteral("gemini"), server.origin());
            return true;
        }));
        const auto settings = store.snapshot();
        LiveFacts facts;
        facts.signedIn.insert(QStringLiteral("gemini-ai"), false); // Previous CLI sign-in.
        QCOMPARE(fallbackProblem(ProviderRole::Speech, QStringLiteral("gemini-ai"), settings, facts), FallbackProblem::None);
        GeminiTranscriptRefiner refiner(nullptr);
        QSignalSpy failed(&refiner, &TranscriptRefiner::failed);
        refiner.refine(QStringLiteral("hello"), {}, {}, settings.refinement, settings.accounts);
        QTRY_COMPARE(failed.size(), 1);
        QCOMPARE(server.requests.size(), 1);
        QCOMPARE(headerValue(headersOf(server.requests.first()), "x-goog-api-key"), "google-key");
        QCOMPARE(failed.first().first().value<ProviderFailure>().kind, ProviderFailureKind::Unavailable);
        refiner.refine(QStringLiteral("hello"), {}, {}, settings.refinement, settings.accounts);
        QTRY_COMPARE(failed.size(), 2);
        QCOMPARE(failed.last().first().value<ProviderFailure>().kind, ProviderFailureKind::Authentication);
        store.raw().clear();
    }

#ifdef Q_OS_UNIX
    void antigravityChecksAudioReadsBeforeAcceptingTheFinalResult()
    {
        QTemporaryDir dir;
        QFile cli(dir.filePath(QStringLiteral("agy")));
        QVERIFY(cli.open(QIODevice::WriteOnly));
        const QByteArray script = R"sh(#!/bin/sh
set -eu
read -r prompt
test -s speech.wav
case "$prompt" in *speech.wav*) ;; *) exit 1 ;; esac
for path in speech.wav ./speech.wav; do
    printf '{"step_update":{"step_type":"tool","tool_name":"read_file","state":"DONE","tool_info":{"parameters":{"Path":"%s"}}}}\n' "$path"
done
printf '%s' '{"event":"result","result":{"status":"SUCCESS","response":"Hello."}}'
)sh";
        QCOMPARE(cli.write(script), script.size());
        cli.close();
        QVERIFY(cli.setPermissions(QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner));
        constexpr auto variable = "SPEECHER_TEST_ANTIGRAVITY_EXECUTABLE";
        const QByteArray previous = qgetenv(variable);
        const auto restore = qScopeGuard([&] { previous.isNull() ? qunsetenv(variable) : qputenv(variable, previous); });
        QVERIFY(qputenv(variable, QFile::encodeName(cli.fileName())));
        GeminiSpeechTranscriber transcriber(nullptr);
        QVERIFY(!transcriber.prepare({}, {}));
        QSignalSpy words(&transcriber, &SpeechTranscriber::attemptTranscript);
        dictate(transcriber, {});
        QTRY_COMPARE(words.size(), 1);
        QCOMPARE(words.first().last().toString(), QStringLiteral("Hello."));
    }
#endif

    void geminiRejectsTruncatedOutput()
    {
        FakeServer server;
        server.route("POST /v1beta/models/gemini-helium:generateContent", httpResponse("200 OK", "application/json",
            R"({"candidates":[{"finishReason":"MAX_TOKENS","content":{"parts":[{"text":"partial"}]}}]})"));
        AccountSettings accounts;
        accounts.geminiAuthMode = GeminiAuthMode::Cliproxy;
        accounts.cliproxyBaseUrl = server.origin();
        accounts.cliproxyApiKey = QStringLiteral("proxy-key");
        GeminiTranscriptRefiner refiner(nullptr);
        QSignalSpy result(&refiner, &TranscriptRefiner::completed);
        QSignalSpy failed(&refiner, &TranscriptRefiner::failed);
        refiner.refine(QStringLiteral("rough"), {}, {}, {}, accounts);
        QTRY_COMPARE(failed.size(), 1);
        QCOMPARE(failed.first().first().value<ProviderFailure>().kind, ProviderFailureKind::InvalidResult);
        QVERIFY(result.isEmpty());
    }

    // Automatic leaves the language to the service: no field, or the value
    // the service needs to detect it.
    void astraPostsEachRecordingUtteranceOnceAndInOrder()
    {
        const QString service = QStringLiteral("openai-api");
        FakeServer server;
        for (const QByteArray &word : {QByteArray("Hello"), QByteArray("world")}) {
            server.route("POST /v1/responses", httpResponse("200 OK", "text/event-stream",
                "event: response.output_text.delta\ndata: {\"delta\":\"" + word
                + "\"}\n\nevent: response.completed\ndata: {}\n\n"));
        }
        SpeechSettings speech = cloudSettings(service, server.origin());
        speech.services.choice(service).model = QStringLiteral("gpt-6.3-astra");
        CloudSpeechTranscriber transcriber(*findCloudSpeechService(service));
        QSignalSpy words(&transcriber, &SpeechTranscriber::finalTranscript);
        QSignalSpy done(&transcriber, &SpeechTranscriber::attemptCompleted);
        transcriber.startAttempt(1, speech, {.cutIntoUtterances = true});
        for (int i = 0; i < 2; ++i) {
            transcriber.beginUtterance(1);
            transcriber.sendAudio(1, QByteArray(640, char(i)));
            transcriber.endUtterance(1);
        }
        transcriber.finishInput(1);
        QTRY_COMPARE_WITH_TIMEOUT(done.count(), 1, 3000);
        QCOMPARE(server.requests.size(), 2);
        QCOMPARE(words.size(), 2);
        QCOMPARE(words.first().last().toString(), QStringLiteral("Hello"));
        QCOMPARE(words.last().last().toString(), QStringLiteral("world"));
    }

    void astraSendsTheCleanupEffort_data()
    {
        QTest::addColumn<bool>("cleanup");
        QTest::addColumn<QString>("effort");
        QTest::addColumn<QString>("sentEffort");
        QTest::newRow("high") << true << "high" << "high";
        QTest::newRow("empty") << true << QString() << "low";
        QTest::newRow("verbatim") << false << QString() << "medium";
    }

    void astraSendsTheCleanupEffort()
    {
        QFETCH(bool, cleanup);
        QFETCH(QString, effort);
        QFETCH(QString, sentEffort);
        const QString service = QStringLiteral("openai-api");
        FakeServer server;
        server.route("POST /v1/responses", httpResponse("200 OK", "text/event-stream",
            "event: response.output_text.delta\ndata: {\"delta\":\"Hello\"}\n\n"
            "event: response.completed\ndata: {}\n\n"));
        SpeechSettings speech = cloudSettings(service, server.origin());
        speech.services.choice(service).model = QStringLiteral("gpt-6.3-astra");
        speech.services.choice(service).effort = QStringLiteral("medium");
        SpeechAttemptOptions options;
        if (cleanup) {
            options.cleanup = SpeechCleanup{.style = QStringLiteral("balanced"), .effort = effort};
        }
        CloudSpeechTranscriber transcriber(*findCloudSpeechService(service));
        QSignalSpy done(&transcriber, &SpeechTranscriber::attemptCompleted);

        transcriber.startAttempt(1, speech, options);
        transcriber.sendAudio(1, QByteArray(640, 'a'));
        transcriber.finishInput(1);

        QTRY_COMPARE_WITH_TIMEOUT(done.count(), 1, 3000);
        QCOMPARE(server.requests.size(), 1);
        const QJsonObject body = server.jsonBody(0);
        QCOMPARE(body.value(QStringLiteral("reasoning")).toObject().value(QStringLiteral("effort")).toString(),
                 sentEffort);
        QCOMPARE(body.value(QStringLiteral("instructions")).toString().contains(QStringLiteral("Transcribe faithfully")),
                 !cleanup);
    }

    void automaticLeavesTheLanguageToTheService_data()
    {
        QTest::addColumn<QString>("id");
        QTest::addColumn<QString>("sent");
        QTest::addColumn<QString>("notSent");
        QTest::newRow("openai-api") << QStringLiteral("openai-api") << QString() << QStringLiteral("languages[]");
        QTest::newRow("deepgram") << QStringLiteral("deepgram") << QStringLiteral("detect_language=true")
                                  << QStringLiteral("&language=");
        QTest::newRow("speechmatics") << QStringLiteral("speechmatics") << QStringLiteral("\"language\":\"multi\"")
                                      << QString();
        QTest::newRow("assemblyai") << QStringLiteral("assemblyai") << QString() << QStringLiteral("language_codes");
        // Mistral refuses a code longer than two letters, so it detects.
        QTest::newRow("mistral three letters") << QStringLiteral("mistral") << QString() << QStringLiteral("language");
    }

    void automaticLeavesTheLanguageToTheService()
    {
        QFETCH(QString, id);
        QFETCH(QString, sent);
        QFETCH(QString, notSent);
        // The server records the request whatever it answers.
        FakeServer server;
        CloudSpeechTranscriber transcriber(*findCloudSpeechService(id));
        SpeechSettings speech = cloudSettings(id, server.origin());
        speech.language = id == QLatin1String("mistral") ? QStringLiteral("haw") : QStringLiteral("auto");
        speech.vocabulary.clear();

        dictate(transcriber, speech);

        QTRY_COMPARE_WITH_TIMEOUT(server.requests.size(), 1, 3000);
        const QByteArray request = server.requests.first();
        const QString seen = QString::fromUtf8(request.left(request.indexOf("\r\n"))) + u'\n'
            + sentParts(request).join(u'\n');
        if (!sent.isEmpty()) QVERIFY2(seen.contains(sent), qPrintable(seen));
        if (!notSent.isEmpty()) QVERIFY2(!seen.contains(notSent), qPrintable(seen));
    }

    // In a recording each utterance carries the end of the text before it
    // where the service takes a prompt, after the terms where they go there.
    void aRecordingSendsTheTextBeforeAsThePrompt()
    {
        const auto sent = [](const QString &id, const QStringList &terms) {
            const CloudSpeechService &service = *findCloudSpeechService(id);
            FakeServer server;
            const CloudSpeechInput input{.address = server.origin(), .key = QStringLiteral("k"),
                                         .terms = cloudVocabularyTerms(service, terms),
                                         .context = QStringLiteral("Earlier words")};
            const SpeechUpload upload = cloudSpeechUpload(service, input, QByteArray(320, '\0'));
            QNetworkAccessManager network;
            QNetworkReply *reply = upload.parts ? network.post(upload.request, upload.parts)
                                                : network.post(upload.request, upload.body);
            if (upload.parts) upload.parts->setParent(reply);
            if (!QTest::qWaitFor([reply] { return reply->isFinished(); }, 3000)) return QStringList();
            reply->deleteLater();
            return server.requests.isEmpty() ? QStringList() : sentParts(server.requests.first());
        };
        QVERIFY(sent(QStringLiteral("groq"), {QStringLiteral("Speecher")})
                    .contains(QStringLiteral("prompt=Speecher. Earlier words")));
        QVERIFY(sent(QStringLiteral("openai-api"), {QStringLiteral("Speecher")})
                    .contains(QStringLiteral("prompt=Earlier words")));
        QVERIFY(!sent(QStringLiteral("deepgram"), {}).join(u'\n').contains(QStringLiteral("Earlier words")));
    }

    // A server error with the service's error body is worded with its
    // message; an empty transcript is silence; a refused key fails for
    // good, so the walk moves to the next service.
    void eachStyleWordsServerErrors_data()
    {
        QTest::addColumn<QString>("id");
        QTest::addColumn<QByteArray>("route");
        QTest::addColumn<QByteArray>("response");
        QTest::addColumn<QString>("message");
        QTest::newRow("multipart, OpenAI's shape")
            << QStringLiteral("openai-api") << QByteArray("POST /v1/audio/transcriptions")
            << httpResponse("400 Bad Request", "application/json", "{\"error\":{\"message\":\"Invalid keyword\",\"code\":null}}")
            << QStringLiteral("OpenAI API failed: Invalid keyword");
        QTest::newRow("multipart, ElevenLabs' validation")
            << QStringLiteral("elevenlabs") << QByteArray("POST /v1/speech-to-text")
            << httpResponse("422 Unprocessable Entity", "application/json",
                            "{\"detail\":[{\"loc\":[\"body\",\"model_id\"],\"msg\":\"Field required\",\"type\":\"missing\"}]}")
            << QStringLiteral("ElevenLabs failed: Field required");
        QTest::newRow("audio and config, AssemblyAI's problem")
            << QStringLiteral("assemblyai") << QByteArray("POST /v1/transcribe")
            << httpResponse("400 Bad Request", "application/json",
                            "{\"status\":400,\"title\":\"Bad Request\",\"detail\":\"Unknown config field\"}")
            << QStringLiteral("AssemblyAI failed: Unknown config field");
        QTest::newRow("audio and config, Speechmatics' job")
            << QStringLiteral("speechmatics") << QByteArray("POST /v2/jobs?wait=50&format=txt")
            << httpResponse("400 Bad Request", "application/json",
                            "{\"code\":400,\"error\":\"Job rejected\",\"detail\":\"Job config JSON is invalid\"}")
            << QStringLiteral("Speechmatics failed: Job rejected: Job config JSON is invalid");
        QTest::newRow("raw audio, Deepgram's")
            << QStringLiteral("deepgram")
            << QByteArray("POST /v1/listen?smart_format=true&model=nova-3&language=de")
            << httpResponse("400 Bad Request", "application/json",
                            "{\"err_code\":\"Bad Request\",\"err_msg\":\"Bad language\",\"request_id\":\"r\"}")
            << QStringLiteral("Deepgram failed: Bad language");
        QTest::newRow("base64 json, Google's")
            << QStringLiteral("gemini") << QByteArray("POST /v1beta/interactions")
            << httpResponse("400 Bad Request", "application/json",
                            "{\"error\":{\"code\":400,\"message\":\"Invalid audio\",\"status\":\"INVALID_ARGUMENT\"}}")
            << QStringLiteral("Google Gemini failed: Invalid audio");
    }

    void eachStyleWordsServerErrors()
    {
        QFETCH(QString, id);
        QFETCH(QByteArray, route);
        QFETCH(QByteArray, response);
        QFETCH(QString, message);
        FakeServer server;
        server.route(route, response);
        CloudSpeechTranscriber transcriber(*findCloudSpeechService(id));
        QSignalSpy failed(&transcriber, &SpeechTranscriber::failed);
        SpeechSettings speech = cloudSettings(id, server.origin());
        speech.vocabulary.clear();

        dictate(transcriber, speech);

        QTRY_COMPARE_WITH_TIMEOUT(failed.size(), 1, 3000);
        const auto failure = failed.first().first().value<SpeechFailure>();
        QCOMPARE(failure.message, message);
        QVERIFY(!failure.retryable);
    }

    void anEmptyTranscriptIsSilence_data()
    {
        QTest::addColumn<QString>("id");
        QTest::addColumn<QByteArray>("route");
        QTest::addColumn<QByteArray>("body");
        QTest::newRow("multipart") << QStringLiteral("groq") << QByteArray("POST /openai/v1/audio/transcriptions")
                                   << json("{\"text\":\"\"}");
        QTest::newRow("audio and config") << QStringLiteral("azure-speech")
                                          << QByteArray("POST /speechtotext/transcriptions:transcribe?api-version=2025-10-15")
                                          << json("{\"durationMilliseconds\":0,\"combinedPhrases\":[],\"phrases\":[]}");
        QTest::newRow("raw audio") << QStringLiteral("deepgram")
                                   << QByteArray("POST /v1/listen?smart_format=true&model=nova-3&language=de")
                                   << json("{\"results\":{\"channels\":[{\"alternatives\":[{\"transcript\":\"\"}]}]}}");
        QTest::newRow("base64 json") << QStringLiteral("gemini") << QByteArray("POST /v1beta/interactions")
                                     << json("{\"status\":\"completed\",\"steps\":[{\"content\":[]}]}");
    }

    void anEmptyTranscriptIsSilence()
    {
        QFETCH(QString, id);
        QFETCH(QByteArray, route);
        QFETCH(QByteArray, body);
        FakeServer server;
        server.route(route, httpResponse("200 OK", "application/json", body));
        CloudSpeechTranscriber transcriber(*findCloudSpeechService(id));
        QSignalSpy transcript(&transcriber, &SpeechTranscriber::attemptTranscript);
        QSignalSpy completed(&transcriber, &SpeechTranscriber::attemptCompleted);
        QSignalSpy failed(&transcriber, &SpeechTranscriber::failed);
        SpeechSettings speech = cloudSettings(id, server.origin());
        speech.vocabulary.clear();

        dictate(transcriber, speech);

        QTRY_COMPARE_WITH_TIMEOUT(completed.size() + failed.size(), 1, 3000);
        QCOMPARE(failed.size(), 0);
        QCOMPARE(transcript.size(), 0);
    }

    // An answer with no step at all holds no transcript; only an empty last
    // list is silence.
    void anEmptyListBeforeTheLastFails()
    {
        FakeServer server;
        server.route("POST /v1beta/interactions",
                     httpResponse("200 OK", "application/json", "{\"status\":\"in_progress\",\"steps\":[]}"));
        CloudSpeechTranscriber transcriber(*findCloudSpeechService(QStringLiteral("gemini")));
        QSignalSpy failed(&transcriber, &SpeechTranscriber::failed);
        dictate(transcriber, cloudSettings(QStringLiteral("gemini"), server.origin()));
        QTRY_COMPARE_WITH_TIMEOUT(failed.size(), 1, 3000);
        QCOMPARE(failed.first().first().value<SpeechFailure>().kind, ProviderFailureKind::InvalidResult);
    }

    // A dictation larger than a service takes in one request is not sent,
    // and the next service may take it. Each service in the table whose
    // limit a test can fill in memory.
    void aDictationTooLargeForTheServiceIsNotSent_data()
    {
        QTest::addColumn<QString>("id");
        constexpr qsizetype kLargestFilled = 100'000'000;
        for (const CloudSpeechService &service : cloudSpeechServices()) {
            if (service.maxRequestBytes > 0 && service.maxRequestBytes <= kLargestFilled) {
                QTest::newRow(qPrintable(service.id)) << service.id;
            }
        }
    }

    void aDictationTooLargeForTheServiceIsNotSent()
    {
        QFETCH(QString, id);
        const CloudSpeechService &service = *findCloudSpeechService(id);
        FakeServer server;
        CloudSpeechTranscriber transcriber(service);
        QSignalSpy failed(&transcriber, &SpeechTranscriber::failed);
        transcriber.startAttempt(1, cloudSettings(id, server.origin()), {});
        // Audio as large as the limit, so the request around it is larger.
        transcriber.sendAudio(1, QByteArray(service.maxRequestBytes, '\0'));
        transcriber.finishInput(1);

        QTRY_COMPARE_WITH_TIMEOUT(failed.size(), 1, 10000);
        const auto failure = failed.first().first().value<SpeechFailure>();
        QCOMPARE(failure.kind, ProviderFailureKind::Unavailable);
        QVERIFY(permitsProviderFallback(failure.kind));
        QCOMPARE(failure.message, service.label + QStringLiteral(" failed: the dictation is too long for one request, "
                                                                 "which takes at most %1 MB")
                                                      .arg(service.maxRequestBytes / 1'000'000));
        QCOMPARE(server.requests.size(), 0);
    }

    // A dictation longer than a service takes in one request is not sent,
    // though it is under the size limit, and the next service may take it.
    // Each service in the table whose limit a test can fill in memory.
    void aDictationTooLongForTheServiceIsNotSent_data()
    {
        QTest::addColumn<QString>("id");
        constexpr qsizetype kLargestFilled = 100'000'000;
        for (const CloudSpeechService &service : cloudSpeechServices()) {
            const qsizetype limit = qsizetype(service.maxAudioMinutes) * 60 * kSpeechBytesPerSecond;
            if (service.maxAudioMinutes > 0 && limit <= kLargestFilled) {
                QTest::newRow(qPrintable(service.id)) << service.id;
            }
        }
    }

    void aDictationTooLongForTheServiceIsNotSent()
    {
        QFETCH(QString, id);
        const CloudSpeechService &service = *findCloudSpeechService(id);
        const qsizetype limit = qsizetype(service.maxAudioMinutes) * 60 * kSpeechBytesPerSecond;
        QVERIFY(service.maxRequestBytes == 0 || limit < service.maxRequestBytes);
        FakeServer server;
        CloudSpeechTranscriber transcriber(service);
        QSignalSpy failed(&transcriber, &SpeechTranscriber::failed);
        transcriber.startAttempt(1, cloudSettings(id, server.origin()), {});
        // One sample past the limit.
        transcriber.sendAudio(1, QByteArray(limit + 2, '\0'));
        transcriber.finishInput(1);

        QTRY_COMPARE_WITH_TIMEOUT(failed.size(), 1, 10000);
        const auto failure = failed.first().first().value<SpeechFailure>();
        QCOMPARE(failure.kind, ProviderFailureKind::Unavailable);
        QVERIFY(permitsProviderFallback(failure.kind));
        QVERIFY2(failure.message.startsWith(service.label + QStringLiteral(" failed: the dictation is too long for one "
                                                                           "request, which takes at most ")),
                 qPrintable(failure.message));
        QCOMPARE(server.requests.size(), 0);
    }

    // AssemblyAI's limit reads as a person says it.
    void aDurationLimitIsWordedInMinutes()
    {
        FakeServer server;
        CloudSpeechTranscriber transcriber(*findCloudSpeechService(QStringLiteral("assemblyai")));
        QSignalSpy failed(&transcriber, &SpeechTranscriber::failed);
        transcriber.startAttempt(1, cloudSettings(QStringLiteral("assemblyai"), server.origin()), {});
        transcriber.sendAudio(1, QByteArray(qsizetype(20) * 60 * kSpeechBytesPerSecond + 2, '\0'));
        transcriber.finishInput(1);

        QTRY_COMPARE_WITH_TIMEOUT(failed.size(), 1, 10000);
        QCOMPARE(failed.first().first().value<SpeechFailure>().message,
                 QStringLiteral("AssemblyAI failed: the dictation is too long for one request, which takes at most "
                                "20 minutes"));
    }

    // Anything but the transcript, such as a page a wrong address answered
    // with, is a failure, not silence.
    void anAnswerWithoutTheTextFails()
    {
        FakeServer server;
        server.route("POST /v1/stt", httpResponse("200 OK", "text/html", "<html>login</html>"));
        CloudSpeechTranscriber transcriber(*findCloudSpeechService(QStringLiteral("xai")));
        QSignalSpy failed(&transcriber, &SpeechTranscriber::failed);
        dictate(transcriber, cloudSettings(QStringLiteral("xai"), server.origin()));
        QTRY_COMPARE_WITH_TIMEOUT(failed.size(), 1, 3000);
        QCOMPARE(failed.first().first().value<SpeechFailure>().kind, ProviderFailureKind::InvalidResult);
    }

    void aRefusedKeyFailsForGoodAndFallsBack_data()
    {
        QTest::addColumn<QString>("id");
        QTest::addColumn<QByteArray>("route");
        QTest::newRow("multipart") << QStringLiteral("mistral") << QByteArray("POST /v1/audio/transcriptions");
        QTest::newRow("audio and config") << QStringLiteral("assemblyai") << QByteArray("POST /v1/transcribe");
        QTest::newRow("raw audio") << QStringLiteral("deepgram")
                                   << QByteArray("POST /v1/listen?smart_format=true&model=nova-3&language=de");
        QTest::newRow("base64 json") << QStringLiteral("gemini") << QByteArray("POST /v1beta/interactions");
    }

    void aRefusedKeyFailsForGoodAndFallsBack()
    {
        QFETCH(QString, id);
        QFETCH(QByteArray, route);
        FakeServer server;
        server.route(route, httpResponse("401 Unauthorized", "application/json", "{\"message\":\"Invalid API key\"}"));
        CloudSpeechTranscriber transcriber(*findCloudSpeechService(id));
        QSignalSpy failed(&transcriber, &SpeechTranscriber::failed);
        SpeechSettings speech = cloudSettings(id, server.origin());
        speech.vocabulary.clear();

        dictate(transcriber, speech);

        QTRY_COMPARE_WITH_TIMEOUT(failed.size(), 1, 3000);
        const auto failure = failed.first().first().value<SpeechFailure>();
        QCOMPARE(failure.kind, ProviderFailureKind::Authentication);
        QVERIFY(!failure.retryable);
        QVERIFY(permitsProviderFallback(failure.kind));
        QCOMPARE(server.requests.size(), 1);
    }

    // Two cloud services in one order each send their own key, and a key
    // saved for one never reaches the other.
    void eachServiceSendsItsOwnKey()
    {
        FakeServer groqServer;
        FakeServer mistralServer;
        groqServer.route("POST /openai/v1/audio/transcriptions", httpResponse("200 OK", "application/json", "{\"text\":\"a\"}"));
        mistralServer.route("POST /v1/audio/transcriptions", httpResponse("200 OK", "application/json", "{\"text\":\"b\"}"));
        SpeechSettings speech;
        speech.services.order = {QStringLiteral("groq"), QStringLiteral("mistral")};
        speech.cloudKeys = {{QStringLiteral("groq"), QStringLiteral("gsk_one")},
                            {QStringLiteral("mistral"), QStringLiteral("mistral-two")}};
        speech.cloudAddresses = {{QStringLiteral("groq"), groqServer.origin()},
                                 {QStringLiteral("mistral"), mistralServer.origin()}};
        CloudSpeechTranscriber groq(*findCloudSpeechService(QStringLiteral("groq")));
        CloudSpeechTranscriber mistral(*findCloudSpeechService(QStringLiteral("mistral")));

        dictate(groq, chainSpeechSettings(speech, QStringLiteral("groq")));
        dictate(mistral, chainSpeechSettings(speech, QStringLiteral("mistral")));

        QTRY_COMPARE_WITH_TIMEOUT(groqServer.requests.size(), 1, 3000);
        QTRY_COMPARE_WITH_TIMEOUT(mistralServer.requests.size(), 1, 3000);
        QVERIFY(headersOf(groqServer.requests.first()).contains("authorization: bearer gsk_one\r\n"));
        QVERIFY(!headersOf(groqServer.requests.first()).contains("mistral-two"));
        QVERIFY(headersOf(mistralServer.requests.first()).contains("authorization: bearer mistral-two\r\n"));
        QVERIFY(!headersOf(mistralServer.requests.first()).contains("gsk_one"));

        speech.cloudKeys.remove(QStringLiteral("mistral"));
        QCOMPARE(mistral.prepare(speech, {})->message, QStringLiteral("Add your Mistral API key."));
    }

    // The keys live in one secret, read and changed one service at a time;
    // saving one keeps the others, and a restart reads them all.
    void theCloudKeysShareOneSecret()
    {
        const auto keys = SecretStore::Secret::CloudSpeechKeys;
        SettingsStore settings;
        settings.raw().clear();
        SecretStore *secrets = settings.secrets();
        const auto restore = qScopeGuard([secrets] { savedSecret(secrets, keys, {}); });

        QVERIFY(storedAfter(secrets, keys, [&] { secrets->saveCloudSpeechKey(QStringLiteral("groq"), QStringLiteral(" gsk_1 ")); }));
        // Asked for at once, the second keeps the first waiting its turn.
        secrets->saveCloudSpeechKey(QStringLiteral("deepgram"), QStringLiteral("dg-2"));
        QVERIFY(storedAfter(secrets, keys, [&] { secrets->saveCloudSpeechKey(QStringLiteral("xai"), QStringLiteral("xai-3")); }));

        SettingsStore reopened;
        QCOMPARE(parseCloudSpeechKeys(readSecret(reopened.secrets(), keys)),
                 (QMap<QString, QString>{{"deepgram", "dg-2"}, {"groq", "gsk_1"}, {"xai", "xai-3"}}));
        QCOMPARE(reopened.snapshot().speech.cloudKeys.keys(), (QStringList{"deepgram", "groq", "xai"}));

        // Clearing one keeps the rest; clearing the last clears the secret.
        QVERIFY(storedAfter(secrets, keys, [&] { secrets->saveCloudSpeechKey(QStringLiteral("deepgram"), {}); }));
        QCOMPARE(SettingsStore().snapshot().speech.cloudKeys.keys(), (QStringList{"groq", "xai"}));
        secrets->saveCloudSpeechKey(QStringLiteral("groq"), {});
        QVERIFY(storedAfter(secrets, keys, [&] { secrets->saveCloudSpeechKey(QStringLiteral("xai"), {}); }));
        QCOMPARE(readSecret(SettingsStore().secrets(), keys), QString());
        QVERIFY(!settings.raw().contains(SettingsKeys::CloudSpeechKeys));
    }

    // Without a keyring the keys stay in the settings file, which only the
    // owner can read, and every reader finds them there.
    void theCloudKeysFallBackToTheSettingsFile()
    {
        const auto keys = SecretStore::Secret::CloudSpeechKeys;
        SettingsStore settings;
        settings.raw().clear();
        SecretStore *secrets = settings.secrets();
        const auto restore = qScopeGuard([secrets] {
            savedSecret(secrets, keys, {});
        });
        QVERIFY(storedAfter(secrets, keys, [&] { secrets->saveCloudSpeechKey(QStringLiteral("groq"), QStringLiteral("gsk_1")); }));

        QCOMPARE(parseCloudSpeechKeys(settings.raw().value(SettingsKeys::CloudSpeechKeys).toString()),
                 (QMap<QString, QString>{{QStringLiteral("groq"), QStringLiteral("gsk_1")}}));
        QCOMPARE(SettingsStore().snapshot().speech.cloudKeys.value(QStringLiteral("groq")), QStringLiteral("gsk_1"));
    }

    // While the keyring hasn't answered for the keys, nothing is written
    // that would drop the others: a clear is refused, and a save waits for
    // the read, failing as it does.
    void aKeyIsNotSavedOverKeysNotYetRead()
    {
        SettingsStore settings;
        settings.raw().clear();
        settings.raw().setValue(SettingsKeys::SecretsInKeyring, QStringList{QStringLiteral("cloud-speech-keys")});
        const auto restore = qScopeGuard([&settings] {
            settings.raw().remove(SettingsKeys::SecretsInKeyring);
        });
        SettingsStore reader;
        SecretStore *secrets = reader.secrets();
        QVERIFY(!secrets->isSecretKnown(SecretStore::Secret::CloudSpeechKeys));
        QSignalSpy finished(secrets, &SecretStore::saveFinished);

        QCOMPARE(secrets->saveCloudSpeechKey(QStringLiteral("groq"), {}), std::nullopt);
        const std::optional<quint64> save = secrets->saveCloudSpeechKey(QStringLiteral("groq"), QStringLiteral("gsk_1"));

        QVERIFY(save);
        QTRY_COMPARE(finished.size(), 1);
        QCOMPARE(finished.first().at(1).toULongLong(), *save);
        QCOMPARE(finished.first().at(3).toBool(), false);
        QVERIFY(finished.first().at(4).toString().startsWith(QStringLiteral("Desktop keyring unavailable")));
        QVERIFY(!reader.raw().contains(SettingsKeys::CloudSpeechKeys));
        QVERIFY(reader.dictationSnapshot().unreadSecretKeys.contains(SettingsKeys::CloudSpeechKeys));
    }

    // Removing Speecher deletes the cloud keys with the other secrets: the
    // keyring's entry, and the settings file's copy with the settings.
    void removalDeletesTheCloudKeys()
    {
        const auto keys = SecretStore::Secret::CloudSpeechKeys;
        SettingsStore settings;
        settings.raw().clear();
        SecretStore *secrets = settings.secrets();
        const auto kept = keepSettingsHere(settings);
        QVERIFY(storedAfter(secrets, keys, [&] { secrets->saveCloudSpeechKey(QStringLiteral("groq"), QStringLiteral("gsk_1")); }));

        // Without a private keyring the keyring refuses the deletions.
        QCOMPARE(removedSecrets(secrets), privateKeyring());
        QVERIFY(settings.deleteAll(nullptr));

        QCOMPARE(readSecret(secrets, keys), QString());
        QCOMPARE(SettingsStore().snapshot().speech.cloudKeys, (QMap<QString, QString>()));
        QCOMPARE(secrets->saveCloudSpeechKey(QStringLiteral("groq"), QStringLiteral("late")).has_value(), true);
        QCOMPARE(SettingsStore().snapshot().speech.cloudKeys, (QMap<QString, QString>()));
    }

    void readinessWordsWhatAServiceLacks()
    {
        AppSettings settings;
        settings.speech.language = QStringLiteral("en");
        settings.speech.services.order = {QStringLiteral("groq"), QStringLiteral("azure-speech"), QStringLiteral("cohere")};
        const LiveFacts facts;
        const auto labels = [](ProviderRole, const QString &id) { return findCloudSpeechService(id)->label; };
        const auto report = [&](const QString &id) {
            return providerReports(settings, facts, {id}, {}, labels).first();
        };

        QCOMPARE(fallbackProblem(ProviderRole::Speech, QStringLiteral("groq"), settings, facts), FallbackProblem::NoKey);
        QCOMPARE(report(QStringLiteral("groq")).problem, QStringLiteral("Add your Groq API key."));
        QCOMPARE(report(QStringLiteral("groq")).usable, std::optional(false));
        QCOMPARE(report(QStringLiteral("groq")).configured, false);
        QCOMPARE(report(QStringLiteral("groq")).signsIn, false);

        settings.speech.cloudKeys = {{QStringLiteral("groq"), QStringLiteral("gsk")},
                                     {QStringLiteral("azure-speech"), QStringLiteral("az")},
                                     {QStringLiteral("cohere"), QStringLiteral("co")}};
        QCOMPARE(report(QStringLiteral("groq")).usable, std::optional(true));
        QCOMPARE(report(QStringLiteral("azure-speech")).problemKind, FallbackProblem::NoServer);
        QCOMPARE(report(QStringLiteral("azure-speech")).problem,
                 QStringLiteral("Enter your Azure Speech resource's address."));
        settings.speech.cloudAddresses.insert(QStringLiteral("azure-speech"), QStringLiteral("https://mine.cognitiveservices.azure.com"));
        QCOMPARE(report(QStringLiteral("azure-speech")).problemKind, FallbackProblem::None);

        // Cohere needs the language named.
        settings.speech.services.order = {QStringLiteral("cohere")};
        settings.speech.language = QStringLiteral("auto");
        QCOMPARE(report(QStringLiteral("cohere")).problemKind, FallbackProblem::SpokenLanguage);
        QCOMPARE(report(QStringLiteral("cohere")).problem,
                 QStringLiteral("Cohere can't detect the language. Choose the language you speak."));
        settings.speech.language = QStringLiteral("de");
        QCOMPARE(report(QStringLiteral("cohere")).problemKind, FallbackProblem::None);

        // AssemblyAI and xAI refuse a language outside their lists.
        settings.speech.cloudKeys.insert(QStringLiteral("assemblyai"), QStringLiteral("aai"));
        settings.speech.cloudKeys.insert(QStringLiteral("xai"), QStringLiteral("xai"));
        settings.speech.language = QStringLiteral("cy");
        for (const QString &id : {QStringLiteral("assemblyai"), QStringLiteral("xai")}) {
            settings.speech.services.order = {id};
            QCOMPARE(report(id).problemKind, FallbackProblem::SpokenLanguage);
        }
        QCOMPARE(report(QStringLiteral("xai")).problem, QStringLiteral("xAI can't listen for Welsh. Choose another Spoken Language."));
        settings.speech.language = QStringLiteral("de");
        QCOMPARE(report(QStringLiteral("xai")).problemKind, FallbackProblem::None);
        settings.speech.services.order = {QStringLiteral("cohere")};

        // Keys the keyring has not answered for leave it unknown.
        settings.speech.cloudKeys.clear();
        settings.unreadSecretKeys = {SettingsKeys::CloudSpeechKeys};
        QCOMPARE(report(QStringLiteral("cohere")).problemKind, FallbackProblem::None);
        QCOMPARE(report(QStringLiteral("cohere")).usable, std::nullopt);

        // A failed check of the key and address it holds stops it.
        settings.unreadSecretKeys.clear();
        settings.speech.cloudKeys = {{QStringLiteral("cohere"), QStringLiteral("co")}};
        LiveFacts checked;
        checked.cloudChecks.insert(QStringLiteral("cohere"), {QStringLiteral("Cohere refused the API key (HTTP 401)."), false, false, {}});
        QCOMPARE(fallbackProblem(ProviderRole::Speech, QStringLiteral("cohere"), settings, checked),
                 FallbackProblem::CheckFailed);
        QVERIFY(needsInternet(ProviderRole::Speech, QStringLiteral("cohere"), settings));
    }

    void addedServicesAreTheOnesWithAKeyOrInTheOrder()
    {
        SpeechSettings speech;
        speech.services.order = {QStringLiteral("claude"), QStringLiteral("deepgram")};
        speech.cloudKeys = {{QStringLiteral("groq"), QStringLiteral("gsk")}};
        QCOMPARE(withoutUnaddedCloudServices({QStringLiteral("claude"), QStringLiteral("groq"), QStringLiteral("mistral"),
                                              QStringLiteral("deepgram"), QStringLiteral("endpoint")},
                                             speech),
                 (QStringList{"claude", "groq", "deepgram", "endpoint"}));
    }

    // Deepgram sends keyterm with every model, and only Nova-3 and Flux take
    // it.
    void deepgramOffersOnlyModelsThatTakeKeyterm()
    {
        for (const CloudModel &model : findCloudSpeechService(QStringLiteral("deepgram"))->models) {
            QVERIFY2(model.id.startsWith(QStringLiteral("nova-3")) || model.id.startsWith(QStringLiteral("flux")),
                     qPrintable(model.id));
        }
    }

    void aServiceGetsTheVocabularyWithinItsLimits()
    {
        const CloudSpeechService &elevenLabs = *findCloudSpeechService(QStringLiteral("elevenlabs"));
        QStringList many;
        for (int i = 0; i < 150; ++i) many.append(QStringLiteral("term%1").arg(i));
        QCOMPARE(cloudVocabularyTerms(elevenLabs, many).size(), 100);
        QCOMPARE(cloudVocabularyTerms(elevenLabs, {QStringLiteral("one two three four five six"), QStringLiteral("{x}"),
                                                   QString(51, u'a'), QStringLiteral("fine")}),
                 QStringList{QStringLiteral("fine")});
        QCOMPARE(cloudVocabularyTerms(*findCloudSpeechService(QStringLiteral("cohere")), {QStringLiteral("x")}), QStringList());
        QVERIFY(!VocabularyLimit::takesKeyterms(QStringLiteral("cohere")));
        QVERIFY(VocabularyLimit::takesKeyterms(QStringLiteral("deepgram")));
        QCOMPARE(VocabularyLimit::speechKeyterms({QStringLiteral("a <b>"), QStringLiteral("c")}, QStringLiteral("openai-api")),
                 QStringList{QStringLiteral("c")});
    }

    void ratingsAndLanguagesComeFromTheTable()
    {
        AppSettings settings;
        settings.speech.services.order = {QStringLiteral("elevenlabs")};
        const std::optional<ProviderRating> rating =
            providerRating(ProviderRole::Speech, QStringLiteral("elevenlabs"), {}, settings);
        QVERIFY(rating.has_value());
        QCOMPARE(rating->bars, (QList<Rating>{{RatingMeasure::Accuracy, accuracyRating(1.95)}}));
        QVERIFY(!providerRating(ProviderRole::Speech, QStringLiteral("groq"), {}, settings));

        QVERIFY(spokenLanguages(settings.speech).isEmpty());
        settings.speech.services.order = {QStringLiteral("cohere")};
        QVERIFY(!spokenLanguages(settings.speech).contains(QLatin1String(kAutomaticSpokenLanguage)));
        QVERIFY(spokenLanguages(settings.speech).contains(QStringLiteral("ja")));
        settings.speech.services.order = {QStringLiteral("azure-speech")};
        QVERIFY(spokenLanguages(settings.speech).contains(QLatin1String(kAutomaticSpokenLanguage)));
        QVERIFY(isKnownSpokenLanguage(QStringLiteral("yue")));
    }

    // Test connection: only a 2xx is connected; a refused key and any other
    // answer are not.
    void theCheckIsConnectedOnlyOnASuccess_data()
    {
        QTest::addColumn<QByteArray>("status");
        QTest::addColumn<bool>("ok");
        QTest::addColumn<QString>("message");
        QTest::newRow("2xx") << QByteArray("200 OK") << true << QStringLiteral("Connected. Models available: 2.");
        QTest::newRow("401") << QByteArray("401 Unauthorized") << false
                             << QStringLiteral("Groq refused the API key (HTTP 401).");
        QTest::newRow("404") << QByteArray("404 Not Found") << false
                             << QStringLiteral("Groq answered HTTP 404: Unknown request URL");
    }

    void theCheckIsConnectedOnlyOnASuccess()
    {
        QFETCH(QByteArray, status);
        QFETCH(bool, ok);
        QFETCH(QString, message);
        FakeServer server;
        server.route("GET /openai/v1/models",
                     httpResponse(status, "application/json",
                                  status.startsWith("200")
                                      ? "{\"data\":[{\"id\":\"whisper-large-v3\"},{\"id\":\"llama-4\"},"
                                        "{\"id\":\"whisper-large-v3-turbo\"}]}"
                                      : "{\"error\":{\"message\":\"Unknown request URL\"}}"));
        const EndpointCheck check = checkCloudSpeechService(*findCloudSpeechService(QStringLiteral("groq")),
                                                            server.origin(), QStringLiteral("gsk_1"));
        QCOMPARE(check.ok, ok);
        QCOMPARE(check.message, message);
        QCOMPARE(check.models, (ok ? QStringList{"whisper-large-v3", "whisper-large-v3-turbo"} : QStringList()));
        QVERIFY(headersOf(server.requests.first()).contains("authorization: bearer gsk_1\r\n"));
    }

    // A listed model is offered only where the row's request reaches it:
    // OpenAI's older models read other fields, and a realtime model takes no
    // file.
    void aListedModelIsOfferedOnlyWhereTheRequestFitsIt_data()
    {
        QTest::addColumn<QString>("id");
        QTest::addColumn<QByteArray>("route");
        QTest::addColumn<QByteArray>("listing");
        QTest::addColumn<QStringList>("offered");
        QTest::newRow("openai-api")
            << QStringLiteral("openai-api") << QByteArray("GET /v1/models")
            << json("{\"data\":[{\"id\":\"whisper-1\"},{\"id\":\"gpt-4o-transcribe\"},{\"id\":\"gpt-4o-mini-transcribe\"},"
                    "{\"id\":\"gpt-4o-transcribe-diarize\"},{\"id\":\"gpt-live-transcribe\"},{\"id\":\"gpt-transcribe\"}]}")
            << QStringList{"gpt-transcribe"};
        QTest::newRow("mistral")
            << QStringLiteral("mistral") << QByteArray("GET /v1/models")
            << json("{\"data\":[{\"id\":\"voxtral-mini-transcribe-3\"},{\"id\":\"voxtral-mini-transcribe-realtime-3\"},"
                    "{\"id\":\"voxtral-small-transcribe-3\"}]}")
            << QStringList{"voxtral-mini-transcribe-3", "voxtral-small-transcribe-3"};
        QTest::newRow("gemini") << QStringLiteral("gemini") << QByteArray("GET /v1beta/models")
                                << json("{\"models\":[{\"name\":\"models/gemini-3.5-transcribe\"},"
                                        "{\"name\":\"models/gemini-3.5-transcribe-live\"}]}")
                                << QStringList{"gemini-3.5-transcribe"};
    }

    void aListedModelIsOfferedOnlyWhereTheRequestFitsIt()
    {
        QFETCH(QString, id);
        QFETCH(QByteArray, route);
        QFETCH(QByteArray, listing);
        QFETCH(QStringList, offered);
        FakeServer server;
        server.route(route, httpResponse("200 OK", "application/json", listing));
        const EndpointCheck check = checkCloudSpeechService(*findCloudSpeechService(id), server.origin(), QStringLiteral("k"));
        QVERIFY(check.ok);
        QCOMPARE(check.models, offered);
    }

    // A service whose listing needs no key is checked elsewhere, and one
    // with no GET at all is sent a short silence.
    void theCheckProvesTheKeyWhereTheServiceAllows()
    {
        FakeServer openRouter;
        openRouter.route("GET /api/v1/key", httpResponse("200 OK", "application/json", "{\"data\":{\"label\":\"k\"}}"));
        openRouter.route("GET /api/v1/models?output_modalities=transcription",
                         httpResponse("200 OK", "application/json", "{\"data\":[{\"id\":\"openai/whisper-1\"}]}"));
        const EndpointCheck listed = checkCloudSpeechService(*findCloudSpeechService(QStringLiteral("openrouter")),
                                                             openRouter.origin(), QStringLiteral("sk-or-1"));
        QVERIFY(listed.ok);
        QCOMPARE(listed.models, QStringList{"openai/whisper-1"});

        FakeServer gemini;
        gemini.route("GET /v1beta/models",
                     httpResponse("200 OK", "application/json",
                                  "{\"models\":[{\"name\":\"models/gemini-3.5-transcribe\"},{\"name\":\"models/gemini-4\"}]}"));
        QCOMPARE(checkCloudSpeechService(*findCloudSpeechService(QStringLiteral("gemini")), gemini.origin(),
                                         QStringLiteral("AIza"))
                     .models,
                 QStringList{"gemini-3.5-transcribe"});

        FakeServer assemblyAi;
        assemblyAi.route("POST /v1/transcribe", httpResponse("200 OK", "application/json", "{\"text\":\"\"}"));
        const EndpointCheck silent = checkCloudSpeechService(*findCloudSpeechService(QStringLiteral("assemblyai")),
                                                             assemblyAi.origin(), QStringLiteral("aai"));
        QVERIFY(silent.ok);
        QCOMPARE(silent.message, QStringLiteral("Connected."));
        QVERIFY(headersOf(assemblyAi.requests.first()).contains("authorization: aai\r\n"));

        const EndpointCheck noKey = checkCloudSpeechService(*findCloudSpeechService(QStringLiteral("xai")),
                                                            QStringLiteral("https://api.x.ai"), {});
        QVERIFY(!noKey.ok);
        QCOMPARE(noKey.message, QStringLiteral("Add your xAI API key."));
    }

    // The check's verdict and list hold for the key and address it checked.
    void aCheckHoldsForWhatItChecked()
    {
        FakeServer server;
        server.route("GET /v1/models", httpResponse("200 OK", "application/json",
                                                    "{\"data\":[{\"id\":\"voxtral-small-transcribe-3\"},{\"id\":\"mistral-large\"}]}"));
        ApplicationController controller(true);
        LocalSetup &local = *controller.localSetup();
        AppSettings settings = controller.settings()->dictationSnapshot();
        settings.speech.cloudKeys = {{QStringLiteral("mistral"), QStringLiteral("m-1")}};
        settings.speech.cloudAddresses = {{QStringLiteral("mistral"), server.origin()}};

        local.checkCloudService(QStringLiteral("mistral"), settings.speech);
        QVERIFY(local.liveFacts(settings).cloudChecks.value(QStringLiteral("mistral")).checking);
        QTRY_VERIFY_WITH_TIMEOUT(!local.liveFacts(settings).cloudChecks.value(QStringLiteral("mistral")).checking, 5000);

        const CloudCheckFacts check = local.liveFacts(settings).cloudChecks.value(QStringLiteral("mistral"));
        QVERIFY(check.ok);
        QCOMPARE(check.models, QStringList{"voxtral-small-transcribe-3"});
        settings.speech.cloudKeys.insert(QStringLiteral("mistral"), QStringLiteral("m-2"));
        QVERIFY(!local.liveFacts(settings).cloudChecks.contains(QStringLiteral("mistral")));
    }

    // A cloud id survives a save and reload wherever a service is named, and
    // leads a run that names it; an unknown one is still dropped.
    void aCloudIdSurvivesASaveAndReload()
    {
        SettingsStore settings;
        settings.raw().clear();
        QVERIFY(settings.edit([](AppSettings &draft) {
            draft.speech.services.order = {QStringLiteral("groq"), QStringLiteral("nosuch"), QStringLiteral("claude")};
            draft.speech.services.choice(QStringLiteral("groq")).model = QStringLiteral("whisper-large-v3");
            draft.speech.services.choice(QStringLiteral("nosuch")).model = QStringLiteral("x");
            draft.refinement.writingProfiles.first().speechFirst = ServiceChoice{QStringLiteral("deepgram"), QStringLiteral("nova-2")};
            draft.recording.first = ServiceChoice{QStringLiteral("speechmatics"), {}};
            draft.speech.cloudAddresses = {{QStringLiteral("azure-openai"), QStringLiteral("https://mine.openai.azure.com/openai/v1/")},
                                           {QStringLiteral("groq"), QStringLiteral("not a url")}};
            return true;
        }));

        const AppSettings loaded = SettingsStore().snapshot();
        QCOMPARE(loaded.speech.services.order, (QStringList{"groq", "claude"}));
        QCOMPARE(loaded.speech.services.choice(QStringLiteral("groq")).model, QStringLiteral("whisper-large-v3"));
        QVERIFY(!loaded.speech.services.choices.contains(QStringLiteral("nosuch")));
        QCOMPARE(loaded.refinement.writingProfiles.first().speechFirst,
                 std::optional(ServiceChoice{QStringLiteral("deepgram"), QStringLiteral("nova-2")}));
        QCOMPARE(loaded.recording.first, std::optional(ServiceChoice{QStringLiteral("speechmatics"), {}}));
        QCOMPARE(loaded.speech.cloudAddresses,
                 (QMap<QString, QString>{{QStringLiteral("azure-openai"), QStringLiteral("https://mine.openai.azure.com")}}));

        RunOverrides run;
        run.speech = ServiceChoice{QStringLiteral("openai-api"), {}};
        QCOMPARE(planDictation(loaded, Target{}, run).settings.speech.services.main(), QStringLiteral("openai-api"));
    }

    // An address typed without a scheme is https; plain http only reaches a
    // server on this computer or its network, so a key never travels
    // unencrypted to the internet.
    void anAddressIsHttpsUnlessTheServerIsLocal_data()
    {
        QTest::addColumn<QString>("typed");
        QTest::addColumn<QString>("origin");
        QTest::newRow("bare Azure host") << QStringLiteral("my-res.openai.azure.com/openai/v1/")
                                         << QStringLiteral("https://my-res.openai.azure.com");
        QTest::newRow("https") << QStringLiteral("https://api.eu.residency.elevenlabs.io")
                               << QStringLiteral("https://api.eu.residency.elevenlabs.io");
        QTest::newRow("http to a public host") << QStringLiteral("http://api.eu.residency.elevenlabs.io") << QString();
        QTest::newRow("http to this computer") << QStringLiteral("http://127.0.0.1:8080/v1")
                                               << QStringLiteral("http://127.0.0.1:8080");
        QTest::newRow("http to the network") << QStringLiteral("http://192.168.1.20:9000")
                                             << QStringLiteral("http://192.168.1.20:9000");
        QTest::newRow("another scheme") << QStringLiteral("ftp://files.example.com") << QString();
    }

    void anAddressIsHttpsUnlessTheServerIsLocal()
    {
        QFETCH(QString, typed);
        QFETCH(QString, origin);
        QCOMPARE(cloudAddressOrigin(typed), origin);
        QCOMPARE(cloudAddressRefusal(typed).isEmpty(), !origin.isEmpty());
    }

    // "Your server" keeps its own name and rules beside the cloud services.
    void yourServerIsNotACloudService()
    {
        QCOMPARE(parseProviderId(QStringLiteral("endpoint")), std::optional(ProviderId::Endpoint));
        QVERIFY(servicePicksModel(ProviderRole::Speech, QStringLiteral("endpoint")));
        QVERIFY(servicePicksModel(ProviderRole::Speech, QStringLiteral("groq")));
        QVERIFY(!servicePicksModel(ProviderRole::Speech, QStringLiteral("assemblyai")));
        QCOMPARE(providerKey(ProviderId::Cloud), QString());
    }
};

SPEECHER_TEST_SUITE(cloud_speech, CloudSpeechTests)

#include "test_cloud_speech.moc"
