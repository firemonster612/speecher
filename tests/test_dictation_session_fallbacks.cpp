#include "common/test_prelude.h"
#include "common/test_doubles.h"
#include "common/apps_fixtures.h"
#include "common/audio_input_waits.h"
#include "common/test_http.h"
#include "core/ProviderAttemptIssueText.h"
#include "core/ProviderReadiness.h"
#include "core/settings/SettingsKeys.h"
#include "dictation/SessionRecording.h"
#include "providers/CloudSpeechRequest.h"

#include <QScopeGuard>
#include <QSemaphore>

#include <map>

using namespace speecher::test;

namespace {

using Stage = ProviderAttemptIssue::Stage;

QString testLabel(ProviderRole role, const QString &id)
{
    static const QHash<QString, QString> speech{{QStringLiteral("claude"), QStringLiteral("Claude Voice")},
                                                {QStringLiteral("codex"), QStringLiteral("ChatGPT Codex")},
                                                {QStringLiteral("local"), QStringLiteral("Local Model")},
                                                {QStringLiteral("endpoint"), QStringLiteral("Custom Endpoint")}};
    static const QHash<QString, QString> refinement{{QStringLiteral("openai"), QStringLiteral("OpenAI")},
                                                    {QStringLiteral("local"), QStringLiteral("Local Runner")},
                                                    {QStringLiteral("endpoint"), QStringLiteral("Custom Endpoint")}};
    return (role == ProviderRole::Speech ? speech : refinement).value(id, id);
}

ProviderAttemptIssue speechIssue(const QString &id, Stage stage, ProviderFailureKind kind, bool offline = false)
{
    return {ProviderRole::Speech, id, stage, kind, QStringLiteral("reason"), offline};
}

ProviderAttemptIssue refinementIssue(const QString &id, ProviderFailureKind kind, bool offline = false)
{
    return {ProviderRole::Refinement, id, Stage::Prepare, kind, QStringLiteral("reason"), offline};
}

const ProviderFailureKind Network = ProviderFailureKind::Network;
const QString kOpenAiSpeech = QStringLiteral("openai-api");

void answerAstra(FakeServer &server)
{
    server.route("POST /v1/responses", httpResponse("200 OK", "text/event-stream",
        "event: response.output_text.delta\ndata: {\"delta\":\"Astra words\"}\n\n"
        "event: response.completed\ndata: {}\n\n"));
}

// A session over fakes registered under the real ids and labels, with a
// chain per role. Every fake exists before the session starts, so a test can
// script it. keyringSecrets are the keys the settings say the keyring holds,
// marked before anything reads them.
struct ChainRig {
    explicit ChainRig(const QStringList &speechChain, const QStringList &refinementChain = {QStringLiteral("none")},
                      const QStringList &keyringSecrets = {}, const QString &astraOrigin = {})
    {
        settings.raw().clear();
        if (!keyringSecrets.isEmpty()) {
            settings.raw().setValue(SettingsKeys::SecretsInKeyring, keyringSecrets);
        }
        if (!astraOrigin.isEmpty()) {
            settings.raw().setValue(SettingsKeys::CloudSpeechKeys,
                                    storedCloudSpeechKeys({{kOpenAiSpeech, QStringLiteral("test-key")}}));
        }
        settings.edit([&](AppSettings &draft) {
            draft.speech.language = QStringLiteral("en");
            draft.speech.services.order = speechChain;
            draft.refinement.enabled = refinementChain.value(0) != kNoRefinementProvider;
            if (draft.refinement.enabled) {
                draft.refinement.services.order = refinementChain;
            }
            if (!astraOrigin.isEmpty()) {
                draft.speech.cloudAddresses.insert(kOpenAiSpeech, astraOrigin);
                draft.speech.services.choice(kOpenAiSpeech).model = QStringLiteral("gpt-6.3-astra");
            }
            return true;
        });
        for (const QString &id : speechChain) {
            if (!astraOrigin.isEmpty() && id == kOpenAiSpeech) {
                registry.registerSpeechProvider({id, QStringLiteral("OpenAI API")}, [](QObject *parent) {
                    return new CloudSpeechTranscriber(*findCloudSpeechService(kOpenAiSpeech), parent);
                });
                continue;
            }
            registerFakeSpeechProvider(registry, &speech[id], id, testLabel(ProviderRole::Speech, id));
            registry.speechProvider(id);
        }
        for (const QString &id : refinementChain) {
            if (id != QStringLiteral("none")) {
                registerFakeRefiner(registry, &refiners[id], id, testLabel(ProviderRole::Refinement, id));
                registry.refinementProvider(id);
            }
        }
        audio.onStart = [this] { ++microphoneStarts; };
        session = std::make_unique<DictationSession>(&settings, &audio, &media, &target, &delivery, &registry);
        session->setScreenshotContextProvider(&screenshots);
    }

    void listen()
    {
        session->startListening();
        QTRY_COMPARE(session->state(), DictationState::Listening);
    }

    SettingsStore settings;
    FakeAudioInput audio;
    FakeMediaController media;
    FakeTargetProvider target;
    FakeScreenshotContextProvider screenshots;
    FakeDelivery delivery;
    ProviderRegistry registry;
    std::map<QString, FakeSpeechTranscriber *> speech;
    std::map<QString, FakeRefiner *> refiners;
    int microphoneStarts = 0;
    std::unique_ptr<DictationSession> session;
};

} // namespace

Q_DECLARE_METATYPE(speecher::ProviderHistory)

class DictationSessionFallbacksTests : public QObject {
    Q_OBJECT

private slots:
    // The spec's outcome lines, with "Pasted" standing in for the receipt.
    void outcomeNamesTheFallbackThatDidTheWork_data()
    {
        QTest::addColumn<ProviderHistory>("history");
        QTest::addColumn<bool>("usedRawTranscript");
        QTest::addColumn<QString>("speechWarning");
        QTest::addColumn<QString>("message");
        QTest::addColumn<int>("outcome");
        QTest::addColumn<QString>("fixPage");

        const QString dropped = QStringLiteral("Part of the dictation may be missing. The connection dropped.");
        const int fallback = int(PopupOutcome::Fallback);
        QTest::newRow("no fallback")
            << ProviderHistory{{QStringLiteral("codex")}, {QStringLiteral("openai")}, {}} << false << dropped
            << QStringLiteral("Pasted • ") + dropped << int(PopupOutcome::Inserted) << QString();
        QTest::newRow("speech at start")
            << ProviderHistory{{QStringLiteral("endpoint")}, {},
                               {speechIssue(QStringLiteral("codex"), Stage::Prepare, ProviderFailureKind::Network)}}
            << false << QString()
            << QStringLiteral("Pasted • Transcribed with Custom Endpoint. ChatGPT Codex couldn't be reached.")
            << fallback << QString();
        QTest::newRow("offline, both roles")
            << ProviderHistory{{QStringLiteral("endpoint")}, {QStringLiteral("openai"), QStringLiteral("local")},
                               {speechIssue(QStringLiteral("codex"), Stage::Prepare, ProviderFailureKind::Network, true),
                                refinementIssue(QStringLiteral("openai"), ProviderFailureKind::Timeout, true)}}
            << false << QString()
            << QStringLiteral("Pasted • No internet, so Custom Endpoint and Local Runner did this one.") << fallback
            << QString();
        // A timeout the system's reachability does not explain is not offline.
        QTest::newRow("timeout while online")
            << ProviderHistory{{QStringLiteral("endpoint")}, {QStringLiteral("openai"), QStringLiteral("local")},
                               {speechIssue(QStringLiteral("codex"), Stage::Prepare, ProviderFailureKind::Network, true),
                                refinementIssue(QStringLiteral("openai"), ProviderFailureKind::Timeout)}}
            << false << QString()
            << QStringLiteral("Pasted • Transcribed with Custom Endpoint. ChatGPT Codex couldn't be reached. "
                              "Cleaned up with Local Runner. OpenAI didn't answer.")
            << fallback << QString();
        QTest::newRow("switched mid-dictation")
            << ProviderHistory{{QStringLiteral("codex"), QStringLiteral("local")}, {},
                               {speechIssue(QStringLiteral("codex"), Stage::Interrupted, ProviderFailureKind::Network)}}
            << false << QString()
            << QStringLiteral("Pasted • ChatGPT Codex dropped, so Local Model finished.")
            << fallback << QString();
        QTest::newRow("sign-in rejected")
            << ProviderHistory{{QStringLiteral("local")}, {},
                               {speechIssue(QStringLiteral("codex"), Stage::Prepare,
                                            ProviderFailureKind::Authentication)}}
            << false << QString() << QStringLiteral("Pasted • Used Local Model. Your ChatGPT sign-in has expired.")
            << fallback << QStringLiteral("models");
        QTest::newRow("refinement fallback")
            << ProviderHistory{{QStringLiteral("codex")}, {QStringLiteral("openai"), QStringLiteral("local")},
                               {refinementIssue(QStringLiteral("openai"), ProviderFailureKind::Network)}}
            << false << QString()
            << QStringLiteral("Pasted • Cleaned up with Local Runner. OpenAI couldn't be reached.") << fallback
            << QString();
        QTest::newRow("refinement chain exhausted")
            << ProviderHistory{{QStringLiteral("codex")}, {QStringLiteral("openai"), QStringLiteral("local")},
                               {refinementIssue(QStringLiteral("openai"), ProviderFailureKind::Network),
                                refinementIssue(QStringLiteral("local"), ProviderFailureKind::Network)}}
            << true << QString()
            << QStringLiteral("Used raw transcript • Pasted • OpenAI and Local Runner couldn't be reached.")
            << fallback << QString();
        QTest::newRow("raw transcript without a chain")
            << ProviderHistory{{QStringLiteral("codex")}, {QStringLiteral("openai")}, {}} << true << QString()
            << QStringLiteral("Used raw transcript • Pasted") << fallback << QString();
    }

    void outcomeNamesTheFallbackThatDidTheWork()
    {
        QFETCH(ProviderHistory, history);
        QFETCH(bool, usedRawTranscript);
        QFETCH(QString, speechWarning);
        const DictationOutcome outcome = dictationOutcome(QStringLiteral("Pasted"), false, history,
                                                          usedRawTranscript, speechWarning, testLabel);
        QTEST(outcome.message, "message");
        QTEST(int(outcome.outcome), "outcome");
        QTEST(outcome.fix.pageId, "fixPage");
    }

    // The target's Writing Profile picks its own services: they start ahead
    // of the pages' orders, with the models it picked, while a dictation
    // into any other app keeps the pages' orders.
    void aWritingProfilesOwnServicesLeadTheChains()
    {
        ChainRig rig({QStringLiteral("claude")}, {QStringLiteral("openai")});
        registerFakeSpeechProvider(rig.registry, &rig.speech[QStringLiteral("local")], QStringLiteral("local"),
                                   QStringLiteral("Local Model"));
        rig.registry.speechProvider(QStringLiteral("local"));
        registerFakeRefiner(rig.registry, &rig.refiners[QStringLiteral("anthropic")], QStringLiteral("anthropic"),
                            QStringLiteral("Anthropic"));
        rig.registry.refinementProvider(QStringLiteral("anthropic"));
        AppSettings draft = rig.settings.snapshot();
        draft.apps.apps = {textApp(QStringLiteral("kate"), std::nullopt, WritingProfile::Email)};
        WritingProfileSettings &email = draft.refinement.writingProfiles[1];
        email.speechFirst = ServiceChoice{QStringLiteral("local"), QStringLiteral("moonshine-small")};
        email.refinementFirst = ServiceChoice{QStringLiteral("anthropic"), QStringLiteral("claude-sonnet-5-5")};
        rig.settings.applySnapshot(draft);

        rig.target.target.applicationId = QStringLiteral("org.kde.kate");
        rig.listen();
        QCOMPARE(rig.speech[QStringLiteral("claude")]->startCalls, 0);
        QCOMPARE(rig.speech[QStringLiteral("local")]->startCalls, 1);
        QCOMPARE(rig.speech[QStringLiteral("local")]->lastLocalModel, QStringLiteral("moonshine-small"));
        rig.speech[QStringLiteral("local")]->emitFinalText(QStringLiteral("spoken words"));
        rig.session->stopListening();
        FakeRefiner *anthropic = rig.refiners[QStringLiteral("anthropic")];
        QTRY_COMPARE(anthropic->refineCalls, 1);
        QCOMPARE(anthropic->lastAnthropicModel, QStringLiteral("claude-sonnet-5-5"));
        anthropic->emitCompletedText(QStringLiteral("Spoken words."));
        QTRY_COMPARE(rig.session->state(), DictationState::Idle);

        rig.target.target.applicationId = QStringLiteral("org.kde.dolphin");
        rig.listen();
        QCOMPARE(rig.speech[QStringLiteral("claude")]->startCalls, 1);
        QCOMPARE(rig.speech[QStringLiteral("local")]->startCalls, 1);
    }

    // A profile's Local Model that can't hear the Spoken Language is passed
    // over before it is asked, and the Dictation page's service runs.
    void aProfilesServiceThatCantHearTheLanguageIsPassedOver()
    {
        ChainRig rig({QStringLiteral("claude")});
        registerFakeSpeechProvider(rig.registry, &rig.speech[QStringLiteral("local")], QStringLiteral("local"),
                                   QStringLiteral("Local Model"));
        rig.registry.speechProvider(QStringLiteral("local"));
        rig.settings.edit([](AppSettings &draft) { draft.speech.language = QStringLiteral("ja"); return true; });
        AppSettings draft = rig.settings.snapshot();
        setOtherAppsProfile(draft.apps, WritingProfile::Personal);
        draft.refinement.writingProfiles[2].speechFirst = ServiceChoice{QStringLiteral("local"), QStringLiteral("parakeet")};
        rig.settings.applySnapshot(draft);

        rig.listen();
        QCOMPARE(rig.speech[QStringLiteral("local")]->prepareCalls, 0);
        QCOMPARE(rig.speech[QStringLiteral("local")]->startCalls, 0);
        QCOMPARE(rig.speech[QStringLiteral("claude")]->startCalls, 1);
        QCOMPARE(rig.speech[QStringLiteral("claude")]->lastLanguage, QStringLiteral("ja"));
    }

    // A profile's service this build lacks is passed over for the Dictation
    // page's, rather than stopping the dictation.
    void aProfilesServiceThisBuildLacksIsPassedOver()
    {
        ChainRig rig({QStringLiteral("claude")});
        AppSettings draft = rig.settings.snapshot();
        setOtherAppsProfile(draft.apps, WritingProfile::Personal);
        draft.refinement.writingProfiles[2].speechFirst = ServiceChoice{QStringLiteral("codex")};
        rig.settings.applySnapshot(draft);

        rig.listen();
        QCOMPARE(rig.speech[QStringLiteral("claude")]->startCalls, 1);
    }

    // At start each provider is tried in turn, off the GUI thread when it
    // has a job for it, while the microphone, opened once, waits for none.
    void speechStartsOnTheFirstProviderThatPrepares()
    {
        ChainRig rig({QStringLiteral("codex"), QStringLiteral("claude"), QStringLiteral("endpoint")});
        rig.speech[QStringLiteral("codex")]->prepareFailure = ProviderFailure{Network, QStringLiteral("offline")};
        rig.speech[QStringLiteral("claude")]->backgroundPrepare = true;
        rig.speech[QStringLiteral("claude")]->prepareFailure =
            ProviderFailure{ProviderFailureKind::Authentication, QStringLiteral("expired")};
        QSignalSpy signIns(rig.session.get(), &DictationSession::providerSignInObserved);
        rig.listen();
        QTRY_COMPARE(rig.speech[QStringLiteral("endpoint")]->startCalls, 1);
        QCOMPARE(rig.speech[QStringLiteral("codex")]->startCalls, 0);
        QCOMPARE(rig.speech[QStringLiteral("claude")]->startCalls, 0);
        QCOMPARE(rig.microphoneStarts, 1);
        // Turned down: noted for the settings status; a network failure says
        // nothing about the sign-in.
        QCOMPARE(signIns.size(), 1);
        QCOMPARE(signIns.first(), (QVariantList{QStringLiteral("claude"), false}));
    }

    void codexReadinessBelongsToTheAccountThatPrepared()
    {
        QSemaphore preparing;
        ChainRig rig({QStringLiteral("codex")});
        auto unblock = qScopeGuard([&] { preparing.release(); });
        auto *codex = rig.speech[QStringLiteral("codex")];
        codex->backgroundPrepare = true;
        codex->duringBackgroundPrepare = [&] { preparing.acquire(); };
        QSignalSpy signIns(rig.session.get(), &DictationSession::providerSignInObserved);
        rig.session->startListening();
        QTRY_COMPARE(codex->backgroundPrepareCalls(), 1);
        QVERIFY(rig.settings.edit([](AppSettings &draft) {
            draft.accounts.chatGptSignIn = ChatGptSignIn::Cliproxy;
            return true;
        }));
        preparing.release();
        unblock.dismiss();
        QTRY_COMPARE(rig.session->state(), DictationState::Listening);
        QVERIFY(signIns.isEmpty());
    }

    // A preparation that fails without saying the sign-in was turned down,
    // such as a keyring that can't be read, says nothing about the sign-in.
    void anUnavailableProviderIsNotTakenForSignedOut()
    {
        ChainRig rig({QStringLiteral("codex"), QStringLiteral("local")});
        rig.speech[QStringLiteral("codex")]->prepareFailure =
            ProviderFailure{ProviderFailureKind::Unavailable, QStringLiteral("Desktop keyring unavailable")};
        QSignalSpy signIns(rig.session.get(), &DictationSession::providerSignInObserved);
        QSignalSpy outcome(rig.session.get(), &DictationSession::popupMessageRequested);
        rig.listen();
        rig.speech[QStringLiteral("local")]->emitFinalText(QStringLiteral("spoken words"));
        rig.session->stopListening();
        QTRY_COMPARE(outcome.size(), 1);
        QCOMPARE(signIns.size(), 0);
        QCOMPARE(outcome.first().at(0).toString(),
                 QStringLiteral("Sent to the app • Transcribed with Local Model. ChatGPT Codex couldn't start."));
    }

    void withNoSpeechProviderTheDictationIsRecordedAndTheErrorNamesEach()
    {
        ChainRig rig({QStringLiteral("codex"), QStringLiteral("endpoint"), QStringLiteral("local")});
        rig.speech[QStringLiteral("codex")]->prepareFailure = ProviderFailure{Network, QStringLiteral("refused")};
        rig.speech[QStringLiteral("endpoint")]->prepareFailure =
            ProviderFailure{ProviderFailureKind::Timeout, QStringLiteral("slow")};
        rig.speech[QStringLiteral("local")]->prepareFailure =
            ProviderFailure{ProviderFailureKind::Unavailable, QStringLiteral("no model")};
        QSignalSpy errors(rig.session.get(), &DictationSession::popupErrorRequested);
        QSignalSpy notices(rig.session.get(), &DictationSession::popupNoticeRequested);
        rig.listen();
        // The person can talk all the same, and is told.
        QTRY_COMPARE(notices.size(), 1);
        QCOMPARE(notices.first().first().toString(), onlyRecordingNotice());
        QCOMPARE(rig.session->state(), DictationState::Listening);
        rig.session->stopListening();
        QTRY_COMPARE(rig.session->state(), DictationState::Error);
        QCOMPARE(errors.last().at(0).toString(),
                 QStringLiteral("No speech service is available. ChatGPT Codex couldn't be reached, Custom Endpoint "
                                "didn't answer and Local Model has no model downloaded."));
        QCOMPARE(errors.last().at(1).value<PopupErrorAction>().pageId, QStringLiteral("models"));
    }

    // A key the keyring can't give fails its own provider, read on the
    // worker; the next provider still starts.
    void aSpeechKeyThatCantBeReadFailsOnlyItsProvider()
    {
        ChainRig rig({QStringLiteral("endpoint"), QStringLiteral("local")}, {QStringLiteral("none")},
                     {QStringLiteral("speech-endpoint-key")});
        SecretStore::setKeyringBackend([](const QObject *context, SecretStore::KeyringRequest, const QString &,
                                          const QString &, SecretStore::KeyringDone done) {
            QTimer::singleShot(0, const_cast<QObject *>(context),
                               [done = std::move(done)] { done({false, {}, QStringLiteral("Timed out")}); });
        });
        const auto restore = qScopeGuard([] { SecretStore::setKeyringBackend({}); });
        rig.session->startListening();
        QTRY_COMPARE_WITH_TIMEOUT(rig.speech[QStringLiteral("local")]->startCalls, 1, 3000);
        QCOMPARE(rig.speech[QStringLiteral("endpoint")]->prepareCalls, 0);
        QVERIFY2(rig.settings.secrets()->lastError().isEmpty(), qPrintable(rig.settings.secrets()->lastError()));
    }

    // The refiner's sign-in renews alongside the speech provider's once per
    // session, not again for each speech provider tried.
    void theRefinerRenewsOncePerSession()
    {
        ChainRig rig({QStringLiteral("codex"), QStringLiteral("local")}, {QStringLiteral("openai")});
        FakeSpeechTranscriber *codex = rig.speech[QStringLiteral("codex")];
        FakeRefiner *openai = rig.refiners[QStringLiteral("openai")];
        openai->refreshRequired = true;
        codex->onStartAttempt = [codex] {
            codex->emitFailure(QStringLiteral("refused"), false, SpeechPhase::Connect, Network);
        };
        rig.listen();
        QTRY_COMPARE(rig.speech[QStringLiteral("local")]->startCalls, 1);
        QCOMPARE(openai->refreshRuns(), 1);
    }

    // A fallback that can't listen for the Spoken Language, by its Local
    // Model's catalog entry, is passed over; one with no model is tried and
    // fails as unavailable.
    void aFallbackThatCantListenForTheSpokenLanguageIsPassedOver_data()
    {
        QTest::addColumn<QString>("modelId");
        QTest::addColumn<int>("localPrepares");
        QTest::newRow("English-only model") << QStringLiteral("moonshine-small") << 0;
        QTest::newRow("no model") << QString() << 1;
    }

    void aFallbackThatCantListenForTheSpokenLanguageIsPassedOver()
    {
        QFETCH(QString, modelId);
        QFETCH(int, localPrepares);
        ChainRig rig({QStringLiteral("codex"), QStringLiteral("local"), QStringLiteral("endpoint")});
        rig.settings.edit([](AppSettings &draft) { draft.speech.language = QStringLiteral("de"); return true; });
        rig.settings.edit([&](AppSettings &draft) { localModelId(draft.speech) = modelId; return true; });
        rig.speech[QStringLiteral("codex")]->prepareFailure = ProviderFailure{Network, QStringLiteral("refused")};
        rig.speech[QStringLiteral("local")]->prepareFailure =
            ProviderFailure{ProviderFailureKind::Unavailable, QStringLiteral("no model")};
        rig.listen();
        QCOMPARE(rig.speech[QStringLiteral("local")]->prepareCalls, localPrepares);
        QCOMPARE(rig.speech[QStringLiteral("local")]->startCalls, 0);
        QCOMPARE(rig.speech[QStringLiteral("endpoint")]->lastLanguage, QStringLiteral("de"));
    }

    // Behind ChatGPT Codex on Automatic, an English-only Local Model with no
    // language chosen is ready, and runs listening for English.
    void anEnglishOnlyFallbackBehindAutomaticListensForEnglish()
    {
        ChainRig rig({QStringLiteral("codex"), QStringLiteral("local")});
        rig.settings.edit([](AppSettings &draft) { draft.speech.language = QStringLiteral("auto"); return true; });
        rig.settings.edit([](AppSettings &draft) { localModelId(draft.speech) = QStringLiteral("parakeet"); return true; });
        LiveFacts facts;
        facts.downloadedModels = {QStringLiteral("parakeet")};
        QCOMPARE(fallbackProblem(ProviderRole::Speech, QStringLiteral("local"), rig.settings.dictationSnapshot(), facts),
                 FallbackProblem::None);

        rig.speech[QStringLiteral("codex")]->prepareFailure = ProviderFailure{Network, QStringLiteral("refused")};
        rig.listen();
        QCOMPARE(rig.speech[QStringLiteral("local")]->startCalls, 1);
        QCOMPARE(rig.speech[QStringLiteral("local")]->lastLanguage, QStringLiteral("en"));
    }

    // Refinement is told the language the fallback that heard the words
    // listened for, not the Spoken Language.
    void refinementGetsTheLanguageTheFallbackHeard()
    {
        ChainRig rig({QStringLiteral("codex"), QStringLiteral("claude")}, {QStringLiteral("openai")});
        rig.settings.edit([](AppSettings &draft) {
            draft.speech.language = QStringLiteral("de");
            draft.speech.services.choice(QStringLiteral("claude")).language = QStringLiteral("fr");
            return true;
        });
        rig.speech[QStringLiteral("codex")]->prepareFailure = ProviderFailure{Network, QStringLiteral("refused")};
        rig.listen();
        rig.speech[QStringLiteral("claude")]->emitFinalText(QStringLiteral("bonjour"));
        rig.session->stopListening();
        FakeRefiner *openai = rig.refiners[QStringLiteral("openai")];
        QTRY_COMPARE(openai->refineCalls, 1);
        QCOMPARE(openai->lastContext.spokenLanguage, QStringLiteral("fr"));
    }

    void astraFallbackLeavesCombinedTranscriptForRefinement()
    {
        FakeServer server;
        answerAstra(server);
        ChainRig rig({QStringLiteral("codex"), kOpenAiSpeech}, {QStringLiteral("openai")}, {}, server.origin());
        rig.settings.edit([](AppSettings &draft) {
            draft.refinement.services.choice(QStringLiteral("openai")).model = QStringLiteral("gpt-6.3-astra");
            return true;
        });
        rig.listen();
        FakeSpeechTranscriber *codex = rig.speech[QStringLiteral("codex")];
        codex->emitFinalText(QStringLiteral("first words"));
        codex->emitPartialText(QStringLiteral("last partial"));
        codex->emitFailure(QStringLiteral("refused"), false, SpeechPhase::Streaming, Network);
        rig.audio.pushAudio(QByteArray(640, '\0'));
        rig.session->stopListening();

        FakeRefiner *openai = rig.refiners[QStringLiteral("openai")];
        QTRY_COMPARE(openai->refineCalls, 1);
        QCOMPARE(openai->lastRawTranscript, QStringLiteral("first words last partial Astra words"));
        QCOMPARE(server.requests.size(), 1);
        QVERIFY(server.jsonBody(0).value(QStringLiteral("instructions")).toString()
                    .contains(QStringLiteral("Transcribe faithfully")));
    }

    void astraDictationHistoryKeepsOnlyAvailableRawTranscript_data()
    {
        QTest::addColumn<bool>("cleanup");
        QTest::addColumn<bool>("fallback");
        QTest::newRow("one pass") << true << false;
        QTest::newRow("verbatim") << false << false;
        QTest::newRow("fallback after cleanup") << true << true;
    }

    void astraDictationHistoryKeepsOnlyAvailableRawTranscript()
    {
        QFETCH(bool, cleanup);
        QFETCH(bool, fallback);
        const QString astraId = QStringLiteral("chatgpt-astra");
        const QString codexId = QStringLiteral("codex");
        const QString refinerId = QStringLiteral("openai");
        ChainRig rig({astraId, codexId}, {cleanup ? refinerId : kNoRefinementProvider});
        rig.settings.edit([](AppSettings &draft) { draft.history.keeps = HistoryKeep::Text; return true; });
        rig.settings.edit([&](AppSettings &draft) {
            draft.refinement.services.choice(refinerId).model = QStringLiteral("gpt-6.3-astra");
            return true;
        });
        auto *astra = rig.speech[astraId];
        const QString speechText = cleanup ? QStringLiteral("Cleaned words.") : QStringLiteral("spoken words");
        astra->onFinishInput = [astra, speechText] { astra->emitAttemptText(speechText); };
        QSignalSpy recorded(rig.session.get(), &DictationSession::dictationFinished);
        rig.listen();
        if (fallback) {
            auto *refiner = rig.refiners[refinerId];
            refiner->autoComplete = true;
            refiner->autoCompleteText = QStringLiteral("Finished words.");
            rig.session->pause();
            QTRY_COMPARE(astra->stopCalls, 1);
            rig.session->resume();
            QCOMPARE(astra->startCalls, 2);
            rig.audio.pushAudio("more");
            astra->autoCompleteOnFinish = false;
            astra->onFinishInput = [astra] {
                astra->emitFailure(QStringLiteral("refused"), false, SpeechPhase::Finalize, Network);
            };
            rig.session->pause();
            QTRY_COMPARE(astra->stopCalls, 2);
            // The next hears the pause's words, then what follows the resume.
            rig.session->resume();
            QTRY_COMPARE(rig.speech[codexId]->startCalls, 2);
            rig.speech[codexId]->emitFinalText(QStringLiteral("more words"));
        }
        rig.session->stopListening();

        QTRY_COMPARE(recorded.size(), 1);
        const HistoryEntry entry = recorded.first().first().value<HistoryEntry>();
        const QString finished = fallback ? QStringLiteral("Finished words.") : speechText;
        QCOMPARE(rig.delivery.lastText, finished);
        QCOMPARE(entry.text, std::optional<QString>(finished));
        QCOMPARE(entry.rawText, cleanup ? std::nullopt : std::optional<QString>(speechText));
    }

    // Astra's one-pass cleanup is finished text, laid out in lines. A raw
    // transcript's line breaks are only where the service cut it.
    void onlyCleanedUpSpeechKeepsItsLineBreaks_data()
    {
        QTest::addColumn<bool>("cleanup");
        QTest::addColumn<QString>("delivered");
        QTest::newRow("cleaned up") << true << "Hi Dana,\n\nTo buy:\n- milk\n- bread\n- jam";
        QTest::newRow("raw") << false << "Hi Dana, To buy: - milk - bread - jam";
    }

    void onlyCleanedUpSpeechKeepsItsLineBreaks()
    {
        QFETCH(bool, cleanup);
        QFETCH(QString, delivered);
        const QString astraId = QStringLiteral("chatgpt-astra");
        const QString refinerId = QStringLiteral("openai");
        ChainRig rig({astraId}, {cleanup ? refinerId : kNoRefinementProvider});
        rig.settings.edit([&](AppSettings &draft) {
            draft.refinement.services.choice(refinerId).model = QStringLiteral("gpt-6.3-astra");
            return true;
        });
        auto *astra = rig.speech[astraId];
        const QStringList pieces{QStringLiteral("Hi Dana,\n\nTo buy:\n- milk"), QStringLiteral("- bread"),
                                 QStringLiteral("- jam")};
        astra->onFinishInput = [astra, pieces] { astra->emitAttemptText(pieces.at(astra->startCalls - 1)); };
        rig.listen();
        for (int paused = 1; paused < pieces.size(); ++paused) {
            rig.session->pause();
            QTRY_COMPARE(astra->stopCalls, paused);
            rig.session->resume();
            QCOMPARE(astra->startCalls, paused + 1);
            rig.audio.pushAudio(QByteArray(640, '\0'));
        }
        rig.session->stopListening();

        QTRY_COMPARE(rig.delivery.calls, 1);
        QCOMPARE(rig.delivery.lastText, delivered);
    }

    // The session and fallbackProblem() decide a language skip the same way,
    // from the provider's own language list: Claude Voice can't listen for
    // Afrikaans, which ChatGPT Codex and a Custom Endpoint can.
    void theSessionAndFallbackProblemAgreeOnALanguageSkip()
    {
        ChainRig rig({QStringLiteral("codex"), QStringLiteral("claude"), QStringLiteral("endpoint")});
        rig.settings.edit([](AppSettings &draft) { draft.speech.language = QStringLiteral("af"); return true; });
        rig.speech[QStringLiteral("codex")]->prepareFailure = ProviderFailure{Network, QStringLiteral("refused")};
        rig.listen();
        QCOMPARE(rig.speech[QStringLiteral("claude")]->prepareCalls, 0);
        QCOMPARE(rig.speech[QStringLiteral("endpoint")]->startCalls, 1);

        AppSettings settings = rig.settings.dictationSnapshot();
        settings.speech.server.baseUrl = QStringLiteral("https://speech.example.com");
        const LiveFacts facts;
        QCOMPARE(fallbackProblem(ProviderRole::Speech, QStringLiteral("claude"), settings, facts),
                 FallbackProblem::SpokenLanguage);
        QCOMPARE(fallbackProblem(ProviderRole::Speech, QStringLiteral("endpoint"), settings, facts),
                 FallbackProblem::None);
    }

    // What needs the internet: a provider that signs in, and a server that
    // isn't on this computer or its network.
    void needsInternetCoversSignInsAndServersOutOnTheInternet()
    {
        AppSettings settings;
        QVERIFY(needsInternet(ProviderRole::Speech, QStringLiteral("codex"), settings));
        QVERIFY(needsInternet(ProviderRole::Refinement, QStringLiteral("openai"), settings));
        QVERIFY(!needsInternet(ProviderRole::Speech, QStringLiteral("local"), settings));
        QVERIFY(!needsInternet(ProviderRole::Refinement, QStringLiteral("local"), settings));
        settings.speech.server.baseUrl = QStringLiteral("http://192.168.1.20:8000");
        QVERIFY(!needsInternet(ProviderRole::Speech, QStringLiteral("endpoint"), settings));
        settings.speech.server.baseUrl = QStringLiteral("https://speech.example.com");
        QVERIFY(needsInternet(ProviderRole::Speech, QStringLiteral("endpoint"), settings));
    }

    // A provider failing inside startAttempt() makes way for the next, with the
    // microphone opened once for both.
    void aProviderFailingInsideStartAttemptMakesWay()
    {
        ChainRig rig({QStringLiteral("codex"), QStringLiteral("local")});
        FakeSpeechTranscriber *codex = rig.speech[QStringLiteral("codex")];
        codex->onStartAttempt = [codex] { codex->emitFailure(QStringLiteral("refused"), false, SpeechPhase::Connect, Network); };
        QSignalSpy notices(rig.session.get(), &DictationSession::popupNoticeRequested);
        rig.listen();
        QTRY_COMPARE(rig.speech[QStringLiteral("local")]->startCalls, 1);
        QCOMPARE(codex->cancelledAttempts, QList<quint64>{codex->currentAttemptId});
        QCOMPARE(rig.microphoneStarts, 1);
        QCOMPARE(notices.last().first().toString(),
                 QStringLiteral("ChatGPT Codex couldn't be reached. Local Model has this one."));
    }

    // Reconnects on the same provider come first, as without fallbacks; then
    // the next provider opens a fresh attempt with the words so far kept and
    // a reconnect budget of its own.
    void aDroppedProviderHandsOverAfterItsReconnects()
    {
        ChainRig rig({QStringLiteral("codex"), QStringLiteral("local")});
        FakeSpeechTranscriber *codex = rig.speech[QStringLiteral("codex")];
        FakeSpeechTranscriber *local = rig.speech[QStringLiteral("local")];
        rig.listen();
        codex->emitFinalText(QStringLiteral("first words"));
        for (int drop = 0; drop < 3; ++drop) {
            codex->emitFailure(QStringLiteral("dropped"), true, SpeechPhase::Streaming, Network);
        }
        QCOMPARE(codex->startCalls, 3);
        QCOMPARE(local->startCalls, 1);
        local->emitFailure(QStringLiteral("dropped"), true, SpeechPhase::Streaming, Network);
        QCOMPARE(local->startCalls, 2);
        local->emitFinalText(QStringLiteral("more words"));
        rig.session->stopListening();
        QTRY_COMPARE(rig.delivery.calls, 1);
        QCOMPARE(rig.delivery.lastText, QStringLiteral("first words more words"));
    }

    // Offline, speech providers that need the internet are passed over
    // untried at start, and the outcome says why.
    void offlineSkipsSpeechProvidersThatNeedTheInternet()
    {
        ChainRig rig({QStringLiteral("codex"), QStringLiteral("claude"), QStringLiteral("local")});
        rig.session->setReachability(Reachability::Offline);
        QSignalSpy outcome(rig.session.get(), &DictationSession::popupMessageRequested);
        rig.listen();
        QCOMPARE(rig.speech[QStringLiteral("codex")]->prepareCalls, 0);
        QCOMPARE(rig.speech[QStringLiteral("claude")]->prepareCalls, 0);
        QCOMPARE(rig.speech[QStringLiteral("local")]->startCalls, 1);
        QCOMPARE(rig.microphoneStarts, 1);
        rig.speech[QStringLiteral("local")]->emitFinalText(QStringLiteral("spoken words"));
        rig.session->stopListening();
        QTRY_COMPARE(outcome.size(), 1);
        QCOMPARE(outcome.first().at(0).toString(), QStringLiteral("Sent to the app • No internet, so Local Model did this one."));
    }

    // With no fallback, the dictation fails at its end, and offers no settings
    // page: none would bring the internet back.
    void anOnlyProviderOfflineFailsWithoutASettingsFix()
    {
        ChainRig rig({QStringLiteral("codex")});
        rig.session->setReachability(Reachability::Offline);
        QSignalSpy errors(rig.session.get(), &DictationSession::popupErrorRequested);
        rig.listen();
        rig.session->stopListening();
        QTRY_COMPARE(rig.session->state(), DictationState::Error);
        QCOMPARE(errors.last().at(0).toString(), QStringLiteral("No internet connection"));
        QCOMPARE(errors.last().at(1).value<PopupErrorAction>().fix, ErrorFix::None);
        QCOMPARE(rig.speech[QStringLiteral("codex")]->prepareCalls, 0);
    }

    // Offline, a dropped stream is not reconnected: the next provider takes
    // over at once.
    void aProviderDroppingOfflineHandsOverWithoutReconnecting()
    {
        ChainRig rig({QStringLiteral("codex"), QStringLiteral("local")});
        FakeSpeechTranscriber *codex = rig.speech[QStringLiteral("codex")];
        FakeSpeechTranscriber *local = rig.speech[QStringLiteral("local")];
        rig.listen();
        codex->emitFinalText(QStringLiteral("first words"));
        rig.session->setReachability(Reachability::Offline);
        codex->emitFailure(QStringLiteral("dropped"), true, SpeechPhase::Streaming, Network);
        QCOMPARE(codex->startCalls, 1);
        QCOMPARE(local->startCalls, 1);
        local->emitFinalText(QStringLiteral("more words"));
        rig.session->stopListening();
        QTRY_COMPARE(rig.delivery.calls, 1);
        QCOMPARE(rig.delivery.lastText, QStringLiteral("first words more words"));
    }

    // A stream that keeps ending within seconds spends its reconnects and
    // hands over; one that ends after streaming a while rolls over on the
    // same provider.
    void aStreamEndingAtOnceHandsOverAndAStableOneRollsOver()
    {
        ChainRig rig({QStringLiteral("codex"), QStringLiteral("local")});
        FakeSpeechTranscriber *codex = rig.speech[QStringLiteral("codex")];
        rig.listen();
        const int stableMs = SpeechAttemptPolicy::stableAttemptMs();
        SpeechAttemptPolicy::setStableAttemptMs(0);
        codex->emitCompletion();
        SpeechAttemptPolicy::setStableAttemptMs(stableMs);
        QCOMPARE(codex->startCalls, 2);
        QCOMPARE(rig.speech[QStringLiteral("local")]->startCalls, 0);
        for (int end = 0; end < 3; ++end) {
            codex->emitCompletion();
        }
        QCOMPARE(rig.speech[QStringLiteral("local")]->startCalls, 1);
    }

    // The next provider gets what the failed one got, then what was heard
    // while it prepared, each once and in order.
    void theNextProviderHearsItAll()
    {
        ChainRig rig({QStringLiteral("codex"), QStringLiteral("local")});
        FakeSpeechTranscriber *codex = rig.speech[QStringLiteral("codex")];
        FakeSpeechTranscriber *local = rig.speech[QStringLiteral("local")];
        local->backgroundPrepare = true;
        local->backgroundPrepareDelayMs = 100;
        rig.listen();
        rig.audio.pushAudio("a");
        codex->emitFailure(QStringLiteral("refused"), false, SpeechPhase::Connect, Network);
        rig.audio.pushAudio("b");
        rig.audio.pushAudio("c");
        QCOMPARE(local->startCalls, 0);
        QTRY_COMPARE(local->startCalls, 1);
        rig.audio.pushAudio("d");
        QCOMPARE(codex->audioChunks, QList<QByteArray>{"a"});
        QCOMPARE(local->audioChunks, (QList<QByteArray>{"a", "b", "c", "d"}));
    }

    // A provider that takes too long to prepare is passed over while the person
    // talks on, and the stop tries every provider once more with all of it.
    void aProviderTooSlowToPrepareIsPassedOver()
    {
        ChainRig rig({QStringLiteral("codex"), QStringLiteral("local")});
        FakeSpeechTranscriber *codex = rig.speech[QStringLiteral("codex")];
        FakeSpeechTranscriber *local = rig.speech[QStringLiteral("local")];
        local->backgroundPrepare = true;
        local->backgroundPrepareDelayMs = 300;
        DictationSpeech::setPrepareBudgetMs(50);
        const auto restore = qScopeGuard([] { DictationSpeech::setPrepareBudgetMs(10000); });
        QSignalSpy notices(rig.session.get(), &DictationSession::popupNoticeRequested);
        rig.listen();
        rig.audio.pushAudio("a");
        codex->emitFailure(QStringLiteral("refused"), false, SpeechPhase::Connect, Network);
        QTRY_COMPARE(notices.size(), 1);
        QCOMPARE(notices.first().first().toString(), onlyRecordingNotice());
        rig.audio.pushAudio("b");
        codex->audioChunks.clear();
        codex->onFinishInput = [codex] { codex->emitFinalText(QStringLiteral("back again")); };
        rig.session->stopListening();
        QTRY_COMPARE(rig.delivery.calls, 1);
        QCOMPARE(codex->audioChunks, (QList<QByteArray>{"a", "b"}));
        QCOMPARE(rig.delivery.lastText, QStringLiteral("back again"));
        QCOMPARE(local->startCalls, 0);
    }

    // A backup that hears nothing where the first service had words doesn't
    // outdo it: the words stay, and the person is told they may not be all.
    void aBackupThatHearsNothingLeavesTheWordsThatWereThere()
    {
        ChainRig rig({QStringLiteral("codex"), QStringLiteral("local")});
        FakeSpeechTranscriber *codex = rig.speech[QStringLiteral("codex")];
        QSignalSpy outcome(rig.session.get(), &DictationSession::popupErrorRequested);
        rig.listen();
        rig.audio.pushAudio("a");
        codex->emitFinalText(QStringLiteral("first part"));
        QVERIFY(pauseAndWait(*rig.session));
        rig.session->resume();
        QTRY_COMPARE(rig.microphoneStarts, 2);
        rig.audio.pushAudio("b");
        codex->emitFinalText(QStringLiteral("second part"));
        codex->autoCompleteOnFinish = false;
        rig.session->stopListening();
        QTRY_COMPARE(codex->stopCalls, 2);
        codex->emitFailure(QStringLiteral("no credit"), false, SpeechPhase::Finalize, ProviderFailureKind::RateLimited);
        QTRY_COMPARE(outcome.size(), 1);
        QCOMPARE(rig.delivery.lastText, QStringLiteral("first part second part"));
        QVERIFY(outcome.first().at(0).toString().contains(QStringLiteral("Part of the dictation may be missing")));
        QVERIFY(rig.session->recording()->exists());
    }

    // The attempt id moves on before the old provider is cancelled, so what
    // it emits while stopping, and after, never reaches the transcript; its
    // partial is kept once. A whole-attempt transcript from the next one
    // replaces only its own words, and a late partial can't repaint the
    // preview once refinement has the text.
    void aRetiredProviderCannotReachTheSession()
    {
        ChainRig rig({QStringLiteral("codex"), QStringLiteral("local")}, {QStringLiteral("openai")});
        FakeSpeechTranscriber *codex = rig.speech[QStringLiteral("codex")];
        FakeSpeechTranscriber *local = rig.speech[QStringLiteral("local")];
        codex->onCancelAttempt = [codex](quint64) { codex->emitFinalText(QStringLiteral("ghost")); };
        rig.listen();
        codex->emitPartialText(QStringLiteral("half"));
        codex->emitFailure(QStringLiteral("refused"), false, SpeechPhase::Streaming, Network);
        codex->emitAttemptText(QStringLiteral("overwrite"));
        codex->emitFailure(QStringLiteral("late"), false, SpeechPhase::Streaming, Network);
        QCOMPARE(rig.session->state(), DictationState::Listening);
        local->emitFinalText(QStringLiteral("rest"));
        local->emitAttemptText(QStringLiteral("rest corrected"));
        rig.session->stopListening();
        QTRY_COMPARE(rig.session->state(), DictationState::Refining);
        QSignalSpy preview(rig.session.get(), &DictationSession::previewChanged);
        local->emitPartialText(QStringLiteral("late partial"));
        QCOMPARE(preview.size(), 0);
        QCOMPARE(rig.refiners[QStringLiteral("openai")]->lastRawTranscript, QStringLiteral("half rest corrected"));
    }

    // A cancel moves the attempt id on first too, so a provider that emits
    // as it stops can't reopen a stream for the cancelled dictation.
    void aCancelledAttemptCannotReconnect()
    {
        ChainRig rig({QStringLiteral("codex")});
        FakeSpeechTranscriber *codex = rig.speech[QStringLiteral("codex")];
        codex->onCancelAttempt = [codex](quint64) {
            codex->emitFailure(QStringLiteral("closed"), true, SpeechPhase::Streaming, Network);
        };
        rig.listen();
        rig.session->cancel();
        QCOMPARE(rig.session->state(), DictationState::Idle);
        QCOMPARE(codex->startCalls, 1);
    }

    // A provider that fails once it has it all, as one out of usage does,
    // makes way too: the next hears the whole recording. The next dictation
    // starts on the one that worked.
    void aProviderFailingAtStopHandsOver()
    {
        ChainRig rig({QStringLiteral("endpoint"), QStringLiteral("local")});
        FakeSpeechTranscriber *endpoint = rig.speech[QStringLiteral("endpoint")];
        FakeSpeechTranscriber *local = rig.speech[QStringLiteral("local")];
        endpoint->autoCompleteOnFinish = false;
        local->onFinishInput = [local] { local->emitFinalText(QStringLiteral("all of it")); };
        QSignalSpy outcome(rig.session.get(), &DictationSession::popupMessageRequested);
        rig.listen();
        rig.audio.pushAudio("a");
        rig.audio.pushAudio("b");
        endpoint->emitPartialText(QStringLiteral("all"));
        rig.session->stopListening();
        QTRY_COMPARE(endpoint->stopCalls, 1);
        endpoint->emitFailure(QStringLiteral("no credit"), false, SpeechPhase::Finalize, ProviderFailureKind::RateLimited);
        QTRY_COMPARE(outcome.size(), 1);
        QCOMPARE(local->audioChunks, (QList<QByteArray>{"a", "b"}));
        QCOMPARE(rig.delivery.lastText, QStringLiteral("all of it"));
        QCOMPARE(outcome.first().at(0).toString(),
                 QStringLiteral("Sent to the app • Transcribed with Local Model. Custom Endpoint hit a usage limit."));

        rig.listen();
        QTRY_COMPARE(local->startCalls, 2);
        QCOMPARE(endpoint->startCalls, 1);
    }

    // Stopped with words from a quick resume still unsent: only those go to
    // the next provider, once, without the microphone, and refinement
    // follows once.
    void stoppingRoutesOnlyTheUnsentAudioToTheNextProvider()
    {
        ChainRig rig({QStringLiteral("codex"), QStringLiteral("local")});
        FakeSpeechTranscriber *codex = rig.speech[QStringLiteral("codex")];
        FakeSpeechTranscriber *local = rig.speech[QStringLiteral("local")];
        codex->autoCompleteOnFinish = false;
        rig.listen();
        codex->emitFinalText(QStringLiteral("paused words"));
        QVERIFY(pauseAndWait(*rig.session));
        rig.session->resume();
        QTRY_COMPARE(rig.microphoneStarts, 2);
        rig.audio.pushAudio("y");
        rig.session->stopListening();
        QCOMPARE(rig.session->state(), DictationState::Stopping);
        local->onStartAttempt = [local] { local->emitFinalText(QStringLiteral("resumed words")); };
        codex->emitFailure(QStringLiteral("refused"), false, SpeechPhase::Finalize, Network);
        QTRY_COMPARE(rig.delivery.calls, 1);
        QCOMPARE(local->audioChunks, QList<QByteArray>{"y"});
        QCOMPARE(local->stopCalls, 1);
        QTRY_COMPARE(rig.microphoneStarts, 2);
        QCOMPARE(rig.delivery.lastText, QStringLiteral("paused words resumed words"));
    }

    // "Canceled" hides itself after a while, but not from under a dictation
    // started meanwhile.
    void aCancelledMessageNeverHidesTheNextDictation()
    {
        ChainRig rig({QStringLiteral("claude")});
        rig.settings.edit([](AppSettings &draft) { draft.output.completionStatusDurationMs = 50; return true; });
        rig.listen();
        rig.session->cancel();
        QSignalSpy hidden(rig.session.get(), &DictationSession::popupHideRequested);
        rig.listen();
        QTest::qWait(150);
        QCOMPARE(hidden.count(), 0);
        QCOMPARE(rig.session->state(), DictationState::Listening);
    }

    // Stopped while the next provider prepares: it gets what was heard, then
    // refinement runs once. Cancelled instead: its preparation never applies
    // and nothing is delivered.
    void stopOrCancelWhileTheNextProviderPrepares_data()
    {
        QTest::addColumn<bool>("cancel");
        QTest::addColumn<bool>("restart");
        QTest::newRow("stop") << false << false;
        QTest::newRow("cancel") << true << false;
        QTest::newRow("cancel and start again") << true << true;
    }

    void stopOrCancelWhileTheNextProviderPrepares()
    {
        QFETCH(bool, cancel);
        QFETCH(bool, restart);
        ChainRig rig({QStringLiteral("codex"), QStringLiteral("local")});
        FakeSpeechTranscriber *codex = rig.speech[QStringLiteral("codex")];
        FakeSpeechTranscriber *local = rig.speech[QStringLiteral("local")];
        local->backgroundPrepare = true;
        local->backgroundPrepareDelayMs = 150;
        rig.listen();
        codex->emitFinalText(QStringLiteral("said"));
        codex->emitFailure(QStringLiteral("refused"), false, SpeechPhase::Connect, Network);
        rig.audio.pushAudio("z");
        if (cancel) {
            rig.session->cancel();
            if (restart) {
                QTRY_COMPARE(rig.session->state(), DictationState::Idle);
                rig.listen();
                QCOMPARE(codex->startCalls, 2);
            }
            QTest::qWait(400);
            QCOMPARE(local->prepareCalls, 0);
            QCOMPARE(local->startCalls, 0);
            QCOMPARE(rig.delivery.calls, 0);
            QCOMPARE(rig.session->state(), restart ? DictationState::Listening : DictationState::Idle);
            return;
        }
        rig.session->stopListening();
        QCOMPARE(rig.session->state(), DictationState::Stopping);
        QTRY_COMPARE(rig.delivery.calls, 1);
        QCOMPARE(local->audioChunks, QList<QByteArray>{"z"});
        QCOMPARE(local->stopCalls, 1);
        QTest::qWait(50);
        QCOMPARE(rig.delivery.calls, 1);
    }

    // A refiner that can't be reached makes way for the next, which gets the
    // same input with an empty preview; what the retired one sends after
    // doesn't count.
    void refinementFallsBackToTheNextRefiner()
    {
        ChainRig rig({QStringLiteral("codex")},
                     {QStringLiteral("openai"), QStringLiteral("anthropic"), QStringLiteral("local")});
        FakeRefiner *openai = rig.refiners[QStringLiteral("openai")];
        FakeRefiner *anthropic = rig.refiners[QStringLiteral("anthropic")];
        FakeRefiner *local = rig.refiners[QStringLiteral("local")];
        openai->prepareFailure = ProviderFailure{Network, QStringLiteral("refused")};
        rig.listen();
        rig.speech[QStringLiteral("codex")]->emitFinalText(QStringLiteral("spoken words"));
        QSignalSpy preview(rig.session.get(), &DictationSession::popupRefinementPreviewChanged);
        rig.session->stopListening();
        QTRY_COMPARE(anthropic->refineCalls, 1);
        anthropic->emitDeltaText(QStringLiteral("Half"));
        anthropic->emitFailure(QStringLiteral("server"), ProviderFailureKind::Server);
        QCOMPARE(preview.last().first().toString(), QString());
        anthropic->emitCompletedText(QStringLiteral("Stale."));
        QCOMPARE(rig.delivery.calls, 0);
        QCOMPARE(openai->refineCalls, 0);
        QCOMPARE(local->refineCalls, 1);
        QCOMPARE(local->lastRawTranscript, anthropic->lastRawTranscript);
        local->emitCompletedText(QStringLiteral("Spoken words."));
        QCOMPARE(rig.delivery.calls, 1);
        QCOMPARE(rig.delivery.lastText, QStringLiteral("Spoken words."));
    }

    // Offline, refiners that need the internet are passed over untried
    // rather than left to time out, and the outcome says why.
    void offlineSkipsRefinersThatNeedTheInternet()
    {
        ChainRig rig({QStringLiteral("codex")},
                     {QStringLiteral("openai"), QStringLiteral("anthropic"), QStringLiteral("local")});
        FakeRefiner *openai = rig.refiners[QStringLiteral("openai")];
        FakeRefiner *anthropic = rig.refiners[QStringLiteral("anthropic")];
        FakeRefiner *local = rig.refiners[QStringLiteral("local")];
        local->autoComplete = true;
        local->autoCompleteText = QStringLiteral("Spoken words.");
        QSignalSpy outcome(rig.session.get(), &DictationSession::popupMessageRequested);
        rig.listen();
        rig.speech[QStringLiteral("codex")]->emitFinalText(QStringLiteral("spoken words"));
        rig.session->setReachability(Reachability::Offline);
        rig.session->stopListening();
        QTRY_COMPARE(rig.delivery.calls, 1);
        QCOMPARE(rig.delivery.lastText, QStringLiteral("Spoken words."));
        QCOMPARE(openai->prepareCalls + openai->refineCalls, 0);
        QCOMPARE(anthropic->prepareCalls + anthropic->refineCalls, 0);
        QTRY_COMPARE(outcome.size(), 1);
        QCOMPARE(outcome.first().at(0).toString(), QStringLiteral("Sent to the app • No internet, so Local Runner did this one."));
    }

    // An unusable answer is not a missing service: no other refiner is
    // tried, and the raw transcript is pasted with today's outcome.
    void anUnusableRefinementStopsTheChain_data()
    {
        QTest::addColumn<bool>("emptyAnswer");
        QTest::newRow("empty answer") << true;
        QTest::newRow("invalid result") << false;
    }

    void anUnusableRefinementStopsTheChain()
    {
        QFETCH(bool, emptyAnswer);
        ChainRig rig({QStringLiteral("codex")}, {QStringLiteral("openai"), QStringLiteral("local")});
        FakeRefiner *openai = rig.refiners[QStringLiteral("openai")];
        QSignalSpy outcome(rig.session.get(), &DictationSession::popupMessageRequested);
        rig.listen();
        rig.speech[QStringLiteral("codex")]->emitFinalText(QStringLiteral("spoken words"));
        rig.session->stopListening();
        QTRY_COMPARE(openai->refineCalls, 1);
        if (emptyAnswer) {
            openai->emitCompletedText(QString());
        } else {
            openai->emitFailure(QStringLiteral("truncated"), ProviderFailureKind::InvalidResult);
        }
        QCOMPARE(rig.delivery.calls, 1);
        QCOMPARE(rig.delivery.lastText, QStringLiteral("spoken words"));
        QCOMPARE(rig.refiners[QStringLiteral("local")]->refineCalls, 0);
        QTRY_COMPARE(rig.delivery.answers, 1);
        QCOMPARE(outcome.first().at(0).toString(), emptyAnswer ? QStringLiteral("Sent to the app")
                                                               : QStringLiteral("Used raw transcript • Sent to the app"));
        QCOMPARE(outcome.first().at(1).value<PopupOutcome>(),
                 emptyAnswer ? PopupOutcome::Inserted : PopupOutcome::Fallback);
    }

    // A selection edit walks the same chain. With every refiner gone it
    // fails with today's error and pastes nothing; an unusable edit fails at
    // once.
    void aSelectionEditWalksTheChainAndNeverPastesTheInstruction_data()
    {
        QTest::addColumn<QString>("secondRefiner");
        QTest::addColumn<QString>("delivered");
        QTest::newRow("fallback edits") << QStringLiteral("answers") << QStringLiteral("The release is Friday.");
        QTest::newRow("all unavailable") << QStringLiteral("unavailable") << QString();
        QTest::newRow("unusable edit") << QStringLiteral("unusable") << QString();
    }

    void aSelectionEditWalksTheChainAndNeverPastesTheInstruction()
    {
        QFETCH(QString, secondRefiner);
        QFETCH(QString, delivered);
        ChainRig rig({QStringLiteral("codex")}, {QStringLiteral("openai"), QStringLiteral("local")});
        rig.target.target.selectedText = QStringLiteral("the release is tomorrow");
        rig.target.target.selectionStart = 0;
        rig.target.target.selectionEnd = 23;
        FakeRefiner *local = rig.refiners[QStringLiteral("local")];
        rig.refiners[QStringLiteral("openai")]->prepareFailure = ProviderFailure{Network, QStringLiteral("refused")};
        rig.listen();
        rig.speech[QStringLiteral("codex")]->emitFinalText(QStringLiteral("make it friday"));
        rig.session->stopListening();
        QTRY_COMPARE(local->refineCalls, 1);
        if (secondRefiner == QStringLiteral("answers")) {
            local->emitCompletedText(QStringLiteral("The release is Friday."));
        } else if (secondRefiner == QStringLiteral("unavailable")) {
            local->emitFailure(QStringLiteral("runner stopped"), Network);
        } else {
            local->emitCompletedText(QString());
        }
        if (!delivered.isEmpty()) {
            QCOMPARE(rig.session->state(), DictationState::Reviewing);
            rig.session->replaceSelection();
        }
        QCOMPARE(rig.delivery.calls, delivered.isEmpty() ? 0 : 1);
        if (!delivered.isEmpty()) {
            QCOMPARE(rig.delivery.lastText, delivered);
            return;
        }
        QCOMPARE(rig.session->state(), DictationState::Error);
        QCOMPARE(rig.session->lastMessage(), secondRefiner == QStringLiteral("unavailable")
                                                  ? QStringLiteral("runner stopped")
                                                  : QStringLiteral("The refinement model returned an unusable selection edit"));
    }

    // Captured once at start because a refiner in the chain reads it, and
    // set afresh for each refiner tried: only one that reads it gets it.
    void theScreenshotGoesOnlyToARefinerThatReadsIt_data()
    {
        QTest::addColumn<bool>("primaryReads");
        QTest::newRow("fallback reads it") << false;
        QTest::newRow("primary reads it") << true;
    }

    void theScreenshotGoesOnlyToARefinerThatReadsIt()
    {
        QFETCH(bool, primaryReads);
        ChainRig rig({QStringLiteral("codex")}, {QStringLiteral("openai"), QStringLiteral("local")});
        rig.settings.edit([](AppSettings &draft) { draft.refinement.includeScreenshotContext = true; return true; });
        // Registered again with whether each reads it.
        for (const QString &id : {QStringLiteral("openai"), QStringLiteral("local")}) {
            registerFakeRefiner(rig.registry, &rig.refiners[id], id, testLabel(ProviderRole::Refinement, id),
                                (id == QStringLiteral("openai")) == primaryReads);
            rig.registry.refinementProvider(id);
        }
        FakeRefiner *openai = rig.refiners[QStringLiteral("openai")];
        FakeRefiner *local = rig.refiners[QStringLiteral("local")];
        rig.listen();
        QCOMPARE(rig.screenshots.captureCalls, 1);
        rig.speech[QStringLiteral("codex")]->emitFinalText(QStringLiteral("spoken words"));
        rig.session->stopListening();
        QTRY_COMPARE(openai->refineCalls, 1);
        QCOMPARE(openai->lastContext.hasScreenshot(), primaryReads);
        openai->emitFailure(QStringLiteral("refused"), Network);
        QCOMPARE(local->refineCalls, 1);
        QCOMPARE(local->lastContext.hasScreenshot(), !primaryReads);
    }

    void astraUploadsOnlyTheCurrentDictationsScreenshot()
    {
        FakeServer server;
        answerAstra(server);
        ChainRig rig({kOpenAiSpeech}, {QStringLiteral("openai")}, {}, server.origin());
        rig.settings.edit([](AppSettings &draft) {
            draft.refinement.includeScreenshotContext = true;
            draft.refinement.services.choice(QStringLiteral("openai")).model = QStringLiteral("gpt-6.3-astra");
            draft.output.completionStatusDurationMs = 0;
            return true;
        });
        rig.screenshots.autoComplete = false;

        for (int run = 0; run < 2; ++run) {
            rig.listen();
            QCOMPARE(rig.screenshots.captureCalls, run + 1);
            const bool captured = run == 0;
            if (captured) {
                emit rig.screenshots.captured(rig.screenshots.data, rig.screenshots.mediaType);
            }
            rig.audio.pushAudio(QByteArray(640, '\0'));
            rig.session->stopListening();
            QTRY_COMPARE(rig.session->state(), DictationState::Idle);
            QCOMPARE(rig.delivery.lastText, QStringLiteral("Astra words"));
            QCOMPARE(rig.refiners[QStringLiteral("openai")]->refineCalls, 0);
            QCOMPARE(server.requests.size(), run + 1);
            const QJsonArray input = server.jsonBody(run).value(QStringLiteral("input")).toArray();
            QCOMPARE(input.size(), 1);
            const QJsonArray content = input.first().toObject().value(QStringLiteral("content")).toArray();
            QCOMPARE(content.size(), captured ? 3 : 2);
            if (captured) {
                QCOMPARE(content.last().toObject().value(QStringLiteral("image_url")).toString(),
                         QStringLiteral("data:image/png;base64,") + QString::fromLatin1(rig.screenshots.data.toBase64()));
            }
        }
    }

    // A fallback refiner whose sign-in expired renews it on the worker
    // before it runs; stopped meanwhile, the raw transcript is pasted once
    // and the renewal's result is dropped.
    void aColdFallbackRefinerRenewsOffTheGuiThread_data()
    {
        QTest::addColumn<bool>("stopWhileRenewing");
        QTest::newRow("renews and refines") << false;
        QTest::newRow("stopped while renewing") << true;
    }

    void aColdFallbackRefinerRenewsOffTheGuiThread()
    {
        QFETCH(bool, stopWhileRenewing);
        ChainRig rig({QStringLiteral("codex")}, {QStringLiteral("local"), QStringLiteral("openai")});
        FakeRefiner *openai = rig.refiners[QStringLiteral("openai")];
        rig.refiners[QStringLiteral("local")]->prepareFailure = ProviderFailure{Network, QStringLiteral("no runner")};
        rig.listen();
        openai->refreshRequired = true;
        openai->refreshDelayMs = 100;
        rig.speech[QStringLiteral("codex")]->emitFinalText(QStringLiteral("spoken words"));
        rig.session->stopListening();
        QTRY_COMPARE(rig.session->state(), DictationState::Refining);
        QCOMPARE(openai->prepareCalls, 0);
        if (stopWhileRenewing) {
            rig.session->stopListening();
            QCOMPARE(rig.delivery.calls, 1);
            QTest::qWait(250);
            QCOMPARE(openai->refreshCalls, 0);
            QCOMPARE(openai->refineCalls, 0);
            QCOMPARE(rig.delivery.calls, 1);
            return;
        }
        QTRY_COMPARE(openai->refineCalls, 1);
        QCOMPARE(openai->refreshRuns(), 1);
        QCOMPARE(openai->refreshCalls, 1);
    }

    // What the popup says after a session that used fallbacks, and what
    // Insights keeps: "No internet" only when the system said so as they
    // failed.
    void theOutcomeNamesTheFallbacksThatDidTheWork_data()
    {
        QTest::addColumn<int>("reachability");
        QTest::addColumn<QString>("message");
        QTest::newRow("offline") << int(Reachability::Offline)
                                 << QStringLiteral("Sent to the app • No internet, so Custom Endpoint and Local Runner did "
                                                   "this one.");
        QTest::newRow("unknown") << int(Reachability::Unknown)
                                 << QStringLiteral("Sent to the app • Transcribed with Custom Endpoint. ChatGPT Codex "
                                                   "couldn't be reached. Cleaned up with Local Runner. OpenAI "
                                                   "couldn't be reached.");
    }

    void theOutcomeNamesTheFallbacksThatDidTheWork()
    {
        QFETCH(int, reachability);
        ChainRig rig({QStringLiteral("codex"), QStringLiteral("endpoint")},
                     {QStringLiteral("openai"), QStringLiteral("local")});
        rig.settings.edit([](AppSettings &draft) { draft.history.keeps = HistoryKeep::Text; return true; });
        rig.session->setReachability(Reachability(reachability));
        rig.speech[QStringLiteral("codex")]->prepareFailure = ProviderFailure{Network, QStringLiteral("refused")};
        rig.refiners[QStringLiteral("openai")]->prepareFailure = ProviderFailure{Network, QStringLiteral("refused")};
        rig.refiners[QStringLiteral("local")]->autoComplete = true;
        rig.refiners[QStringLiteral("local")]->autoCompleteText = QStringLiteral("Spoken words.");
        QSignalSpy outcome(rig.session.get(), &DictationSession::popupMessageRequested);
        QSignalSpy recorded(rig.session.get(), &DictationSession::dictationFinished);
        rig.listen();
        rig.speech[QStringLiteral("endpoint")]->emitFinalText(QStringLiteral("spoken words"));
        rig.session->stopListening();
        QTRY_COMPARE(outcome.size(), 1);
        QTEST(outcome.first().at(0).toString(), "message");
        QCOMPARE(outcome.first().at(1).value<PopupOutcome>(), PopupOutcome::Fallback);
        QCOMPARE(outcome.first().at(2).value<PopupErrorAction>().fix, ErrorFix::None);
        const DictationRecord record = recorded.first().first().value<HistoryEntry>().stats;
        QCOMPARE(record.speechProviders, QStringList{QStringLiteral("endpoint")});
        QCOMPARE(record.refinementProviders, QStringList{QStringLiteral("local")});
    }

    // A provider dropping mid-dictation: the note says who finished, and both
    // providers ran.
    void aSwitchMidDictationSaysWhoFinished()
    {
        ChainRig rig({QStringLiteral("codex"), QStringLiteral("local")});
        rig.settings.edit([](AppSettings &draft) { draft.history.keeps = HistoryKeep::Text; return true; });
        QSignalSpy outcome(rig.session.get(), &DictationSession::popupMessageRequested);
        QSignalSpy recorded(rig.session.get(), &DictationSession::dictationFinished);
        rig.listen();
        rig.speech[QStringLiteral("codex")]->emitFinalText(QStringLiteral("first"));
        for (int drop = 0; drop < 3; ++drop) {
            rig.speech[QStringLiteral("codex")]->emitFailure(QStringLiteral("dropped"), true,
                                                            SpeechPhase::Streaming, Network);
        }
        rig.speech[QStringLiteral("local")]->emitFinalText(QStringLiteral("second"));
        rig.session->stopListening();
        QTRY_COMPARE(outcome.size(), 1);
        QCOMPARE(outcome.first().at(0).toString(),
                 QStringLiteral("Sent to the app • ChatGPT Codex dropped, so Local Model finished."));
        QCOMPARE(recorded.first().first().value<HistoryEntry>().stats.speechProviders,
                 (QStringList{QStringLiteral("codex"), QStringLiteral("local")}));
    }

    // The last provider failing after it started is named too, and never
    // credited: with nothing heard the error names each provider, and with
    // words kept no provider "finished" them.
    void theLastProviderFailingAfterItStartedIsNamedAndNotCredited()
    {
        ChainRig rig({QStringLiteral("codex"), QStringLiteral("local")});
        FakeSpeechTranscriber *codex = rig.speech[QStringLiteral("codex")];
        FakeSpeechTranscriber *local = rig.speech[QStringLiteral("local")];
        codex->onStartAttempt = [codex] {
            codex->emitFailure(QStringLiteral("refused"), false, SpeechPhase::Connect, Network);
        };
        local->onStartAttempt = [local] {
            local->emitFailure(QStringLiteral("model failed to load"), false, SpeechPhase::Load, ProviderFailureKind::Unavailable);
        };
        QSignalSpy errors(rig.session.get(), &DictationSession::popupErrorRequested);
        rig.listen();
        rig.audio.pushAudio("a");
        rig.session->stopListening();
        QTRY_COMPARE(rig.session->state(), DictationState::Error);
        QCOMPARE(errors.last().at(0).toString(),
                 QStringLiteral("No speech service is available. ChatGPT Codex couldn't be reached and Local Model "
                                "couldn't load its model."));
    }

    void wordsKeptAfterEveryProviderFailedAreNotCreditedToOne()
    {
        ChainRig rig({QStringLiteral("codex"), QStringLiteral("local")});
        FakeSpeechTranscriber *codex = rig.speech[QStringLiteral("codex")];
        FakeSpeechTranscriber *local = rig.speech[QStringLiteral("local")];
        QSignalSpy outcome(rig.session.get(), &DictationSession::popupErrorRequested);
        rig.listen();
        rig.audio.pushAudio("a");
        codex->emitFinalText(QStringLiteral("said"));
        codex->onStartAttempt = [codex] {
            codex->emitFailure(QStringLiteral("refused"), false, SpeechPhase::Streaming, Network);
        };
        local->onStartAttempt = [local] {
            local->emitFailure(QStringLiteral("model failed to load"), false, SpeechPhase::Load, ProviderFailureKind::Unavailable);
        };
        codex->emitFailure(QStringLiteral("refused"), false, SpeechPhase::Streaming, Network);
        QCOMPARE(local->startCalls, 1);
        // Stopping tries both once more.
        rig.session->stopListening();
        QTRY_COMPARE(outcome.size(), 1);
        QCOMPARE(local->startCalls, 2);
        QCOMPARE(rig.delivery.lastText, QStringLiteral("said"));
        QCOMPARE(outcome.first().at(0).toString(),
                 QStringLiteral("Used raw transcript • Sent to the app • Local Model couldn't load its model. • Part "
                                "of the dictation may be missing. The connection dropped."));
    }

    // A provider that never connected, though the microphone was already
    // open, couldn't be reached rather than dropped.
    void aConnectFailureAfterListeningSaysCouldntBeReached()
    {
        ChainRig rig({QStringLiteral("codex"), QStringLiteral("local")});
        QSignalSpy outcome(rig.session.get(), &DictationSession::popupMessageRequested);
        rig.listen();
        rig.speech[QStringLiteral("codex")]->emitFailure(QStringLiteral("offline"), false, SpeechPhase::Connect,
                                                         Network);
        rig.speech[QStringLiteral("local")]->emitFinalText(QStringLiteral("spoken words"));
        rig.session->stopListening();
        QTRY_COMPARE(outcome.size(), 1);
        QCOMPARE(outcome.first().at(0).toString(),
                 QStringLiteral("Sent to the app • Transcribed with Local Model. ChatGPT Codex couldn't be reached."));
    }

    // The microphone failing after words were heard delivers them, as it
    // always has: as the raw transcript, unless refinement then cleans them up.
    // So does speech a provider holds without text until the input ends.
    void aCaptureFailureAfterWordsDeliversThem_data()
    {
        QTest::addColumn<bool>("refines");
        QTest::addColumn<bool>("heldUntilTheEnd");
        QTest::addColumn<QString>("message");
        QTest::addColumn<int>("outcome");
        QTest::newRow("without refinement")
            << false << false << QStringLiteral("Used raw transcript • Sent to the app") << int(PopupOutcome::Fallback);
        QTest::newRow("refined") << true << false << QStringLiteral("Sent to the app") << int(PopupOutcome::Inserted);
        QTest::newRow("held by the provider")
            << false << true << QStringLiteral("Used raw transcript • Sent to the app") << int(PopupOutcome::Fallback);
    }

    void aCaptureFailureAfterWordsDeliversThem()
    {
        QFETCH(bool, refines);
        QFETCH(bool, heldUntilTheEnd);
        ChainRig rig({QStringLiteral("codex"), QStringLiteral("local")},
                     refines ? QStringList{QStringLiteral("openai")} : QStringList{QStringLiteral("none")});
        if (refines) {
            rig.refiners[QStringLiteral("openai")]->autoComplete = true;
            rig.refiners[QStringLiteral("openai")]->autoCompleteText = QStringLiteral("Spoken words.");
        }
        QSignalSpy outcome(rig.session.get(), &DictationSession::popupMessageRequested);
        rig.listen();
        FakeSpeechTranscriber *codex = rig.speech[QStringLiteral("codex")];
        if (heldUntilTheEnd) {
            emit rig.audio.levelChanged(0.5f);
            codex->onFinishInput = [codex] { codex->emitFinalText(QStringLiteral("spoken words")); };
        } else {
            codex->emitFinalText(QStringLiteral("spoken words"));
        }
        rig.audio.startResult = false;
        rig.audio.emitFailure(QStringLiteral("The microphone was disconnected"));
        QTRY_COMPARE(outcome.size(), 1);
        QCOMPARE(rig.delivery.lastText, refines ? QStringLiteral("Spoken words.") : QStringLiteral("spoken words"));
        QTEST(outcome.first().at(0).toString(), "message");
        QTEST(int(outcome.first().at(1).value<PopupOutcome>()), "outcome");
        QCOMPARE(rig.speech[QStringLiteral("local")]->prepareCalls, 0);
    }

    // A sign-in turned down: a successful outcome with Open Accounts, up
    // for at least as long as an error would be, so the fix can be used.
    void aTurnedDownSignInOffersAccountsAndStaysUpToBeRead()
    {
        ChainRig rig({QStringLiteral("codex"), QStringLiteral("local")});
        rig.settings.edit([](AppSettings &draft) { draft.output.completionStatusDurationMs = 100; return true; });
        rig.speech[QStringLiteral("codex")]->prepareFailure =
            ProviderFailure{ProviderFailureKind::Authentication, QStringLiteral("expired")};
        QSignalSpy outcome(rig.session.get(), &DictationSession::popupMessageRequested);
        rig.listen();
        rig.speech[QStringLiteral("local")]->emitFinalText(QStringLiteral("spoken words"));
        rig.session->stopListening();
        QTRY_COMPARE(outcome.size(), 1);
        QCOMPARE(outcome.first().at(0).toString(),
                 QStringLiteral("Sent to the app • Used Local Model. Your ChatGPT sign-in has expired."));
        const PopupErrorAction fix = outcome.first().at(2).value<PopupErrorAction>();
        QCOMPARE(fix.fix, ErrorFix::SettingsPage);
        QCOMPARE(fix.pageId, QStringLiteral("models"));
        QTest::qWait(400);
        QCOMPARE(rig.session->state(), DictationState::Delivering);
    }

    // Without fallbacks the outcome is today's, even though the refiner's
    // failure is known.
    void withoutFallbacksTheOutcomeIsTodays()
    {
        ChainRig rig({QStringLiteral("codex")}, {QStringLiteral("openai")});
        rig.refiners[QStringLiteral("openai")]->prepareFailure = ProviderFailure{Network, QStringLiteral("refused")};
        QSignalSpy outcome(rig.session.get(), &DictationSession::popupMessageRequested);
        rig.listen();
        rig.speech[QStringLiteral("codex")]->emitFinalText(QStringLiteral("spoken words"));
        rig.session->stopListening();
        QTRY_COMPARE(outcome.size(), 1);
        QCOMPARE(outcome.first().at(0).toString(), QStringLiteral("Used raw transcript • Sent to the app"));
        QCOMPARE(outcome.first().at(2).value<PopupErrorAction>().fix, ErrorFix::None);
    }

    // An expired sign-in renews on the worker before refinement, and one that
    // can't renew fails the refiner there: prepare(), which would renew it on
    // the GUI thread, is never reached.
    void aRefinerRenewsItsSignInOffTheGuiThread()
    {
        SettingsStore settings;
        settings.raw().clear();
        settings.edit([](AppSettings &draft) { draft.refinement.services.order = {QStringLiteral("openai")}; return true; });
        FakeAudioInput audio;
        FakeMediaController media;
        FakeDelivery delivery;
        ProviderRegistry registry;
        FakeSpeechTranscriber *speech = nullptr;
        FakeRefiner *refiner = nullptr;
        registerFakeSpeechProvider(registry, &speech);
        registerFakeRefiner(registry, &refiner);
        DictationSession session(&settings, &audio, &media, &delivery, &registry);
        session.startListening();
        QTRY_COMPARE(session.state(), DictationState::Listening);
        refiner->refreshRequired = true;
        refiner->refreshFailure = ProviderFailure{ProviderFailureKind::Network, QStringLiteral("refresh failed")};
        speech->emitFinalText(QStringLiteral("spoken words"));
        session.stopListening();
        QTRY_COMPARE(delivery.calls, 1);
        QCOMPARE(refiner->refreshRuns(), 1);
        QCOMPARE(refiner->prepareCalls, 0);
        QCOMPARE(delivery.lastText, QStringLiteral("spoken words"));
    }

    // A failure that switched one session's speech provider is not the next
    // session's: when its chain runs out, nothing had switched it.
    void aSwitchFailureDoesNotCarryIntoTheNextSession()
    {
        ProviderRegistry registry;
        std::map<QString, FakeSpeechTranscriber *> speech;
        for (const QString &id : {QStringLiteral("claude"), QStringLiteral("codex")}) {
            registerFakeSpeechProvider(registry, &speech[id], id);
            registry.speechProvider(id);
        }
        TranscriptState transcript;
        DictationSpeech dictation(&registry, &transcript);
        QList<SpeechFailure> switchFailures;
        connect(&dictation, &DictationSpeech::exhausted, this,
                [&](const SpeechFailure &failure) { switchFailures << failure; });
        AppSettings settings;
        settings.speech.language = QStringLiteral("en");
        settings.speech.services.order = {QStringLiteral("claude"), QStringLiteral("codex")};

        dictation.begin();
        QVERIFY(dictation.selectProviders(settings.speech));
        dictation.start(settings, nullptr);
        speech[QStringLiteral("claude")]->emitFailure(QStringLiteral("claude is down"), false, SpeechPhase::Streaming,
                                                      ProviderFailureKind::Server);
        QCOMPARE(speech[QStringLiteral("codex")]->startCalls, 1);

        speech[QStringLiteral("codex")]->prepareFailure =
            ProviderFailure{ProviderFailureKind::Unavailable, QStringLiteral("codex is down")};
        settings.speech.services.order = {QStringLiteral("codex")};
        dictation.begin();
        QVERIFY(dictation.selectProviders(settings.speech));
        dictation.start(settings, nullptr);
        QCOMPARE(switchFailures.size(), 1);
        QCOMPARE(switchFailures.first().message, QString());
    }

    void noSpeechServiceNamesEachProviderAndWhy()
    {
        QCOMPARE(noSpeechServiceText({speechIssue(QStringLiteral("codex"), Stage::Prepare, ProviderFailureKind::Network),
                                      speechIssue(QStringLiteral("endpoint"), Stage::Prepare,
                                                  ProviderFailureKind::Timeout),
                                      speechIssue(QStringLiteral("local"), Stage::Prepare,
                                                  ProviderFailureKind::Unavailable)},
                                     testLabel),
                 QStringLiteral("No speech service is available. ChatGPT Codex couldn't be reached, Custom Endpoint "
                                "didn't answer and Local Model has no model downloaded."));
    }
};

SPEECHER_TEST_SUITE(dictation_session_fallbacks, DictationSessionFallbacksTests)

#include "test_dictation_session_fallbacks.moc"
