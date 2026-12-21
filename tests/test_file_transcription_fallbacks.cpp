#include "common/test_suites.h"
#include "common/transcription_fixtures.h"

#include "providers/SpeechChain.h"

#include <QSignalSpy>

using namespace speecher;
using namespace speecher::test;

// Which speech service and refiner take a file when the first cannot.
class FileTranscriptionFallbackTests : public TranscriptionSuite {
    Q_OBJECT

private slots:
    void init()
    {
        resetProviders();
    }

    // Each file walks the speech chain from the page's provider: one that
    // can't prepare, or fails before any audio went to it, hands the file to
    // the next saved fallback; the page's provider is not repeated.
    void aFileStartsOnTheNextProviderBeforeAnyAudioIsSent_data()
    {
        QTest::addColumn<bool>("failsInsideStartAttempt");
        QTest::newRow("preparation fails") << false;
        QTest::newRow("fails before audio") << true;
    }

    void aFileStartsOnTheNextProviderBeforeAnyAudioIsSent()
    {
        QFETCH(bool, failsInsideStartAttempt);
        QList<FakeSpeechTranscriber *> codex;
        m_registry->registerSpeechProvider({QStringLiteral("codex"), QStringLiteral("ChatGPT Codex")},
                                           [&codex, failsInsideStartAttempt](QObject *parent) {
                                               auto *speech = new FakeSpeechTranscriber(parent);
                                               if (failsInsideStartAttempt) {
                                                   speech->onStartAttempt = [speech] {
                                                       speech->emitFailure(QStringLiteral("refused"), false,
                                                                           SpeechPhase::Connect,
                                                                           ProviderFailureKind::Network);
                                                   };
                                               } else {
                                                   speech->prepareFailure =
                                                       ProviderFailure{ProviderFailureKind::Network,
                                                                       QStringLiteral("offline")};
                                               }
                                               codex.append(speech);
                                               return speech;
                                           });
        const QString first = m_dir.filePath(QStringLiteral("first.wav"));
        const QString second = m_dir.filePath(QStringLiteral("second.wav"));
        writeWav(first);
        writeWav(second);
        SettingsStore settings;
        settings.edit([](AppSettings &draft) {
            draft.speech.services.order = {QStringLiteral("endpoint"), QStringLiteral("codex"), QStringLiteral("claude")};
            return true;
        });
        FileTranscriptionSession session(&settings, m_registry.get());
        QSignalSpy finished(&session, &FileTranscriptionSession::batchFinished);
        RunOverrides options = speechOnly(QStringLiteral("codex"));

        QVERIFY(session.start({first, second}, options));
        QTRY_COMPARE_WITH_TIMEOUT(finished.count(), 1, 10000);

        const auto results = finished.first().first().value<QList<TranscribeFileResult>>();
        QCOMPARE(results.size(), 2);
        for (const TranscribeFileResult &result : results) {
            QVERIFY2(result.error.isEmpty(), qPrintable(result.error));
            QVERIFY(result.raw.startsWith(QStringLiteral("heard ")));
        }
        QCOMPARE(codex.size(), 2);
        QCOMPARE(m_script.attempts, 2);
        QVERIFY(qAbs(m_script.bytes - 2 * 16000) <= 16);
    }

    // Once audio went to a provider the file stays with it: a failure then
    // fails the file, and no fallback hears the audio again.
    void aFileNeverChangesProviderOnceAudioWasSent()
    {
        FakeSpeechTranscriber *codex = nullptr;
        m_registry->registerSpeechProvider({QStringLiteral("codex"), QStringLiteral("ChatGPT Codex")},
                                           [&codex](QObject *parent) {
                                               codex = new FakeSpeechTranscriber(parent);
                                               codex->autoCompleteOnFinish = false;
                                               return codex;
                                           });
        const QString audio = m_dir.filePath(QStringLiteral("memo.wav"));
        writeWav(audio);
        SettingsStore settings;
        settings.edit([](AppSettings &draft) {
            draft.speech.services.order = {QStringLiteral("codex"), QStringLiteral("claude")};
            return true;
        });
        FileTranscriptionSession session(&settings, m_registry.get());
        QSignalSpy finished(&session, &FileTranscriptionSession::batchFinished);
        RunOverrides options = speechOnly(QStringLiteral("codex"));

        QVERIFY(session.start({audio}, options));
        QTRY_VERIFY_WITH_TIMEOUT(codex && !codex->audioChunks.isEmpty(), 10000);
        codex->emitFailure(QStringLiteral("dropped"), false, SpeechPhase::Streaming, ProviderFailureKind::Network);
        QTRY_COMPARE_WITH_TIMEOUT(finished.count(), 1, 10000);

        const auto results = finished.first().first().value<QList<TranscribeFileResult>>();
        QCOMPARE(results.first().error, QStringLiteral("No speech service is available. ChatGPT Codex dropped."));
        QCOMPARE(m_script.attempts, 0);
    }

    // A provider that returned the file's text reached its service, even
    // without a stream to connect: a failure after it never hands the file
    // to a fallback.
    void aFileStaysWithAProviderThatReturnedItsText()
    {
        FakeSpeechTranscriber *codex = nullptr;
        m_registry->registerSpeechProvider({QStringLiteral("codex"), QStringLiteral("ChatGPT Codex")},
                                           [&codex](QObject *parent) {
                                               codex = new FakeSpeechTranscriber(parent);
                                               codex->autoCompleteOnFinish = false;
                                               return codex;
                                           });
        const QString audio = m_dir.filePath(QStringLiteral("memo.wav"));
        writeWav(audio);
        SettingsStore settings;
        settings.edit([](AppSettings &draft) {
            draft.speech.services.order = {QStringLiteral("codex"), QStringLiteral("claude")};
            return true;
        });
        FileTranscriptionSession session(&settings, m_registry.get());
        QSignalSpy finished(&session, &FileTranscriptionSession::batchFinished);
        RunOverrides options = speechOnly(QStringLiteral("codex"));

        QVERIFY(session.start({audio}, options));
        QTRY_VERIFY_WITH_TIMEOUT(codex && !codex->audioChunks.isEmpty(), 10000);
        codex->emitAttemptText(QStringLiteral("the words"));
        codex->emitFailure(QStringLiteral("offline"), false, SpeechPhase::Connect, ProviderFailureKind::Network);
        QTRY_COMPARE_WITH_TIMEOUT(finished.count(), 1, 10000);

        QCOMPARE(m_script.attempts, 0);
    }

    // A provider that never connected only buffered what it was sent: the
    // next one starts the file over, from its first chunk.
    void aFileThatNeverConnectedStartsOverOnTheNextProvider()
    {
        FakeSpeechTranscriber *codex = nullptr;
        m_registry->registerSpeechProvider({QStringLiteral("codex"), QStringLiteral("ChatGPT Codex")},
                                           [&codex](QObject *parent) {
                                               codex = new FakeSpeechTranscriber(parent);
                                               codex->autoCompleteOnFinish = false;
                                               return codex;
                                           });
        const QString audio = m_dir.filePath(QStringLiteral("memo.wav"));
        writeWav(audio);
        SettingsStore settings;
        settings.edit([](AppSettings &draft) {
            draft.speech.services.order = {QStringLiteral("codex"), QStringLiteral("claude")};
            return true;
        });
        FileTranscriptionSession session(&settings, m_registry.get());
        QSignalSpy finished(&session, &FileTranscriptionSession::batchFinished);
        RunOverrides options = speechOnly(QStringLiteral("codex"));

        QVERIFY(session.start({audio}, options));
        QTRY_VERIFY_WITH_TIMEOUT(codex && !codex->audioChunks.isEmpty(), 10000);
        codex->emitFailure(QStringLiteral("offline"), false, SpeechPhase::Connect, ProviderFailureKind::Network);
        QTRY_COMPARE_WITH_TIMEOUT(finished.count(), 1, 10000);

        const TranscribeFileResult result = finished.first().first().value<QList<TranscribeFileResult>>().first();
        QVERIFY2(result.error.isEmpty(), qPrintable(result.error));
        QCOMPARE(m_script.attempts, 1);
        QVERIFY(qAbs(m_script.bytes - 16000) <= 8);
        QCOMPARE(result.raw, QStringLiteral("heard %1").arg(m_script.bytes));
    }

    // A provider that ends its first stream before any audio went to it
    // turned the file away: the next one takes the file from its start.
    void aStreamEndingBeforeAnyAudioHandsTheFileOver()
    {
        // Read as the file lets the provider go: it is deleted after.
        int codexStarts = -1;
        qsizetype codexChunks = -1;
        m_registry->registerSpeechProvider({QStringLiteral("codex"), QStringLiteral("ChatGPT Codex")},
                                           [&codexStarts, &codexChunks](QObject *parent) {
                                               auto *codex = new FakeSpeechTranscriber(parent);
                                               codex->onStartAttempt = [codex] { codex->emitCompletion(); };
                                               codex->onCancelAttempt = [codex, &codexStarts, &codexChunks](quint64) {
                                                   codexStarts = codex->startCalls;
                                                   codexChunks = codex->audioChunks.size();
                                               };
                                               return codex;
                                           });
        const QString audio = m_dir.filePath(QStringLiteral("memo.wav"));
        writeWav(audio);
        SettingsStore settings;
        settings.edit([](AppSettings &draft) {
            draft.speech.services.order = {QStringLiteral("codex"), QStringLiteral("claude")};
            return true;
        });
        FileTranscriptionSession session(&settings, m_registry.get());
        QSignalSpy finished(&session, &FileTranscriptionSession::batchFinished);
        RunOverrides options = speechOnly(QStringLiteral("codex"));

        QVERIFY(session.start({audio}, options));
        QTRY_COMPARE_WITH_TIMEOUT(finished.count(), 1, 10000);

        const TranscribeFileResult result = finished.first().first().value<QList<TranscribeFileResult>>().first();
        QVERIFY2(result.error.isEmpty(), qPrintable(result.error));
        QCOMPARE(codexStarts, 1);
        QCOMPARE(codexChunks, 0);
        QCOMPARE(m_script.attempts, 1);
        QCOMPARE(result.raw, QStringLiteral("heard %1").arg(m_script.bytes));
    }

    // The last provider failing once it started is named with the others.
    void theLastProviderFailingAfterItStartedIsNamed()
    {
        const auto failingInsideStartAttempt = [](const QString &message, ProviderFailureKind kind) {
            return [message, kind](QObject *parent) {
                auto *speech = new FakeSpeechTranscriber(parent);
                speech->onStartAttempt = [speech, message, kind] {
                    speech->emitFailure(message, false, SpeechPhase::Connect, kind);
                };
                return speech;
            };
        };
        m_registry->registerSpeechProvider({QStringLiteral("codex"), QStringLiteral("ChatGPT Codex")},
                                           failingInsideStartAttempt(QStringLiteral("offline"),
                                                                     ProviderFailureKind::Network));
        m_registry->registerSpeechProvider({QStringLiteral("endpoint"), QStringLiteral("Custom Endpoint")},
                                           failingInsideStartAttempt(QStringLiteral("502"),
                                                                     ProviderFailureKind::Server));
        const QString audio = m_dir.filePath(QStringLiteral("memo.wav"));
        writeWav(audio);
        SettingsStore settings;
        settings.edit([](AppSettings &draft) {
            draft.speech.services.order = {QStringLiteral("codex"), QStringLiteral("endpoint")};
            return true;
        });
        FileTranscriptionSession session(&settings, m_registry.get());
        QSignalSpy finished(&session, &FileTranscriptionSession::batchFinished);
        RunOverrides options = speechOnly(QStringLiteral("codex"));

        QVERIFY(session.start({audio}, options));
        QTRY_COMPARE_WITH_TIMEOUT(finished.count(), 1, 10000);

        QCOMPARE(finished.first().first().value<QList<TranscribeFileResult>>().first().error,
                 QStringLiteral("No speech service is available. ChatGPT Codex couldn't be reached and Custom "
                                "Endpoint had a server error."));
    }

    // What the microphone hears while a provider prepares waits for it. One
    // that never connected hands all of it, and what came meanwhile, to the
    // next; once the microphone stops, nothing more is taken.
    void listeningSendsEverythingHeardToTheProviderThatConnects()
    {
        FakeSpeechTranscriber *codex = nullptr;
        m_registry->registerSpeechProvider({QStringLiteral("codex"), QStringLiteral("ChatGPT Codex")},
                                           [&codex](QObject *parent) {
                                               codex = new FakeSpeechTranscriber(parent);
                                               codex->autoCompleteOnFinish = false;
                                               return codex;
                                           });
        SettingsStore settings;
        settings.edit([](AppSettings &draft) {
            draft.speech.services.order = {QStringLiteral("codex"), QStringLiteral("claude")};
            return true;
        });
        FileTranscriptionSession session(&settings, m_registry.get());
        QSignalSpy finished(&session, &FileTranscriptionSession::batchFinished);
        FakeAudioInput microphone;
        microphone.onStart = [&microphone] { microphone.pushAudio(microphoneChunk(8000)); };
        RunOverrides options = speechOnly(QStringLiteral("codex"));

        QVERIFY(session.startListening(&microphone, options));
        QVERIFY(microphone.active);
        // The providers prepare once the microphone has started, and the
        // provider starts once the worker reports, never inside the call.
        QTRY_VERIFY(codex);
        QCOMPARE(codex->startCalls, 0);
        QTRY_VERIFY_WITH_TIMEOUT(!codex->audioChunks.isEmpty(), 10000);
        microphone.pushAudio(microphoneChunk(8000));
        codex->emitFailure(QStringLiteral("offline"), false, SpeechPhase::Connect, ProviderFailureKind::Network);
        microphone.pushAudio(microphoneChunk(8000));
        QTRY_COMPARE_WITH_TIMEOUT(m_script.bytes, 9600, 10000);
        microphone.pushAudio(microphoneChunk(0));
        session.finishListening();
        QTRY_VERIFY(!microphone.active);
        microphone.pushAudio(microphoneChunk(8000));
        QTRY_COMPARE_WITH_TIMEOUT(finished.count(), 1, 10000);

        const TranscribeFileResult result = finished.first().first().value<QList<TranscribeFileResult>>().first();
        QVERIFY2(result.error.isEmpty(), qPrintable(result.error));
        QVERIFY(result.path.isEmpty());
        QVERIFY(result.savedPath.isEmpty());
        QCOMPARE(m_script.attempts, 1);
        QCOMPARE(result.raw, QStringLiteral("heard 12800"));
    }

    void aFallbackListensForItsOwnSpokenLanguage_data()
    {
        QTest::addColumn<QString>("chosen");
        QTest::addColumn<QString>("batchLanguage");
        QTest::addColumn<QString>("expected");
        QTest::newRow("chosen, batch language set") << QStringLiteral("fr") << QStringLiteral("es")
                                                    << QStringLiteral("fr");
        QTest::newRow("none chosen, batch language set") << QString() << QStringLiteral("es") << QStringLiteral("es");
    }

    // A fallback hears the file listening for its own Spoken Language, and
    // refinement is told that language. A batch's language replaces only the
    // Spoken Language, not one chosen for the fallback.
    void aFallbackListensForItsOwnSpokenLanguage()
    {
        QFETCH(QString, chosen);
        QFETCH(QString, batchLanguage);
        QFETCH(QString, expected);
        m_registry->registerSpeechProvider({QStringLiteral("codex"), QStringLiteral("ChatGPT Codex")},
                                           [](QObject *parent) {
                                               auto *speech = new FakeSpeechTranscriber(parent);
                                               speech->prepareFailure =
                                                   ProviderFailure{ProviderFailureKind::Network,
                                                                   QStringLiteral("offline")};
                                               return speech;
                                           });
        const QString audio = m_dir.filePath(QStringLiteral("memo.wav"));
        writeWav(audio);
        SettingsStore settings;
        settings.edit([](AppSettings &draft) {
            draft.speech.services.order = {QStringLiteral("codex"), QStringLiteral("claude")};
            return true;
        });
        if (!chosen.isEmpty()) {
            settings.edit([&](AppSettings &draft) {
                draft.speech.services.choice(QStringLiteral("claude")).language = chosen;
                return true;
            });
        }
        FileTranscriptionSession session(&settings, m_registry.get());
        QSignalSpy finished(&session, &FileTranscriptionSession::batchFinished);
        RunOverrides options = speechOnly(QStringLiteral("codex"));
        options.refinement = ServiceChoice{QStringLiteral("openai")};
        options.cleanupLevel = QStringLiteral("light_cleanup");
        if (!batchLanguage.isEmpty()) {
            options.spokenLanguage = batchLanguage;
        }

        QVERIFY(session.start({audio}, options));
        QTRY_COMPARE_WITH_TIMEOUT(finished.count(), 1, 10000);
        QCOMPARE(m_script.attempts, 1);
        QCOMPARE(m_script.language, expected);
        QCOMPARE(m_refinedLanguage, expected);
    }

    // A refiner that cannot reach its service makes way for the saved
    // fallback, which refines the file.
    void aRefinerThatCannotReachItsServiceHandsTheFileToTheFallback()
    {
        FakeRefiner *primary = nullptr;
        m_registry->registerRefinementProvider({QStringLiteral("openai"), QStringLiteral("Fake")},
                                               [&primary](QObject *parent) {
                                                   primary = new FakeRefiner(parent);
                                                   return primary;
                                               });
        m_registry->registerRefinementProvider({QStringLiteral("local"), QStringLiteral("Local Runner")},
                                               [](QObject *parent) {
                                                   auto *fallback = new FakeRefiner(parent);
                                                   fallback->autoComplete = true;
                                                   fallback->autoCompleteText = QStringLiteral("Tidied.");
                                                   return fallback;
                                               });
        const QString audio = m_dir.filePath(QStringLiteral("memo.wav"));
        writeWav(audio);
        SettingsStore settings;
        settings.edit([](AppSettings &draft) {
            draft.refinement.services.order = {draft.refinement.services.main(), QStringLiteral("local")};
            return true;
        });
        FileTranscriptionSession session(&settings, m_registry.get());
        QSignalSpy finished(&session, &FileTranscriptionSession::batchFinished);
        RunOverrides options = speechOnly();
        options.refinement = ServiceChoice{QStringLiteral("openai")};
        options.cleanupLevel = QStringLiteral("balanced");

        QVERIFY(session.start({audio}, options));
        QTRY_COMPARE_WITH_TIMEOUT(primary ? primary->refineCalls : 0, 1, 10000);
        primary->emitFailure(QStringLiteral("offline"), ProviderFailureKind::Network);
        QTRY_COMPARE_WITH_TIMEOUT(finished.count(), 1, 10000);

        const TranscribeFileResult result = finished.first().first().value<QList<TranscribeFileResult>>().first();
        QCOMPARE(result.refined, QStringLiteral("Tidied."));
        QCOMPARE(result.error, QString());
    }

    // A file no refiner could refine keeps its text as heard, and says why
    // for each refiner tried, whether it failed preparing or refining.
    void aFileNoRefinerRefinedNamesEachOneTried()
    {
        FakeRefiner *primary = nullptr;
        m_registry->registerRefinementProvider({QStringLiteral("openai"), QStringLiteral("Fake")},
                                               [&primary](QObject *parent) {
                                                   primary = new FakeRefiner(parent);
                                                   return primary;
                                               });
        m_registry->registerRefinementProvider({QStringLiteral("local"), QStringLiteral("Local Runner")},
                                               [](QObject *parent) {
                                                   auto *fallback = new FakeRefiner(parent);
                                                   fallback->prepareFailure =
                                                       ProviderFailure{ProviderFailureKind::Unavailable,
                                                                       QStringLiteral("No model is downloaded")};
                                                   return fallback;
                                               });
        const QString audio = m_dir.filePath(QStringLiteral("memo.wav"));
        writeWav(audio);
        SettingsStore settings;
        settings.edit([](AppSettings &draft) {
            draft.refinement.services.order = {draft.refinement.services.main(), QStringLiteral("local")};
            return true;
        });
        FileTranscriptionSession session(&settings, m_registry.get());
        QSignalSpy finished(&session, &FileTranscriptionSession::batchFinished);
        RunOverrides options = speechOnly();
        options.refinement = ServiceChoice{QStringLiteral("openai")};
        options.cleanupLevel = QStringLiteral("balanced");

        QVERIFY(session.start({audio}, options));
        QTRY_COMPARE_WITH_TIMEOUT(primary ? primary->refineCalls : 0, 1, 10000);
        primary->emitFailure(QStringLiteral("offline"), ProviderFailureKind::Network);
        QTRY_COMPARE_WITH_TIMEOUT(finished.count(), 1, 10000);

        const TranscribeFileResult result = finished.first().first().value<QList<TranscribeFileResult>>().first();
        QCOMPARE(result.refined, QStringLiteral("heard 16000"));
        QCOMPARE(result.error,
                 QStringLiteral("Refinement failed: Fake: offline; Local Runner: No model is downloaded"));
    }

    void theRefinerRenewsOnlyToRefine_data()
    {
        QTest::addColumn<bool>("everySpeechProviderFails");
        QTest::newRow("a fallback prepares") << false;
        QTest::newRow("none prepares") << true;
    }

    // The refiner's sign-in renews once, when the transcript is refined,
    // never while the speech providers prepare.
    void theRefinerRenewsOnlyToRefine()
    {
        QFETCH(bool, everySpeechProviderFails);
        if (everySpeechProviderFails) {
            m_registry->registerSpeechProvider({QStringLiteral("claude"), QStringLiteral("Claude Voice")},
                                               [](QObject *parent) {
                                                   auto *speech = new FakeSpeechTranscriber(parent);
                                                   speech->prepareFailure =
                                                       ProviderFailure{ProviderFailureKind::Unavailable,
                                                                       QStringLiteral("signed out")};
                                                   return speech;
                                               });
        }
        FakeRefiner *refiner = nullptr;
        m_registry->registerRefinementProvider({QStringLiteral("openai"), QStringLiteral("Fake")},
                                               [&refiner](QObject *parent) {
                                                   refiner = new FakeRefiner(parent);
                                                   refiner->refreshRequired = true;
                                                   refiner->autoComplete = true;
                                                   return refiner;
                                               });
        m_registry->registerSpeechProvider({QStringLiteral("codex"), QStringLiteral("ChatGPT Codex")},
                                           [](QObject *parent) {
                                               auto *speech = new FakeSpeechTranscriber(parent);
                                               speech->prepareFailure =
                                                   ProviderFailure{ProviderFailureKind::Network,
                                                                   QStringLiteral("offline")};
                                               return speech;
                                           });
        const QString audio = m_dir.filePath(QStringLiteral("memo.wav"));
        writeWav(audio);
        SettingsStore settings;
        settings.edit([](AppSettings &draft) {
            draft.speech.services.order = {QStringLiteral("codex"), QStringLiteral("claude")};
            return true;
        });
        FileTranscriptionSession session(&settings, m_registry.get());
        QSignalSpy finished(&session, &FileTranscriptionSession::batchFinished);
        RunOverrides options = speechOnly(QStringLiteral("codex"));
        options.refinement = ServiceChoice{QStringLiteral("openai")};
        options.cleanupLevel = QStringLiteral("balanced");
        // Read while the file's refiner still exists: it goes once the file is
        // done. A file no speech provider took never makes one.
        int refreshes = -1;
        connect(&session, &FileTranscriptionSession::fileFinished, this,
                [&refiner, &refreshes] { refreshes = refiner ? refiner->refreshRuns() : 0; });

        QVERIFY(session.start({audio}, options));
        QTRY_COMPARE_WITH_TIMEOUT(finished.count(), 1, 10000);
        QCOMPARE(refreshes, everySpeechProviderFails ? 0 : 1);
        QCOMPARE(finished.first().first().value<QList<TranscribeFileResult>>().first().failed(),
                 everySpeechProviderFails);
    }
};

SPEECHER_TEST_SUITE(file_transcription_fallbacks, FileTranscriptionFallbackTests)

#include "test_file_transcription_fallbacks.moc"
