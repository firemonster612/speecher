#include "common/test_prelude.h"
#include "common/test_doubles.h"
#include "common/apps_fixtures.h"
#include "common/audio_input_waits.h"
#include "common/test_http.h"
#include "core/ProviderAttemptIssueText.h"
#include "core/ProviderReadiness.h"
#include "core/settings/SettingsKeys.h"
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
            << false << dropped
            << QStringLiteral("Pasted • ChatGPT Codex dropped, so Local Model finished. A few words may be missing.")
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
    // has a job for it, and the microphone opens once, for the one that
    // prepared.
    void speechStartsOnTheFirstProviderThatPrepares()
    {
        ChainRig rig({QStringLiteral("codex"), QStringLiteral("claude"), QStringLiteral("endpoint")});
        rig.speech[QStringLiteral("codex")]->prepareFailure = ProviderFailure{Network, QStringLiteral("offline")};
        rig.speech[QStringLiteral("claude")]->backgroundPrepare = true;
        rig.speech[QStringLiteral("claude")]->prepareFailure =
            ProviderFailure{ProviderFailureKind::Authentication, QStringLiteral("expired")};
        QSignalSpy signIns(rig.session.get(), &DictationSession::providerSignInObserved);
        rig.listen();
        QCOMPARE(rig.speech[QStringLiteral("codex")]->startCalls, 0);
        QCOMPARE(rig.speech[QStringLiteral("claude")]->startCalls, 0);
        QCOMPARE(rig.speech[QStringLiteral("endpoint")]->startCalls, 1);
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

    void noSpeechProviderStartsAndTheErrorNamesEach()
    {
        ChainRig rig({QStringLiteral("codex"), QStringLiteral("endpoint"), QStringLiteral("local")});
        rig.speech[QStringLiteral("codex")]->prepareFailure = ProviderFailure{Network, QStringLiteral("refused")};
        rig.speech[QStringLiteral("endpoint")]->prepareFailure =
            ProviderFailure{ProviderFailureKind::Timeout, QStringLiteral("slow")};
        rig.speech[QStringLiteral("local")]->prepareFailure =
            ProviderFailure{ProviderFailureKind::Unavailable, QStringLiteral("no model")};
        QSignalSpy errors(rig.session.get(), &DictationSession::popupErrorRequested);
        rig.session->startListening();
        QTRY_COMPARE(rig.session->state(), DictationState::Error);
        QCOMPARE(errors.last().at(0).toString(),
                 QStringLiteral("No speech service is available. ChatGPT Codex couldn't be reached, Custom Endpoint "
                                "didn't answer and Local Model has no model downloaded."));
        QCOMPARE(errors.last().at(1).value<PopupErrorAction>().pageId, QStringLiteral("models"));
        QCOMPARE(rig.microphoneStarts, 0);
    }

    // A key the keyring can't give fails its own provider, read on the
    // worker; the next provider still starts.
    void aSpeechKeyThatCantBeReadFailsOnlyItsProvider()
    {
        ChainRig rig({QStringLiteral("endpoint"), QStringLiteral("local")}, {QStringLiteral("none")},
                     {QStringLiteral("speech-endpoint-key")});
        qputenv("SPEECHER_TEST_KEYRING_READ_TIMEOUT", "1");
        qputenv("SPEECHER_TEST_KEYRING_READ_DELAY_MS", "250");
        qputenv("SPEECHER_TEST_KEYRING_REFUSE_GUI_THREAD", "1");
        const auto restore = qScopeGuard([] {
            qunsetenv("SPEECHER_TEST_KEYRING_READ_TIMEOUT");
            qunsetenv("SPEECHER_TEST_KEYRING_READ_DELAY_MS");
            qunsetenv("SPEECHER_TEST_KEYRING_REFUSE_GUI_THREAD");
        });
        rig.session->startListening();
        QTRY_COMPARE_WITH_TIMEOUT(rig.session->state(), DictationState::Listening, 3000);
        QCOMPARE(rig.speech[QStringLiteral("endpoint")]->prepareCalls, 0);
        QCOMPARE(rig.speech[QStringLiteral("local")]->startCalls, 1);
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
        QCOMPARE(rig.speech[QStringLiteral("local")]->startCalls, 1);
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
            astra->autoCompleteOnFinish = false;
            astra->onFinishInput = [astra] {
                astra->emitFailure(QStringLiteral("refused"), false, SpeechPhase::Finalize, Network);
            };
            rig.session->pause();
            QTRY_COMPARE(astra->stopCalls, 2);
            rig.session->resume();
            QTRY_COMPARE(rig.speech[codexId]->startCalls, 1);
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

    // A primary that fails inside its first attempt hands over to a fallback
    // that opens its own at once: the transcript keeps the fallback's
    // language.
    void refinementGetsTheLanguageOfAFallbackOpenedInsideTheFailedAttempt()
    {
        ChainRig rig({QStringLiteral("codex"), QStringLiteral("claude")}, {QStringLiteral("openai")});
        rig.settings.edit([](AppSettings &draft) {
            draft.speech.language = QStringLiteral("de");
            draft.speech.services.choice(QStringLiteral("claude")).language = QStringLiteral("fr");
            return true;
        });
        FakeSpeechTranscriber *codex = rig.speech[QStringLiteral("codex")];
        codex->onStartAttempt = [codex] {
            codex->emitFailure(QStringLiteral("refused"), false, SpeechPhase::Connect, Network);
        };
        rig.listen();
        rig.speech[QStringLiteral("claude")]->emitFinalText(QStringLiteral("bonjour"));
        rig.session->stopListening();
        FakeRefiner *openai = rig.refiners[QStringLiteral("openai")];
        QTRY_COMPARE(openai->refineCalls, 1);
        QCOMPARE(openai->lastContext.spokenLanguage, QStringLiteral("fr"));
    }

    // When the chain runs out after a fallback kept words, refinement is
    // still told the language that fallback heard them in.
    void refinementGetsTheKeptWordsLanguageOnceTheChainRunsOut()
    {
        ChainRig rig({QStringLiteral("codex"), QStringLiteral("claude"), QStringLiteral("endpoint")},
                     {QStringLiteral("openai")});
        rig.settings.edit([](AppSettings &draft) {
            draft.speech.language = QStringLiteral("de");
            draft.speech.services.choice(QStringLiteral("claude")).language = QStringLiteral("fr");
            return true;
        });
        rig.speech[QStringLiteral("codex")]->prepareFailure = ProviderFailure{Network, QStringLiteral("refused")};
        rig.speech[QStringLiteral("endpoint")]->prepareFailure = ProviderFailure{Network, QStringLiteral("refused")};
        rig.listen();
        rig.speech[QStringLiteral("claude")]->emitFinalText(QStringLiteral("bonjour"));
        rig.speech[QStringLiteral("claude")]->emitFailure(QStringLiteral("gone"), false, SpeechPhase::Streaming, Network);
        FakeRefiner *openai = rig.refiners[QStringLiteral("openai")];
        QTRY_COMPARE(openai->refineCalls, 1);
        QCOMPARE(openai->lastRawTranscript, QStringLiteral("bonjour"));
        QCOMPARE(openai->lastContext.spokenLanguage, QStringLiteral("fr"));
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

    // Guarded right after startAttempt(): a provider failing inside it never
    // gets the microphone, and the next one opens it.
    void aProviderFailingInsideStartAttemptNeverOpensTheMicrophoneForIt()
    {
        ChainRig rig({QStringLiteral("codex"), QStringLiteral("local")});
        FakeSpeechTranscriber *codex = rig.speech[QStringLiteral("codex")];
        FakeSpeechTranscriber *local = rig.speech[QStringLiteral("local")];
        codex->onStartAttempt = [codex] { codex->emitFailure(QStringLiteral("refused"), false, SpeechPhase::Connect, Network); };
        rig.audio.onStart = [&rig, local] {
            QCOMPARE(local->startCalls, 1);
            ++rig.microphoneStarts;
        };
        rig.listen();
        QCOMPARE(codex->cancelledAttempts, QList<quint64>{codex->currentAttemptId});
        QCOMPARE(rig.microphoneStarts, 1);
    }

    // The primary failing while the microphone starts (its start spins an
    // event loop): the next provider opens only its attempt there, gets the
    // audio heard while it prepared, and the one start goes on to Listening.
    void aProviderFailingWhileTheMicrophoneStartsHandsOverToOneCapture()
    {
        ChainRig rig({QStringLiteral("codex"), QStringLiteral("local")});
        FakeSpeechTranscriber *codex = rig.speech[QStringLiteral("codex")];
        FakeSpeechTranscriber *local = rig.speech[QStringLiteral("local")];
        local->backgroundPrepare = true;
        local->backgroundPrepareDelayMs = 50;
        rig.audio.onStart = [&rig, codex, local] {
            ++rig.microphoneStarts;
            if (rig.microphoneStarts > 1) {
                return;
            }
            rig.audio.pushAudio("a");
            codex->emitFailure(QStringLiteral("refused"), false, SpeechPhase::Connect, Network);
            rig.audio.pushAudio("b");
            QTRY_COMPARE(local->startCalls, 1);
            rig.audio.pushAudio("c");
        };
        rig.listen();
        QCOMPARE(rig.microphoneStarts, 1);
        QVERIFY(rig.audio.active);
        QCOMPARE(codex->audioChunks, QList<QByteArray>{"a"});
        QCOMPARE(local->audioChunks, (QList<QByteArray>{"b", "c"}));
        rig.audio.pushAudio("d");
        QCOMPARE(local->audioChunks, (QList<QByteArray>{"b", "c", "d"}));
    }

    // The microphone refusing to start while the next provider still
    // prepares ends the start with the microphone's error: that provider
    // failing afterwards reports nothing more.
    void aMicrophoneRefusedWhileTheNextProviderPreparesKeepsItsError()
    {
        // The fallback's preparation is under way when the microphone
        // refuses, and only ends once the start has failed. Declared before
        // the rig, so they outlive the worker the rig waits for.
        QSemaphore preparing;
        std::atomic_bool prepareStarted = false;
        ChainRig rig({QStringLiteral("codex"), QStringLiteral("local")});
        // A check failing midway must not leave the worker waiting.
        const auto unblock = qScopeGuard([&preparing] { preparing.release(); });
        FakeSpeechTranscriber *codex = rig.speech[QStringLiteral("codex")];
        FakeSpeechTranscriber *local = rig.speech[QStringLiteral("local")];
        local->backgroundPrepare = true;
        local->prepareFailure = ProviderFailure{Network, QStringLiteral("offline")};
        local->duringBackgroundPrepare = [&preparing, &prepareStarted] {
            prepareStarted = true;
            preparing.acquire();
        };
        rig.audio.onStart = [&rig, codex, &prepareStarted] {
            codex->emitFailure(QStringLiteral("refused"), false, SpeechPhase::Connect, Network);
            QTRY_VERIFY(prepareStarted.load());
            rig.audio.startResult = false;
        };
        QSignalSpy states(rig.session.get(), &DictationSession::stateChanged);
        rig.session->startListening();
        QTRY_COMPARE(rig.session->state(), DictationState::Error);
        const QString microphoneError = rig.session->lastMessage();
        const qsizetype stateChanges = states.count();
        preparing.release();
        // Its result would reach the session as the worker's thread ends,
        // just after the job.
        QTRY_COMPARE(local->backgroundPreparesFinished(), 1);
        QTest::qWait(100);
        QCOMPARE(local->prepareCalls, 0);
        QCOMPARE(states.count(), stateChanges);
        QCOMPARE(rig.session->lastMessage(), microphoneError);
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

    // With no fallback, the start fails at once, and offers no settings page:
    // none would bring the internet back.
    void anOnlyProviderOfflineFailsWithoutASettingsFix()
    {
        ChainRig rig({QStringLiteral("codex")});
        rig.session->setReachability(Reachability::Offline);
        QSignalSpy errors(rig.session.get(), &DictationSession::popupErrorRequested);
        rig.session->startListening();
        QTRY_COMPARE(rig.session->state(), DictationState::Error);
        QCOMPARE(errors.last().at(0).toString(), QStringLiteral("No internet connection"));
        QCOMPARE(errors.last().at(1).value<PopupErrorAction>().fix, ErrorFix::None);
        QCOMPARE(rig.speech[QStringLiteral("codex")]->prepareCalls, 0);
        QCOMPARE(rig.microphoneStarts, 0);
    }

    // A stream that closed while paused reopens on the same provider, but
    // not offline: the next provider takes the words heard since resuming.
    void aStreamClosingWhilePausedOfflineHandsOver()
    {
        ChainRig rig({QStringLiteral("codex"), QStringLiteral("local")});
        FakeSpeechTranscriber *codex = rig.speech[QStringLiteral("codex")];
        FakeSpeechTranscriber *local = rig.speech[QStringLiteral("local")];
        codex->autoCompleteOnFinish = false;
        rig.listen();
        QVERIFY(pauseAndWait(*rig.session));
        rig.session->resume();
        rig.audio.pushAudio("x");
        rig.session->setReachability(Reachability::Offline);
        codex->emitFailure(QStringLiteral("closed"), true, SpeechPhase::Streaming, Network);
        QCOMPARE(codex->startCalls, 1);
        QCOMPARE(local->audioChunks, QList<QByteArray>{"x"});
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

    // Audio heard while the next provider prepares waits in the session and
    // goes to it once, in order; what the failed provider got is never sent
    // again (rule A7).
    void audioHeardWhileTheNextProviderPreparesGoesToItOnce()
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
        QCOMPARE(local->audioChunks, (QList<QByteArray>{"b", "c", "d"}));
    }

    // The session holds no more than the connect budget's worth of audio,
    // ten seconds, for a provider still preparing: past it the speech ends
    // with what was heard, the provider is passed over, and the warning says
    // it took too long.
    void aProviderPreparingPastTheConnectBudgetEndsTheSpeech()
    {
        ChainRig rig({QStringLiteral("codex"), QStringLiteral("local")});
        FakeSpeechTranscriber *codex = rig.speech[QStringLiteral("codex")];
        FakeSpeechTranscriber *local = rig.speech[QStringLiteral("local")];
        local->backgroundPrepare = true;
        local->backgroundPrepareDelayMs = 300;
        QSignalSpy outcome(rig.session.get(), &DictationSession::popupMessageRequested);
        rig.listen();
        codex->emitFinalText(QStringLiteral("said"));
        codex->emitFailure(QStringLiteral("refused"), false, SpeechPhase::Connect, Network);
        const QByteArray second(16000 * 2, '\0');
        for (int seconds = 0; seconds < 10; ++seconds) {
            rig.audio.pushAudio(second);
        }
        QCOMPARE(rig.session->state(), DictationState::Listening);
        rig.audio.pushAudio(second);
        QTRY_COMPARE(outcome.size(), 1);
        QCOMPARE(rig.delivery.lastText, QStringLiteral("said"));
        QCOMPARE(outcome.first().at(0).toString(),
                 QStringLiteral("Used raw transcript • Sent to the app • ChatGPT Codex couldn't be reached and Local Model "
                                "didn't answer. • Part of the dictation may be missing. A speech service took too long "
                                "to start."));
        QTest::qWait(400);
        QCOMPARE(local->startCalls, 0);
    }

    // Audio past the budget during the stop's post-roll is dropped, and the
    // paused attempt still finishing is waited for, not cancelled: nothing
    // is delivered while it may still return words. When it then times out,
    // the fallback takes what is held, and the words are delivered once.
    void aPausedAttemptTimingOutAfterThePostRollOverflowHandsOver()
    {
        ChainRig rig({QStringLiteral("codex"), QStringLiteral("local")});
        FakeSpeechTranscriber *codex = rig.speech[QStringLiteral("codex")];
        FakeSpeechTranscriber *local = rig.speech[QStringLiteral("local")];
        rig.listen();
        codex->emitFinalText(QStringLiteral("said"));
        codex->autoCompleteOnFinish = false;
        QVERIFY(pauseAndWait(*rig.session));
        rig.session->resume();
        const QByteArray second(16000 * 2, '\0');
        // Exactly the budget, then the post-roll goes past it.
        for (int seconds = 0; seconds < 10; ++seconds) {
            rig.audio.pushAudio(second);
        }
        rig.audio.onStop = [&] { rig.audio.pushAudio(second); };
        rig.session->stopListening();
        QCOMPARE(rig.session->state(), DictationState::Stopping);
        QTest::qWait(50);
        QCOMPARE(rig.delivery.calls, 0);
        QVERIFY(codex->cancelledAttempts.isEmpty());

        codex->emitFailure(QStringLiteral("timed out"), true, SpeechPhase::Finalize, ProviderFailureKind::Timeout);
        QTRY_COMPARE(rig.delivery.calls, 1);
        QCOMPARE(rig.delivery.lastText, QStringLiteral("said"));
        QCOMPARE(local->audioChunks, QList<QByteArray>(10, second));
        QTest::qWait(50);
        QCOMPARE(rig.delivery.calls, 1);
    }

    // Once audio went past the budget, what follows stays dropped, even when
    // the paused attempt then fails and the next provider is awaited.
    void audioPastTheBudgetStaysDroppedWhenThePausedAttemptFails()
    {
        ChainRig rig({QStringLiteral("codex"), QStringLiteral("local")});
        FakeSpeechTranscriber *codex = rig.speech[QStringLiteral("codex")];
        FakeSpeechTranscriber *local = rig.speech[QStringLiteral("local")];
        local->backgroundPrepare = true;
        local->backgroundPrepareDelayMs = 100;
        rig.listen();
        codex->emitFinalText(QStringLiteral("said"));
        codex->autoCompleteOnFinish = false;
        QVERIFY(pauseAndWait(*rig.session));
        rig.session->resume();
        const QByteArray second(16000 * 2, '\0');
        for (int seconds = 0; seconds < 10; ++seconds) {
            rig.audio.pushAudio(second);
        }
        rig.audio.onStop = [&] {
            rig.audio.pushAudio(second);
            codex->emitFailure(QStringLiteral("timed out"), true, SpeechPhase::Finalize, ProviderFailureKind::Timeout);
            rig.audio.pushAudio(QByteArray(320, '\0'));
        };
        rig.session->stopListening();
        QTRY_COMPARE(rig.delivery.calls, 1);
        QCOMPARE(local->audioChunks, QList<QByteArray>(10, second));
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

    // A provider failing to finish a paused attempt makes way for the next
    // without opening the microphone; the next attempt opens on resume, and
    // the paused one was told to finish once.
    void aProviderFailingWhilePausedHandsOverWithoutTheMicrophone()
    {
        ChainRig rig({QStringLiteral("codex"), QStringLiteral("local")});
        FakeSpeechTranscriber *codex = rig.speech[QStringLiteral("codex")];
        FakeSpeechTranscriber *local = rig.speech[QStringLiteral("local")];
        codex->autoCompleteOnFinish = false;
        rig.listen();
        rig.audio.pushAudio("before pause");
        codex->emitFinalText(QStringLiteral("before"));
        QVERIFY(pauseAndWait(*rig.session));
        codex->emitFailure(QStringLiteral("expired"), false, SpeechPhase::Finalize,
                           ProviderFailureKind::Authentication);
        QCOMPARE(rig.session->state(), DictationState::Paused);
        QCOMPARE(local->startCalls, 0);
        QCOMPARE(rig.microphoneStarts, 1);
        rig.session->resume();
        QCOMPARE(local->startCalls, 1);
        QTRY_COMPARE(rig.microphoneStarts, 2);
        rig.audio.pushAudio("after resume");
        // What the failed provider heard before the pause is never sent again.
        QCOMPARE(local->audioChunks, QList<QByteArray>{"after resume"});
        local->emitFinalText(QStringLiteral("after"));
        rig.session->stopListening();
        QTRY_COMPARE(rig.delivery.calls, 1);
        QCOMPARE(rig.delivery.lastText, QStringLiteral("before after"));
        QCOMPARE(codex->stopCalls, 1);
    }

    // Audio heard after a quick resume, while the paused attempt still
    // finishes, goes to the next provider when that attempt fails.
    void wordsHeardAfterAQuickResumeGoToTheNextProvider()
    {
        ChainRig rig({QStringLiteral("codex"), QStringLiteral("local")});
        FakeSpeechTranscriber *codex = rig.speech[QStringLiteral("codex")];
        FakeSpeechTranscriber *local = rig.speech[QStringLiteral("local")];
        codex->autoCompleteOnFinish = false;
        rig.listen();
        QVERIFY(pauseAndWait(*rig.session));
        rig.session->resume();
        rig.audio.pushAudio("x");
        codex->emitFailure(QStringLiteral("refused"), false, SpeechPhase::Finalize, Network);
        QCOMPARE(local->audioChunks, QList<QByteArray>{"x"});
        QVERIFY(codex->audioChunks.isEmpty());
        QCOMPARE(codex->stopCalls, 1);
        QCOMPARE(local->stopCalls, 0);
    }

    // The known limit: a provider failing after stop already had all the
    // audio, so no other provider is tried and the words that arrived are
    // refined, with today's warning.
    void aProviderFailingAtStopNeverHandsOver()
    {
        ChainRig rig({QStringLiteral("endpoint"), QStringLiteral("local")});
        FakeSpeechTranscriber *endpoint = rig.speech[QStringLiteral("endpoint")];
        endpoint->autoCompleteOnFinish = false;
        rig.listen();
        endpoint->emitFinalText(QStringLiteral("kept"));
        rig.session->stopListening();
        endpoint->emitFailure(QStringLiteral("upload failed"), false, SpeechPhase::Finalize,
                              ProviderFailureKind::Server);
        QTRY_COMPARE(rig.delivery.calls, 1);
        QCOMPARE(rig.delivery.lastText, QStringLiteral("kept"));
        QCOMPARE(rig.speech[QStringLiteral("local")]->prepareCalls, 0);
        QTRY_COMPARE(rig.delivery.answers, 1);
        QVERIFY(rig.session->lastMessage().contains(QStringLiteral("Part of the dictation may be missing")));
    }

    // Paused while the next provider prepares: when it is ready, the words
    // heard before the pause go to it once and it is told to finish, without
    // the microphone; resume opens the next attempt.
    void pauseWhileTheNextProviderPreparesSendsItTheWordsOnce()
    {
        ChainRig rig({QStringLiteral("codex"), QStringLiteral("local")});
        FakeSpeechTranscriber *codex = rig.speech[QStringLiteral("codex")];
        FakeSpeechTranscriber *local = rig.speech[QStringLiteral("local")];
        local->backgroundPrepare = true;
        local->backgroundPrepareDelayMs = 100;
        local->autoCompleteOnFinish = false;
        rig.listen();
        codex->emitFailure(QStringLiteral("refused"), false, SpeechPhase::Connect, Network);
        rig.audio.pushAudio("w");
        QVERIFY(pauseAndWait(*rig.session));
        QCOMPARE(rig.session->state(), DictationState::Paused);
        QTRY_COMPARE(local->startCalls, 1);
        QCOMPARE(local->audioChunks, QList<QByteArray>{"w"});
        QCOMPARE(local->stopCalls, 1);
        QCOMPARE(rig.microphoneStarts, 1);
        local->emitCompletion();
        rig.session->resume();
        QCOMPARE(local->startCalls, 2);
        QTRY_COMPARE(rig.microphoneStarts, 2);
    }

    // A provider failing inside the microphone's stop for a pause: the next
    // one opens its attempt there and takes the rest of the post-roll, and is
    // the attempt the pause finishes.
    void aHandOverInsideThePausesMicrophoneStopTakesThePostRoll()
    {
        ChainRig rig({QStringLiteral("codex"), QStringLiteral("local")});
        FakeSpeechTranscriber *codex = rig.speech[QStringLiteral("codex")];
        FakeSpeechTranscriber *local = rig.speech[QStringLiteral("local")];
        local->autoCompleteOnFinish = false;
        rig.listen();
        rig.audio.onStop = [&rig, codex] {
            rig.audio.onStop = nullptr;
            rig.audio.pushAudio("tail one");
            codex->emitFailure(QStringLiteral("refused"), false, SpeechPhase::Streaming, Network);
            rig.audio.pushAudio("tail two");
        };
        QVERIFY(pauseAndWait(*rig.session));
        QCOMPARE(rig.session->state(), DictationState::Paused);
        QCOMPARE(codex->audioChunks, QList<QByteArray>{"tail one"});
        QCOMPARE(local->audioChunks, QList<QByteArray>{"tail two"});
        QCOMPARE(local->stopCalls, 1);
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

    // A provider dropping mid-dictation: the note says words may be missing,
    // in place of the speech warning, and both providers ran.
    void aSwitchMidDictationSaysWordsMayBeMissing()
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
                 QStringLiteral("Sent to the app • ChatGPT Codex dropped, so Local Model finished. A few words may be missing."));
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
        rig.session->startListening();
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
        QSignalSpy outcome(rig.session.get(), &DictationSession::popupMessageRequested);
        rig.listen();
        codex->emitFinalText(QStringLiteral("said"));
        codex->emitFailure(QStringLiteral("refused"), false, SpeechPhase::Streaming, Network);
        QCOMPARE(local->startCalls, 1);
        local->emitFailure(QStringLiteral("model failed to load"), false, SpeechPhase::Load, ProviderFailureKind::Unavailable);
        QTRY_COMPARE(outcome.size(), 1);
        QCOMPARE(rig.delivery.lastText, QStringLiteral("said"));
        QCOMPARE(outcome.first().at(0).toString(),
                 QStringLiteral("Used raw transcript • Sent to the app • Part of the dictation may be missing. The "
                                "connection dropped."));
    }

    // A provider that never connected, though the microphone was already
    // open, couldn't be reached rather than dropped; what it was sent is
    // lost all the same (rule A7).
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
                 QStringLiteral("Sent to the app • Transcribed with Local Model. ChatGPT Codex couldn't be reached. A few "
                                "words may be missing."));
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
        rig.audio.emitFailure(QStringLiteral("The microphone was disconnected"));
        QTRY_COMPARE(outcome.size(), 1);
        QCOMPARE(rig.delivery.lastText, refines ? QStringLiteral("Spoken words.") : QStringLiteral("spoken words"));
        QTEST(outcome.first().at(0).toString(), "message");
        QTEST(int(outcome.first().at(1).value<PopupOutcome>()), "outcome");
        QCOMPARE(rig.speech[QStringLiteral("local")]->prepareCalls, 0);
    }

    // A cancel or stop as a refiner is passed over, from the emptied
    // preview, ends refinement there: the fallback is never prepared or
    // asked, and no error follows. A stop delivers what was heard.
    void aCancelOrStopAsARefinerIsPassedOverPreparesNoFallback_data()
    {
        QTest::addColumn<bool>("failsToAnswer");
        QTest::addColumn<bool>("stops");
        QTest::newRow("fails to prepare") << false << false;
        QTest::newRow("fails to answer") << true << false;
        QTest::newRow("stopped as it fails to answer") << true << true;
    }

    void aCancelOrStopAsARefinerIsPassedOverPreparesNoFallback()
    {
        QFETCH(bool, failsToAnswer);
        QFETCH(bool, stops);
        ChainRig rig({QStringLiteral("local")}, {QStringLiteral("openai"), QStringLiteral("endpoint")});
        FakeRefiner *primary = rig.refiners[QStringLiteral("openai")];
        FakeRefiner *fallback = rig.refiners[QStringLiteral("endpoint")];
        if (!failsToAnswer) {
            primary->prepareFailure = ProviderFailure{Network, QStringLiteral("offline")};
        }
        rig.listen();
        bool ended = false;
        connect(rig.session.get(), &DictationSession::popupRefinementPreviewChanged, rig.session.get(), [&] {
            if (!std::exchange(ended, true)) {
                stops ? rig.session->stopListening() : rig.session->cancel();
            }
        });
        QSignalSpy states(rig.session.get(), &DictationSession::stateChanged);
        rig.speech[QStringLiteral("local")]->emitFinalText(QStringLiteral("spoken words"));
        rig.session->stopListening();
        if (failsToAnswer) {
            QTRY_COMPARE(primary->refineCalls, 1);
            primary->emitFailure(QStringLiteral("offline"), Network);
        }
        // Refinement begins once the microphone has stopped.
        QTRY_VERIFY(!rig.audio.active);
        QTest::qWait(100);

        QVERIFY(ended);
        QCOMPARE(rig.session->state(), stops ? DictationState::Delivering : DictationState::Idle);
        for (const QList<QVariant> &state : std::as_const(states)) {
            QVERIFY(state.first().value<DictationState>() != DictationState::Error);
        }
        QCOMPARE(fallback->prepareCalls, 0);
        QCOMPARE(fallback->refineCalls, 0);
        QCOMPARE(rig.delivery.calls, stops ? 1 : 0);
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
        for (const QString id : {QStringLiteral("claude"), QStringLiteral("codex")}) {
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

int runDictationSessionFallbacksTests(int argc, char **argv)
{
    DictationSessionFallbacksTests tests;
    return runTestSuite(&tests, argc, argv);
}

#include "test_dictation_session_fallbacks.moc"
