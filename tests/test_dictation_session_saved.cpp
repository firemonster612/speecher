#include "common/test_prelude.h"
#include "common/fake_platform.h"
#include "common/test_doubles.h"
#include "dictation/SessionRecording.h"

#include <QRandomGenerator>
#include <QScopeGuard>
#include <QSqlDatabase>
#include <QSqlQuery>
#include <QStandardPaths>
#ifdef Q_OS_UNIX
#include <csignal>
#include <sys/resource.h>
#endif

using namespace speecher::test;

namespace {

// A session over fakes whose recordings go into a folder of its own.
struct SavedRig {
    explicit SavedRig(HistoryKeep keeps = HistoryKeep::Text)
    {
        settings.raw().clear();
        settings.edit([keeps](AppSettings &draft) {
            draft.speech.services.order = {QStringLiteral("claude")};
            draft.refinement.enabled = false;
            draft.history.keeps = keeps;
            return true;
        });
        registerFakeSpeechProvider(registry, &speech, QStringLiteral("claude"));
        registry.speechProvider(QStringLiteral("claude"));
        session = std::make_unique<DictationSession>(&settings, &audio, &media, &targets, &delivery, &registry);
        session->setHistoryAudioFolder(folder.path());
    }

    // Says seconds of audio, each its own value.
    void dictate(int seconds, float level = 0.5f)
    {
        session->startListening();
        QTRY_COMPARE_WITH_TIMEOUT(session->state(), DictationState::Listening, 250);
        emit audio.levelChanged(level);
        for (int second = 0; second < seconds; ++second) {
            said.append(QByteArray(32000, char(second + 1)));
            audio.pushAudio(said.last());
        }
    }

    int files() const { return int(QDir(folder.path()).entryList(QDir::Files).size()); }

    QTemporaryDir folder;
    SettingsStore settings;
    FakeAudioInput audio;
    FakeMediaController media;
    FakeTargetProvider targets;
    FakeDelivery delivery;
    ProviderRegistry registry;
    FakeSpeechTranscriber *speech = nullptr;
    std::unique_ptr<DictationSession> session;
    QList<QByteArray> said;
};

} // namespace

// What was said outlives everything but its delivery and a cancel nobody
// undid.
class DictationSessionSavedTests : public QObject {
    Q_OBJECT

private slots:
    void aFailedDictationIsSavedAndTranscribedAgain()
    {
        SavedRig rig;
        QSignalSpy started(rig.session->recording(), &SessionRecording::started);
        QSignalSpy saved(rig.session->recording(), &SessionRecording::saved);
        QSignalSpy errors(rig.session.get(), &DictationSession::popupErrorRequested);
        rig.dictate(3);
        QCOMPARE(started.count(), 1);
        QCOMPARE(started.first().first().value<HistoryEntry>().outcome, HistoryOutcome::Unfinished);
        rig.speech->autoCompleteOnFinish = false;
        rig.session->stopListening();
        QTRY_COMPARE(rig.speech->stopCalls, 1);
        rig.speech->emitFailure(QStringLiteral("Out of usage"), false, SpeechPhase::Finalize,
                                ProviderFailureKind::RateLimited);
        QCOMPARE(rig.session->state(), DictationState::Error);
        QCOMPARE(saved.count(), 1);
        QCOMPARE(saved.first().at(1).toString(), QStringLiteral("Out of usage"));
        QVERIFY(errors.first().first().toString().startsWith(QStringLiteral("Saved, not transcribed yet • Out of usage.")));
        QCOMPARE(errors.first().at(1).value<PopupErrorAction>().fix, ErrorFix::TryAgain);
        QVERIFY(errors.first().at(1).value<PopupErrorAction>().saved);
        QCOMPARE(rig.files(), 1);

        rig.speech->audioChunks.clear();
        rig.speech->autoCompleteOnFinish = true;
        rig.speech->onFinishInput = [&rig] { rig.speech->emitFinalText(QStringLiteral("All of it")); };
        rig.session->transcribeAgain();
        QTRY_COMPARE(rig.delivery.answers, 1);
        QCOMPARE(rig.speech->audioChunks, rig.said);
        QCOMPARE(rig.delivery.lastText, QStringLiteral("All of it"));
        QTRY_COMPARE(rig.files(), 0);
    }

    // A microphone too quiet for the level to tell speech from silence.
    void aQuietVoiceIsSavedToo_data()
    {
        QTest::addColumn<QString>("end");
        QTest::newRow("the service fails") << QStringLiteral("failure");
        QTest::newRow("quit with words heard") << QStringLiteral("quit");
        QTest::newRow("cancel with words heard") << QStringLiteral("cancel");
    }

    void aQuietVoiceIsSavedToo()
    {
        QFETCH(QString, end);
        SavedRig rig;
        QSignalSpy saved(rig.session->recording(), &SessionRecording::saved);
        QSignalSpy receipts(rig.session.get(), &DictationSession::popupMessageRequested);
        rig.dictate(2, 0.015f);
        if (end == QStringLiteral("failure")) {
            rig.speech->autoCompleteOnFinish = false;
            rig.session->stopListening();
            QTRY_COMPARE(rig.speech->stopCalls, 1);
            rig.speech->emitFailure(QStringLiteral("Out of usage"), false, SpeechPhase::Finalize,
                                    ProviderFailureKind::RateLimited);
            QCOMPARE(saved.count(), 1);
            return;
        }
        rig.speech->emitFinalText(QStringLiteral("Quiet words"));
        if (end == QStringLiteral("quit")) {
            rig.session->cancelForShutdown();
            QCOMPARE(saved.count(), 1);
        } else {
            rig.session->cancel();
            QCOMPARE(receipts.first().at(2).value<PopupErrorAction>().fix, ErrorFix::Undo);
        }
    }

    // A service that answers there were no words heard only silence.
    void silenceIsNotSaved()
    {
        SavedRig rig;
        QSignalSpy saved(rig.session->recording(), &SessionRecording::saved);
        rig.dictate(1, 0.015f);
        rig.session->stopListening();
        QTRY_COMPARE(rig.session->state(), DictationState::Error);
        QCOMPARE(saved.count(), 0);
        QTRY_COMPARE(rig.files(), 0);
    }

    // The shortcut stops an edit that is being made, as Cancel does.
    void anEditStoppedWhileRefiningCanBeUndone()
    {
        SavedRig rig;
        rig.settings.edit([](AppSettings &draft) {
            draft.refinement.enabled = true;
            draft.refinement.services.order = {QStringLiteral("openai")};
            return true;
        });
        rig.targets.target.selectedText = QStringLiteral("Hello there");
        rig.targets.target.selectionStart = 0;
        rig.targets.target.selectionEnd = 11;
        FakeRefiner *refiner = nullptr;
        registerFakeRefiner(rig.registry, &refiner);
        QSignalSpy receipts(rig.session.get(), &DictationSession::popupMessageRequested);
        rig.dictate(1);
        rig.speech->emitFinalText(QStringLiteral("Make it longer"));
        rig.session->stopListening();
        QTRY_COMPARE(rig.session->state(), DictationState::Refining);
        rig.session->toggle();
        QCOMPARE(rig.session->state(), DictationState::Idle);
        QCOMPARE(receipts.count(), 1);
        QCOMPARE(receipts.first().at(2).value<PopupErrorAction>().fix, ErrorFix::Undo);
    }

    // Its words were heard; it is the edit that failed.
    void anEditThatFailsSaysSo()
    {
        SavedRig rig;
        rig.settings.edit([](AppSettings &draft) {
            draft.refinement.enabled = true;
            draft.refinement.services.order = {QStringLiteral("openai")};
            return true;
        });
        rig.targets.target.selectedText = QStringLiteral("Hello there");
        rig.targets.target.selectionStart = 0;
        rig.targets.target.selectionEnd = 11;
        FakeRefiner *refiner = nullptr;
        registerFakeRefiner(rig.registry, &refiner);
        QSignalSpy errors(rig.session.get(), &DictationSession::popupErrorRequested);
        rig.dictate(1);
        rig.speech->emitFinalText(QStringLiteral("Make it longer"));
        rig.session->stopListening();
        QTRY_COMPARE(refiner->refineCalls, 1);
        refiner->emitFailure(QStringLiteral("Out of usage"));
        QTRY_COMPARE(errors.count(), 1);
        QVERIFY(errors.first().first().toString().startsWith(QStringLiteral("Saved, edit not made • ")));
    }

    // Nor does a paste that failed need Models, with one service signed out
    // and another that did the work.
    void aServiceThatWorksCanTryAgain()
    {
        SavedRig rig(HistoryKeep::Stats);
        rig.settings.edit([](AppSettings &draft) {
            draft.speech.services.order = {QStringLiteral("claude"), QStringLiteral("codex")};
            return true;
        });
        FakeSpeechTranscriber *codex = nullptr;
        registerFakeSpeechProvider(rig.registry, &codex, QStringLiteral("codex"));
        rig.registry.speechProvider(QStringLiteral("codex"));
        rig.speech->onStartAttempt = [&rig] {
            rig.speech->emitFailure(QStringLiteral("Signed out"), false, SpeechPhase::Authentication,
                                    ProviderFailureKind::Authentication);
        };
        rig.delivery.result = {false, DeliveryReceipt::None, false, QStringLiteral("No target")};
        QSignalSpy errors(rig.session.get(), &DictationSession::popupErrorRequested);
        rig.dictate(1);
        codex->emitFinalText(QStringLiteral("Hello"));
        rig.session->stopListening();
        QTRY_COMPARE(errors.count(), 1);
        QCOMPARE(errors.first().at(1).value<PopupErrorAction>().fix, ErrorFix::TryAgain);
    }

    // A sign-in the service turned down needs the Models page first.
    void aRefusedSignInOffersModels()
    {
        SavedRig rig;
        QSignalSpy errors(rig.session.get(), &DictationSession::popupErrorRequested);
        rig.dictate(1);
        rig.speech->onStartAttempt = [&rig] {
            rig.speech->emitFailure(QStringLiteral("Signed out"), false, SpeechPhase::Authentication,
                                    ProviderFailureKind::Authentication);
        };
        rig.speech->onStartAttempt();
        rig.session->stopListening();
        QTRY_COMPARE(rig.session->state(), DictationState::Error);
        QCOMPARE(errors.first().at(1).value<PopupErrorAction>().fix, ErrorFix::SettingsPage);
        QVERIFY(rig.session->recording()->isSaved());
    }

    void aCancelCanBeUndone()
    {
        SavedRig rig;
        QSignalSpy receipts(rig.session.get(), &DictationSession::popupMessageRequested);
        QSignalSpy dropped(rig.session->recording(), &SessionRecording::dropped);
        rig.dictate(2);
        rig.session->cancel();
        QCOMPARE(receipts.first().at(2).value<PopupErrorAction>().fix, ErrorFix::Undo);
        rig.speech->onFinishInput = [&rig] { rig.speech->emitFinalText(QStringLiteral("Kept after all")); };
        rig.session->transcribeAgain();
        QTRY_COMPARE(rig.delivery.answers, 1);
        QCOMPARE(rig.delivery.lastText, QStringLiteral("Kept after all"));
        QCOMPARE(dropped.count(), 0);

        // The next dictation takes a cancel nobody undid along.
        rig.dictate(1);
        rig.session->cancel();
        rig.session->startListening();
        QCOMPARE(dropped.count(), 1);
        QTRY_COMPARE_WITH_TIMEOUT(rig.session->state(), DictationState::Listening, 250);
        rig.session->cancel();
        QTRY_COMPARE(rig.files(), 0);
    }

    // Quitting while Undo shows lets the cancel stand: nothing is left to come
    // back at the next start.
    void quittingAfterACancelLetsItStand()
    {
        const auto platform = std::make_shared<FakePlatformComposition>(platformComposition());
        platform->audioInputs = [](QObject *parent) { return new FakeAudioInput(parent); };
        ApplicationController controller(true, platform);
        controller.settings()->edit([](AppSettings &draft) {
            draft.speech.services.order = {QStringLiteral("claude")};
            return true;
        });
        controller.providerRegistry()->registerSpeechProvider(
            {QStringLiteral("claude"), QStringLiteral("Claude")},
            [](QObject *parent) { return new FakeSpeechTranscriber(parent); });
        DictationSession *session = controller.session();
        QSignalSpy dropped(session->recording(), &SessionRecording::dropped);
        session->startListening();
        QTRY_COMPARE(session->state(), DictationState::Listening);
        auto *audio = static_cast<FakeAudioInput *>(controller.findChild<AudioInput *>());
        emit audio->levelChanged(0.5f);
        audio->pushAudio(QByteArray(32000, '\1'));
        session->cancel();
        QCOMPARE(dropped.count(), 0);
        controller.quitApplication();
        QCOMPARE(dropped.count(), 1);
    }

    void quittingSavesWhatWasSaid()
    {
        SavedRig rig;
        QSignalSpy saved(rig.session->recording(), &SessionRecording::saved);
        rig.dictate(2);
        rig.session->cancelForShutdown();
        QCOMPARE(saved.count(), 1);
        QVERIFY(saved.first().at(1).toString().isEmpty());
        // As the process ends, whether or not the encoder is done.
        rig.session.reset();
        QCOMPARE(rig.files(), 1);
    }

    // A copy that couldn't be written is no copy: the popup doesn't say so,
    // and what is still in memory can be tried again.
    void whatCouldNotBeWrittenIsNotCalledSaved()
    {
        SavedRig rig;
        QFile inTheWay(rig.folder.filePath(QStringLiteral("file")));
        QVERIFY(inTheWay.open(QIODevice::WriteOnly));
        rig.session->setHistoryAudioFolder(inTheWay.fileName());
        QSignalSpy errors(rig.session.get(), &DictationSession::popupErrorRequested);
        rig.dictate(1);
        rig.speech->autoCompleteOnFinish = false;
        rig.session->stopListening();
        QTRY_COMPARE(rig.speech->stopCalls, 1);
        rig.speech->emitFailure(QStringLiteral("Out of usage"), false, SpeechPhase::Finalize);
        QCOMPARE(errors.count(), 1);
        QCOMPARE(errors.first().first().toString(), QStringLiteral("Out of usage"));
        QCOMPARE(errors.first().at(1).value<PopupErrorAction>().fix, ErrorFix::TryAgain);
        QVERIFY(!errors.first().at(1).value<PopupErrorAction>().saved);
    }

#ifdef Q_OS_UNIX
    // A disk that fills up on the way leaves a part of the recording: History
    // has it, but the popup calls nothing safe and offers what is in memory.
    void whatWasWrittenInPartIsNotCalledSafe()
    {
        constexpr int room = 16 * 1024;
        SavedRig rig;
        QSignalSpy errors(rig.session.get(), &DictationSession::popupErrorRequested);
        QSignalSpy saved(rig.session->recording(), &SessionRecording::saved);
        rlimit before{};
        QCOMPARE(getrlimit(RLIMIT_FSIZE, &before), 0);
        const auto handler = std::signal(SIGXFSZ, SIG_IGN);
        const auto restore = qScopeGuard([&] {
            setrlimit(RLIMIT_FSIZE, &before);
            std::signal(SIGXFSZ, handler);
        });
        rig.dictate(1);
        const rlimit full{room, before.rlim_max};
        QCOMPARE(setrlimit(RLIMIT_FSIZE, &full), 0);
        QByteArray noise(32000, Qt::Uninitialized);
        for (int second = 0; second < 30; ++second) {
            QRandomGenerator::global()->fillRange(reinterpret_cast<quint32 *>(noise.data()), noise.size() / 4);
            rig.audio.pushAudio(noise);
        }
        const QString file = QDir(rig.folder.path()).entryInfoList(QDir::Files).first().filePath();
        QTRY_COMPARE(QFileInfo(file).size(), room);
        rig.speech->autoCompleteOnFinish = false;
        rig.session->stopListening();
        QTRY_COMPARE(rig.speech->stopCalls, 1);
        rig.speech->emitFailure(QStringLiteral("Signed out"), false, SpeechPhase::Finalize,
                                ProviderFailureKind::Authentication);
        QCOMPARE(errors.count(), 1);
        QCOMPARE(errors.first().first().toString(), QStringLiteral("Signed out"));
        QCOMPARE(errors.first().at(1).value<PopupErrorAction>().fix, ErrorFix::TryAgain);
        QVERIFY(!errors.first().at(1).value<PopupErrorAction>().saved);
        QCOMPARE(saved.first().at(1).toString(), QStringLiteral("Signed out. Only part of it could be written to disk."));
        // Nor does a cancel of the next try throw the rest away.
        QSignalSpy receipts(rig.session.get(), &DictationSession::popupMessageRequested);
        rig.session->transcribeAgain();
        rig.session->cancel();
        QCOMPARE(receipts.first().at(2).value<PopupErrorAction>().fix, ErrorFix::Undo);
        rig.session->startListening();
        QVERIFY(QFile::exists(file));
    }
#endif

    // The next press tries the only copy again rather than talk over it, and
    // letting go of a push-to-talk key does nothing to it.
    void theShortcutKeepsTheOnlyCopy()
    {
        SavedRig rig;
        QFile inTheWay(rig.folder.filePath(QStringLiteral("file")));
        QVERIFY(inTheWay.open(QIODevice::WriteOnly));
        rig.session->setHistoryAudioFolder(inTheWay.fileName());
        rig.dictate(1);
        rig.speech->autoCompleteOnFinish = false;
        rig.speech->onFinishInput = [&rig] {
            rig.speech->emitFailure(QStringLiteral("Out of usage"), false, SpeechPhase::Finalize);
        };
        rig.session->stopListening();
        QTRY_COMPARE(rig.session->state(), DictationState::Error);
        rig.session->stopListening();
        QCOMPARE(rig.session->state(), DictationState::Error);
        rig.speech->autoCompleteOnFinish = true;
        rig.speech->audioChunks.clear();
        rig.speech->onFinishInput = [&rig] { rig.speech->emitFinalText(QStringLiteral("All of it")); };
        rig.session->startListening();
        QTRY_COMPARE(rig.delivery.answers, 1);
        QCOMPARE(rig.speech->audioChunks, rig.said);
        QCOMPARE(rig.delivery.lastText, QStringLiteral("All of it"));
    }

    void aPasswordIsNeverRecorded()
    {
        SavedRig rig;
        rig.targets.target.secure = true;
        QSignalSpy started(rig.session->recording(), &SessionRecording::started);
        rig.dictate(1);
        QCOMPARE(started.count(), 0);
        QCOMPARE(rig.files(), 0);
        // With no recording to fall back on, the words heard go out at once.
        rig.speech->emitFinalText(QStringLiteral("hunter2"));
        rig.speech->emitFailure(QStringLiteral("Down"));
        QTRY_COMPARE(rig.delivery.calls, 1);
        QCOMPARE(rig.delivery.lastText, QStringLiteral("hunter2"));
        QVERIFY(!rig.session->recording()->exists());
    }

    // The last service failing while it still gets a long recording ends on
    // the words it had, and nothing more goes to it.
    void aFailurePartwayThroughALongRecordingKeepsItsWords()
    {
        SavedRig rig;
        QSignalSpy saved(rig.session->recording(), &SessionRecording::saved);
        rig.dictate(12);
        rig.session->cancel();
        rig.speech->audioChunks.clear();
        rig.speech->onAudio = [&rig](const QByteArray &) {
            if (rig.speech->audioChunks.size() == 3) {
                rig.speech->emitFinalText(QStringLiteral("the first of it"));
                rig.speech->emitFailure(QStringLiteral("Out of usage"), false, SpeechPhase::Streaming,
                                        ProviderFailureKind::RateLimited);
            }
        };
        rig.session->transcribeAgain();
        QTRY_COMPARE(rig.delivery.answers, 1);
        QCOMPARE(rig.delivery.lastText, QStringLiteral("the first of it"));
        QCOMPARE(saved.count(), 1);
        QTest::qWait(50);
        QCOMPARE(rig.speech->audioChunks.size(), 3);
    }

    // Words nobody got, which History may not keep, are still in the recording.
    void anUndeliveredDictationIsSavedWhereHistoryKeepsNoText()
    {
        SavedRig rig(HistoryKeep::Stats);
        rig.delivery.result = {false, DeliveryReceipt::None, false, QStringLiteral("No target")};
        QSignalSpy saved(rig.session->recording(), &SessionRecording::saved);
        rig.dictate(1);
        rig.speech->emitFinalText(QStringLiteral("Hello"));
        rig.session->stopListening();
        QTRY_COMPARE(rig.session->state(), DictationState::Error);
        QCOMPARE(saved.count(), 1);
        QCOMPARE(rig.files(), 1);
    }

    // Nor does it go for words that History can't write down.
    void anUndeliveredDictationOutlivesAHistoryThatRefusesIt()
    {
        const auto platform = std::make_shared<FakePlatformComposition>(platformComposition());
        platform->audioInputs = [](QObject *parent) { return new FakeAudioInput(parent); };
        platform->textDeliveries = [](QObject *parent) {
            auto *delivery = new FakeDelivery(parent);
            delivery->result = {false, DeliveryReceipt::None, false, QStringLiteral("No target")};
            return delivery;
        };
        ApplicationController controller(true, platform);
        controller.settings()->edit([](AppSettings &draft) {
            draft.speech.services.order = {QStringLiteral("claude")};
            draft.refinement.enabled = false;
            draft.history.keeps = HistoryKeep::Text;
            return true;
        });
        FakeSpeechTranscriber *speech = nullptr;
        registerFakeSpeechProvider(*controller.providerRegistry(), &speech, QStringLiteral("claude"));
        DictationSession *session = controller.session();
        QSignalSpy errors(session, &DictationSession::popupErrorRequested);
        session->startListening();
        QTRY_COMPARE(session->state(), DictationState::Listening);
        auto *audio = static_cast<FakeAudioInput *>(controller.findChild<AudioInput *>());
        emit audio->levelChanged(0.5f);
        audio->pushAudio(QByteArray(32000, '\1'));
        {
            QSqlDatabase db = QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"), QStringLiteral("refuse"));
            db.setDatabaseName(QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation)
                               + QStringLiteral("/history.sqlite3"));
            QVERIFY(db.open());
            QVERIFY(QSqlQuery(db).exec(QStringLiteral(
                "CREATE TRIGGER refuse BEFORE INSERT ON entries BEGIN SELECT RAISE(ABORT, 'disk full'); END")));
        }
        const auto allow = qScopeGuard([] {
            QSqlQuery(QSqlDatabase::database(QStringLiteral("refuse"))).exec(QStringLiteral("DROP TRIGGER refuse"));
            QSqlDatabase::removeDatabase(QStringLiteral("refuse"));
        });
        speech->emitFinalText(QStringLiteral("Hello"));
        session->stopListening();
        QTRY_COMPARE(errors.count(), 1);
        QCOMPARE(errors.first().at(1).value<PopupErrorAction>().fix, ErrorFix::TryAgain);
        QVERIFY(session->recording()->isSafe());
    }

    // A stream the service ends on its own may still have owed words for what
    // it heard last. The next one hears that again, and none of what was
    // answered; whether the person still talks, pauses or stops as it ends.
    void aStreamThatEndsOnItsOwnLosesAndRepeatsNothing_data()
    {
        QTest::addColumn<QString>("during");
        QTest::addColumn<QString>("words");
        QTest::newRow("talking") << QStringLiteral("talking") << QStringLiteral("a bc");
        QTest::newRow("a pause") << QStringLiteral("pause") << QStringLiteral("a b c");
        QTest::newRow("the stop") << QStringLiteral("stop") << QStringLiteral("a b");
    }

    void aStreamThatEndsOnItsOwnLosesAndRepeatsNothing()
    {
        QFETCH(QString, during);
        QFETCH(QString, words);
        SavedRig rig;
        const int stableMs = SpeechAttemptPolicy::stableAttemptMs();
        SpeechAttemptPolicy::setStableAttemptMs(0);
        const auto restore = qScopeGuard([stableMs] { SpeechAttemptPolicy::setStableAttemptMs(stableMs); });
        QSignalSpy receipts(rig.session.get(), &DictationSession::popupMessageRequested);
        // Writes down the letters it hears, and ends a sentence at a silence.
        QString heard;
        const auto endSentence = [&] {
            if (!heard.isEmpty()) {
                rig.speech->emitFinalText(std::exchange(heard, QString()));
            }
        };
        rig.session->startListening();
        QTRY_COMPARE(rig.session->state(), DictationState::Listening);
        qsizetype sent = 0;
        rig.speech->onStartAttempt = [&] {
            heard.clear();
            sent = rig.speech->answered = 0;
        };
        rig.speech->onAudio = [&](const QByteArray &pcm) {
            sent += pcm.size();
            if (pcm.front() == '\0') {
                rig.speech->answered = sent;
                endSentence();
            } else {
                heard += QLatin1Char(pcm.front());
                rig.speech->emitPartialText(heard);
            }
        };
        rig.speech->onFinishInput = endSentence;
        const QByteArray silence(9600, '\0');
        const auto say = [&rig](char letter) { rig.audio.pushAudio(QByteArray(3200, letter)); };
        emit rig.audio.levelChanged(0.5f);
        say('a');
        rig.audio.pushAudio(silence);
        say('b');
        if (during == QStringLiteral("talking")) {
            rig.speech->emitCompletion();
        } else {
            rig.audio.onStop = [&] {
                rig.audio.onStop = {};
                rig.speech->emitCompletion();
            };
        }
        if (during == QStringLiteral("pause")) {
            rig.session->pause();
            QTRY_COMPARE(rig.session->state(), DictationState::Paused);
            rig.session->resume();
            QTRY_VERIFY(rig.audio.isActive());
        }
        if (during != QStringLiteral("stop")) {
            say('c');
        }
        rig.session->stopListening();
        QTRY_COMPARE(rig.delivery.answers, 1);
        QCOMPARE(rig.delivery.lastText, words);
        QCOMPARE(rig.speech->startCalls, during == QStringLiteral("pause") ? 3 : 2);
        QCOMPARE(receipts.first().first().toString(), QStringLiteral("Sent to the app"));
    }

    // Once a later stream has answered the audio, what an earlier one made of
    // it is neither put back nor missed, though the last hears only silence.
    void wordsHeardAgainReplaceTheEarlierOnes_data()
    {
        QTest::addColumn<QString>("earlier");
        QTest::newRow("longer") << QStringLiteral("it costs twenty five thousand dollars");
        QTest::newRow("shorter") << QStringLiteral("it costs");
    }

    void wordsHeardAgainReplaceTheEarlierOnes()
    {
        QFETCH(QString, earlier);
        SavedRig rig;
        const int stableMs = SpeechAttemptPolicy::stableAttemptMs();
        SpeechAttemptPolicy::setStableAttemptMs(0);
        const auto restore = qScopeGuard([stableMs] { SpeechAttemptPolicy::setStableAttemptMs(stableMs); });
        QSignalSpy receipts(rig.session.get(), &DictationSession::popupMessageRequested);
        rig.dictate(1);
        rig.speech->emitPartialText(earlier);
        rig.speech->emitCompletion();
        rig.audio.pushAudio(QByteArray(32000, 'b'));
        rig.speech->answered = 64000;
        rig.speech->emitFinalText(QStringLiteral("It costs $25,000. Call Bob."));
        rig.audio.pushAudio(QByteArray(32000, '\0'));
        rig.speech->emitCompletion();
        rig.session->stopListening();
        QTRY_COMPARE(rig.delivery.answers, 1);
        QCOMPARE(rig.speech->startCalls, 3);
        QCOMPARE(rig.delivery.lastText, QStringLiteral("It costs $25,000. Call Bob."));
        QCOMPARE(receipts.first().first().toString(), QStringLiteral("Sent to the app"));
    }

    // A stream the service closes while it still gets a long recording had no
    // time to hear it all, however healthy it was: the next hears it again.
    void aStreamClosedPartwayThroughALongRecordingIsHeardAgain()
    {
        SavedRig rig;
        rig.dictate(12);
        rig.session->cancel();
        rig.speech->audioChunks.clear();
        const int stableMs = SpeechAttemptPolicy::stableAttemptMs();
        SpeechAttemptPolicy::setStableAttemptMs(0);
        const auto restore = qScopeGuard([stableMs] { SpeechAttemptPolicy::setStableAttemptMs(stableMs); });
        bool closed = false;
        rig.speech->onAudio = [&](const QByteArray &) {
            if (!closed && rig.speech->audioChunks.size() == 6) {
                closed = true;
                rig.speech->audioChunks.clear();
                rig.speech->emitFinalText(QStringLiteral("half"));
                rig.speech->emitCompletion();
            }
        };
        rig.speech->onFinishInput = [&rig] { rig.speech->emitFinalText(QStringLiteral("all of it")); };
        rig.session->transcribeAgain();
        QTRY_COMPARE(rig.delivery.answers, 1);
        QCOMPARE(rig.speech->audioChunks, rig.said);
        QCOMPARE(rig.delivery.lastText, QStringLiteral("all of it"));
    }

    // Part of the words went out, and what has the rest isn't on disk: it
    // waits for the person, not for a receipt's time.
    void aPartDeliveredKeepsTheOnlyCopy()
    {
        SavedRig rig;
        QFile inTheWay(rig.folder.filePath(QStringLiteral("file")));
        QVERIFY(inTheWay.open(QIODevice::WriteOnly));
        rig.session->setHistoryAudioFolder(inTheWay.fileName());
        QSignalSpy errors(rig.session.get(), &DictationSession::popupErrorRequested);
        rig.dictate(1);
        rig.speech->emitFinalText(QStringLiteral("Half"));
        rig.speech->autoCompleteOnFinish = false;
        rig.speech->onFinishInput = [&rig] {
            rig.speech->emitFailure(QStringLiteral("Out of usage"), false, SpeechPhase::Finalize);
        };
        rig.session->stopListening();
        QTRY_COMPARE(errors.count(), 1);
        QCOMPARE(rig.delivery.lastText, QStringLiteral("Half"));
        QVERIFY(errors.first().first().toString().contains(QStringLiteral("may be missing")));
        const auto fix = errors.first().at(1).value<PopupErrorAction>();
        QCOMPARE(fix.fix, ErrorFix::TryAgain);
        QVERIFY(!fix.saved);
        QVERIFY(rig.session->recording()->exists());
    }

    // A service skipped for the limit it hit a moment ago is still asked
    // before the dictation is given up on.
    void aSkippedServiceIsAskedBeforeGivingUp()
    {
        SavedRig rig;
        rig.settings.edit([](AppSettings &draft) {
            draft.speech.services.order = {QStringLiteral("claude"), QStringLiteral("codex")};
            return true;
        });
        FakeSpeechTranscriber *codex = nullptr;
        registerFakeSpeechProvider(rig.registry, &codex, QStringLiteral("codex"));
        rig.registry.speechProvider(QStringLiteral("codex"));
        rig.dictate(1);
        rig.speech->emitFailure(QStringLiteral("Slow down"), false, SpeechPhase::Streaming,
                                ProviderFailureKind::RateLimited);
        QTRY_COMPARE(codex->startCalls, 1);
        codex->onFinishInput = [codex] { codex->emitFinalText(QStringLiteral("First")); };
        rig.session->stopListening();
        QTRY_COMPARE(rig.delivery.answers, 1);

        rig.said.clear();
        rig.speech->audioChunks.clear();
        rig.dictate(1);
        QCOMPARE(codex->startCalls, 2);
        codex->autoCompleteOnFinish = false;
        codex->onFinishInput = [codex] {
            codex->emitFailure(QStringLiteral("Down"), false, SpeechPhase::Finalize, ProviderFailureKind::Network);
        };
        rig.speech->onFinishInput = [&rig] { rig.speech->emitFinalText(QStringLiteral("Second")); };
        rig.session->stopListening();
        QTRY_COMPARE(rig.delivery.answers, 2);
        QCOMPARE(rig.delivery.lastText, QStringLiteral("Second"));
        QCOMPARE(rig.speech->audioChunks, rig.said);
    }

    // What failed while the person talked is no news once the try at the stop
    // worked.
    void aServiceThatRecoversIsNotBlamed()
    {
        SavedRig rig;
        rig.settings.edit([](AppSettings &draft) {
            draft.speech.services.order = {QStringLiteral("claude"), QStringLiteral("codex")};
            return true;
        });
        FakeSpeechTranscriber *codex = nullptr;
        registerFakeSpeechProvider(rig.registry, &codex, QStringLiteral("codex"));
        rig.registry.speechProvider(QStringLiteral("codex"));
        QSignalSpy notices(rig.session.get(), &DictationSession::popupNoticeRequested);
        QSignalSpy receipts(rig.session.get(), &DictationSession::popupMessageRequested);
        codex->onStartAttempt = [codex] {
            codex->emitFailure(QStringLiteral("No network"), false, SpeechPhase::Connect, ProviderFailureKind::Network);
        };
        rig.dictate(1);
        rig.speech->emitFailure(QStringLiteral("No network"), false, SpeechPhase::Connect, ProviderFailureKind::Network);
        QTRY_VERIFY(!notices.isEmpty() && notices.last().first().toString() == onlyRecordingNotice());
        rig.speech->onFinishInput = [&rig] { rig.speech->emitFinalText(QStringLiteral("All of it")); };
        rig.session->stopListening();
        QTRY_COMPARE(receipts.count(), 1);
        QCOMPARE(rig.delivery.lastText, QStringLiteral("All of it"));
        QCOMPARE(receipts.first().first().toString(), QStringLiteral("Sent to the app"));
    }

    // However long each try lasts, a service that always drops at the end is
    // given up on, and the recording saved.
    void aServiceThatKeepsDroppingIsGivenUpOn()
    {
        SavedRig rig;
        rig.dictate(2);
        const int stableMs = SpeechAttemptPolicy::stableAttemptMs();
        SpeechAttemptPolicy::setStableAttemptMs(0);
        const auto restore = qScopeGuard([stableMs] { SpeechAttemptPolicy::setStableAttemptMs(stableMs); });
        rig.speech->autoCompleteOnFinish = false;
        rig.speech->onFinishInput = [&rig] {
            // A fuse, so that the bug fails rather than hangs.
            if (rig.speech->startCalls < 20) {
                rig.speech->emitFailure(QStringLiteral("Dropped"), true, SpeechPhase::Finalize,
                                        ProviderFailureKind::Network);
            }
        };
        rig.session->stopListening();
        QTRY_COMPARE(rig.session->state(), DictationState::Error);
        QVERIFY(rig.speech->startCalls < 5);
        QVERIFY(rig.session->recording()->isSaved());
    }

    // A microphone that is unplugged makes way for whichever is there by then,
    // and the dictation goes on.
    void aLostMicrophoneIsOpenedAgain()
    {
        SavedRig rig;
        QSignalSpy notices(rig.session.get(), &DictationSession::popupNoticeRequested);
        rig.speech->onFinishInput = [&rig] { rig.speech->emitFinalText(QStringLiteral("Before and after")); };
        rig.dictate(1);
        // However often, as a loose cable does it.
        for (int cut = 1; cut <= 4; ++cut) {
            rig.audio.emitFailure(QStringLiteral("Unplugged"));
            QCOMPARE(rig.session->state(), DictationState::Listening);
            QTRY_COMPARE(notices.count(), cut);
        }
        // An ordinary pause later is no cut.
        rig.session->pause();
        QTRY_COMPARE(rig.session->state(), DictationState::Paused);
        rig.session->resume();
        QTRY_VERIFY(rig.audio.isActive());
        QTest::qWait(20);
        QCOMPARE(notices.count(), 4);
        rig.said.append(QByteArray("after"));
        rig.audio.pushAudio(rig.said.last());
        rig.session->stopListening();
        QTRY_COMPARE(rig.delivery.answers, 1);
        QCOMPARE(rig.speech->audioChunks, rig.said);
    }

    // Unplugged during a pause, it is missed only as the person goes on.
    void aMicrophoneLostInAPauseIsOpenedAgain()
    {
        SavedRig rig;
        rig.speech->onFinishInput = [&rig] { rig.speech->emitFinalText(QStringLiteral("Words")); };
        rig.dictate(1);
        rig.session->pause();
        QTRY_COMPARE(rig.session->state(), DictationState::Paused);
        rig.audio.startResult = false;
        QSignalSpy failed(&rig.audio, &AudioInput::failed);
        rig.session->resume();
        QTRY_COMPARE(failed.count(), 1);
        QCOMPARE(rig.session->state(), DictationState::Listening);
        rig.audio.startResult = true;
        QTRY_VERIFY(rig.audio.isActive());
        rig.said.append(QByteArray("after"));
        rig.audio.pushAudio(rig.said.last());
        rig.session->stopListening();
        QTRY_COMPARE(rig.delivery.answers, 1);
        QCOMPARE(rig.speech->audioChunks, rig.said);
    }

    // That no service has the dictation matters more than a cut that mended.
    void aCutKeepsTheNoticeThatItIsOnlySaved()
    {
        SavedRig rig;
        QSignalSpy notices(rig.session.get(), &DictationSession::popupNoticeRequested);
        rig.dictate(1);
        rig.speech->emitFailure(QStringLiteral("Signed out"), false, SpeechPhase::Authentication,
                                ProviderFailureKind::Authentication);
        QTRY_COMPARE(notices.count(), 1);
        rig.audio.emitFailure(QStringLiteral("Unplugged"));
        QTRY_VERIFY(!rig.audio.isActive());
        QTRY_VERIFY(rig.audio.isActive());
        QCOMPARE(notices.last().first().toString(), onlyRecordingNotice());
    }

    // Silence from the start, and digital silence later on, is said while it
    // lasts; a person who only pauses to think is left alone.
    void aSilentMicrophoneIsSaid()
    {
        DictationSession::setNotHearingMs(300);
        const auto restore = qScopeGuard([] { DictationSession::setNotHearingMs(4000); });
        SavedRig rig;
        QSignalSpy silent(rig.session.get(), &DictationSession::popupNotHearingChanged);
        rig.session->startListening();
        QTRY_COMPARE(rig.session->state(), DictationState::Listening);
        emit rig.audio.levelChanged(0.001f);
        QTRY_COMPARE(silent.count(), 2);
        QCOMPARE(silent.last().first().toBool(), true);
        emit rig.audio.levelChanged(0.3f);
        QCOMPARE(silent.last().first().toBool(), false);
        QTimer room;
        connect(&room, &QTimer::timeout, &rig.audio, [&rig] { emit rig.audio.levelChanged(0.001f); });
        room.start(20);
        QTest::qWait(600);
        QCOMPARE(silent.last().first().toBool(), false);
        room.stop();
        emit rig.audio.levelChanged(0.0f);
        QTRY_COMPARE(silent.last().first().toBool(), true);
    }

    // A live stream gets a long recording at a file's pace, and is told the
    // input ended once it has all of it.
    void aLiveStreamGetsALongRecordingInTime()
    {
        SavedRig rig;
        rig.dictate(12);
        rig.session->cancel();
        rig.speech->audioChunks.clear();
        const int stopsBefore = rig.speech->stopCalls;
        rig.speech->onFinishInput = [&rig] { rig.speech->emitFinalText(QStringLiteral("Long")); };
        rig.session->transcribeAgain();
        QVERIFY(rig.speech->audioChunks.size() < rig.said.size());
        QCOMPARE(rig.speech->stopCalls, stopsBefore);
        QTRY_COMPARE(rig.delivery.answers, 1);
        QCOMPARE(rig.speech->audioChunks, rig.said);
        QCOMPARE(rig.speech->stopCalls, stopsBefore + 1);
    }
};

SPEECHER_TEST_SUITE(dictation_session_saved, DictationSessionSavedTests)

#include "test_dictation_session_saved.moc"
