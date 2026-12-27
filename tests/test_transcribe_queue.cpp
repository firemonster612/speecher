#include "common/test_suites.h"
#include "common/transcription_fixtures.h"

#include "app/ApplicationController.h"
#include "transcribe/TranscribePresentation.h"
#include "transcribe/TranscribeQueue.h"

using namespace speecher;
using namespace speecher::test;

namespace {

// The queue as the Transcribe page builds it, over the controller's own
// settings, providers and session.
class ControllerQueue : public TranscribeQueue {
public:
    explicit ControllerQueue(ApplicationController &controller)
        : TranscribeQueue(controller.settings(),
                          controller.providerRegistry(),
                          controller.fileTranscription(),
                          [&controller] { return controller.fileTranscriptionRefusal(); })
    {
    }
};

} // namespace

class TranscribeQueueTests : public TranscriptionSuite {
    Q_OBJECT

private slots:
    void init()
    {
        resetProviders();
    }

    // The Transcribe page's queue lists each file the decoder may take once,
    // by its full path, and learns its length.
    void theQueueListsEachAudioFileOnceByItsPath()
    {
        const QString audio = m_dir.filePath(QStringLiteral("memo.wav"));
        writeWav(audio);
        const QString notes = m_dir.filePath(QStringLiteral("notes.txt"));
        QFile file(notes);
        QVERIFY(file.open(QIODevice::WriteOnly));
        file.write("not audio");
        file.close();
        ApplicationController controller(true);
        ControllerQueue queue(controller);

        queue.addFiles({audio, m_dir.path() + QStringLiteral("/./memo.wav"), notes});

        QCOMPARE(queue.files(), QStringList{audio});
        QTRY_VERIFY_WITH_TIMEOUT(qAbs(queue.listedFile(audio).durationMs - 500) <= 50, 10000);
        queue.removeFile(audio);
        QVERIFY(queue.files().isEmpty());
    }

    // A batch runs through the controller with the choices it started with,
    // whatever is chosen meanwhile, and ends on its results.
    void theQueueRunsABatchWithTheChoicesItStartedWith()
    {
        const QString first = m_dir.filePath(QStringLiteral("one.wav"));
        const QString second = m_dir.filePath(QStringLiteral("two.wav"));
        writeWav(first);
        writeWav(second);
        ApplicationController controller(true);
        ControllerQueue queue(controller);
        useScriptedSpeech(controller);
        queue.addFiles({first, second});
        chooseSpeechOnly(queue);

        QVERIFY(queue.start());
        QCOMPARE(queue.step(), TranscribeQueue::Step::Transcribe);
        queue.setOverrides(speechOnly(QStringLiteral("codex")));
        QTRY_COMPARE_WITH_TIMEOUT(queue.step(), TranscribeQueue::Step::Export, 10000);

        QCOMPARE(queue.batchOverrides().speech->service, QStringLiteral("claude"));
        QCOMPARE(queue.results().size(), 2);
        QCOMPARE(queue.results().first().speechLabel, QStringLiteral("Scripted"));
        QVERIFY(queue.results().first().refinementLabel.isEmpty());
        QCOMPARE(queue.results().at(1).path, second);
        QVERIFY(queue.results().at(1).raw.startsWith(QStringLiteral("heard ")));
        QCOMPARE(queue.fileState(1), TranscribeQueue::FileState::Done);
        QCOMPARE(queue.progress(), 1.0);
        QVERIFY(!queue.cancelled());
    }

    // A start while a batch runs is refused before anything changes.
    void aBusyQueueRefusesToStartAndKeepsItsBatch()
    {
        const QString audio = m_dir.filePath(QStringLiteral("memo.wav"));
        writeWav(audio);
        ApplicationController controller(true);
        ControllerQueue queue(controller);
        useScriptedSpeech(controller);
        queue.addFiles({audio});
        chooseSpeechOnly(queue);
        QVERIFY(queue.start());

        QVERIFY(!queue.start());

        QCOMPARE(queue.problem(), QStringLiteral("Files are already being transcribed."));
        QCOMPARE(queue.step(), TranscribeQueue::Step::Transcribe);
        QCOMPARE(queue.batch(), QStringList{audio});
        QTRY_COMPARE_WITH_TIMEOUT(queue.step(), TranscribeQueue::Step::Export, 10000);
        QCOMPARE(queue.results().size(), 1);
    }

    // A dictation that starts while the queue announces its batch still stops
    // the batch from running.
    void aDictationStartedDuringStartRefusesTheBatch()
    {
        const QString audio = m_dir.filePath(QStringLiteral("memo.wav"));
        writeWav(audio);
        SettingsStore settings;
        FileTranscriptionSession session(&settings, m_registry.get());
        QString refusal;
        TranscribeQueue queue(&settings, m_registry.get(), &session, [&refusal] { return refusal; });
        queue.addFiles({audio});
        const QString dictating = QStringLiteral("Finish the dictation in progress, then transcribe the files.");
        connect(&queue, &TranscribeQueue::stepChanged, &queue, [&] { refusal = dictating; });

        QVERIFY(!queue.start());

        QCOMPARE(queue.problem(), dictating);
        QCOMPARE(queue.step(), TranscribeQueue::Step::Configure);
        QVERIFY(!session.isRunning());
    }

    // Cancelled after a file finished, the batch shows that file's result;
    // back at setup, the file it never reached is still listed.
    void aCancelledBatchKeepsTheFilesItFinished()
    {
        const QString first = m_dir.filePath(QStringLiteral("one.wav"));
        const QString second = m_dir.filePath(QStringLiteral("two.wav"));
        writeWav(first);
        writeWav(second);
        ApplicationController controller(true);
        ControllerQueue queue(controller);
        useScriptedSpeech(controller);
        queue.addFiles({first, second});
        chooseSpeechOnly(queue);
        connect(controller.fileTranscription(), &FileTranscriptionSession::fileStarted, &queue,
                [&queue](int index) {
                    if (index == 1) {
                        queue.cancel();
                    }
                });

        QVERIFY(queue.start());
        QTRY_COMPARE_WITH_TIMEOUT(queue.step(), TranscribeQueue::Step::Export, 10000);

        QVERIFY(queue.cancelled());
        QCOMPARE(queue.results().size(), 1);
        QCOMPARE(queue.fileState(1), TranscribeQueue::FileState::Waiting);
        queue.backToSetup();
        QCOMPARE(queue.step(), TranscribeQueue::Step::Configure);
        QCOMPARE(queue.files(), QStringList{second});
    }

    // Cancelled before any file finished, there is nothing to show.
    void aBatchCancelledEarlyGoesBackToSetup()
    {
        const QString audio = m_dir.filePath(QStringLiteral("memo.wav"));
        writeWav(audio);
        ApplicationController controller(true);
        ControllerQueue queue(controller);
        useScriptedSpeech(controller);
        queue.addFiles({audio});
        chooseSpeechOnly(queue);
        connect(controller.fileTranscription(), &FileTranscriptionSession::fileProgress, &queue,
                [&queue] { queue.cancel(); });

        QVERIFY(queue.start());

        QTRY_COMPARE_WITH_TIMEOUT(queue.step(), TranscribeQueue::Step::Configure, 10000);
        QCOMPARE(queue.files(), QStringList{audio});
        QVERIFY(queue.results().isEmpty());
    }

    // A retry runs the failed file again with the batch's choices, its
    // language included when the settings changed since, and puts its result
    // in the failed one's place, leaving the others alone.
    void aRetryReplacesOnlyTheFailedResult()
    {
        const QString broken = m_dir.filePath(QStringLiteral("broken.wav"));
        QFile file(broken);
        QVERIFY(file.open(QIODevice::WriteOnly));
        file.write("not audio at all");
        file.close();
        const QString good = m_dir.filePath(QStringLiteral("good.wav"));
        writeWav(good);
        ApplicationController controller(true);
        ControllerQueue queue(controller);
        useScriptedSpeech(controller);
        // Listed by name, as a dropped file the decoder may still read.
        queue.addFiles({broken, good});
        chooseSpeechOnly(queue);
        QVERIFY(queue.start());
        QTRY_COMPARE_WITH_TIMEOUT(queue.step(), TranscribeQueue::Step::Export, 10000);
        QCOMPARE(queue.fileState(0), TranscribeQueue::FileState::Failed);
        const TranscribeFileResult kept = queue.results().at(1);
        writeWav(broken);
        queue.setOptions({});
        AppSettings settings = controller.settings()->snapshot();
        const QString batchLanguage = settings.speech.language;
        settings.speech.language = QStringLiteral("fr");
        controller.settings()->applySnapshot(settings);

        queue.retry(0);

        QCOMPARE(queue.retrying(), 0);
        QTRY_COMPARE_WITH_TIMEOUT(queue.retrying(), -1, 10000);
        QCOMPARE(m_script.language, batchLanguage);
        QCOMPARE(queue.step(), TranscribeQueue::Step::Export);
        QVERIFY(!queue.results().at(0).failed());
        QCOMPARE(queue.results().at(0).path, broken);
        QVERIFY(qAbs(queue.listedFile(broken).durationMs - 500) <= 50);
        QCOMPARE(queue.results().at(1).raw, kept.raw);
        QCOMPARE(queue.results().at(1).path, good);
    }

    // What a batch hasn't chosen follows the settings, and what it has
    // chosen stays.
    void untouchedChoicesFollowTheSettings()
    {
        ApplicationController controller(true);
        ControllerQueue queue(controller);
        AppSettings settings = controller.settings()->snapshot();
        settings.speech.services.order = {QStringLiteral("codex")};
        controller.settings()->applySnapshot(settings);
        QCOMPARE(queue.plan(queue.overrides()).settings.speech.services.main(), QStringLiteral("codex"));

        RunOverrides chosen;
        chosen.tone = QStringLiteral("casual");
        queue.setOverrides(chosen);
        settings.speech.services.order = {QStringLiteral("claude")};
        controller.settings()->applySnapshot(settings);
        QCOMPARE(queue.plan(queue.overrides()).settings.speech.services.main(), QStringLiteral("claude"));
        QCOMPARE(queue.overrides().tone, std::optional(QStringLiteral("casual")));
    }

    // A profile deleted after it was chosen gives way to what the settings
    // give instead of reaching the refiner.
    void aDeletedChoiceFallsBackToTheProfiles()
    {
        ApplicationController controller(true);
        AppSettings settings = controller.settings()->snapshot();
        WritingProfileSettings notes;
        notes.profile = QStringLiteral("custom_notes");
        notes.name = QStringLiteral("Notes");
        notes.cleanupStrength = QStringLiteral("strong_polish");
        notes.tone = QStringLiteral("formal");
        settings.refinement.writingProfiles << notes;
        controller.settings()->applySnapshot(settings);
        ControllerQueue queue(controller);
        RunOverrides chosen;
        chosen.writingProfile = notes.profile;
        queue.setOverrides(chosen);
        settings.refinement.writingProfiles.removeLast();
        controller.settings()->applySnapshot(settings);

        QVERIFY(!queue.overrides().writingProfile);
        const WritingProfileSettings other =
            writingProfileSettingsFor(settings.refinement.writingProfiles, WritingProfile::Other);
        QCOMPARE(queue.plan(queue.overrides()).profile.tone, other.tone);
    }

    // The bar climbs through the phases in order, never backwards, and stays
    // short of the end however long a wait runs: only fileFinished fills it.
    void fileProgressOnlyEndsWhenTheFileDoes()
    {
        for (bool refines : {true, false}) {
            const QList<qreal> samples{
                overallFileProgress(0.0, TranscribePhase::Reading, refines, 0),
                overallFileProgress(0.0, TranscribePhase::Reading, refines, 60000),
                overallFileProgress(0.0, TranscribePhase::Transcribing, refines, 0),
                overallFileProgress(0.5, TranscribePhase::Transcribing, refines, 0),
                overallFileProgress(1.0, TranscribePhase::Transcribing, refines, 0),
                overallFileProgress(1.0, TranscribePhase::Finishing, refines, 0),
                overallFileProgress(1.0, TranscribePhase::Finishing, refines, 2000),
                overallFileProgress(1.0, TranscribePhase::Finishing, refines, 600000),
                overallFileProgress(1.0, TranscribePhase::Refining, refines, 0),
                overallFileProgress(1.0, TranscribePhase::Refining, refines, 2000),
                overallFileProgress(1.0, TranscribePhase::Refining, refines, 600000),
            };
            for (int i = 1; i < samples.size(); ++i) {
                QVERIFY2(samples.at(i) >= samples.at(i - 1), qPrintable(QString::number(i)));
            }
            QCOMPARE(samples.first(), 0.0);
            QVERIFY(samples.last() < 1.0);
        }
    }

    // A stream that restarts can report less audio sent than before; what a
    // bar shows holds its highest point until the next file starts.
    void shownProgressNeverMovesBack()
    {
        ForwardProgress shown;
        const qreal highest = shown.advance(overallFileProgress(0.6, TranscribePhase::Transcribing, true, 0));
        QCOMPARE(shown.advance(overallFileProgress(0.2, TranscribePhase::Transcribing, true, 0)), highest);
        QVERIFY(shown.advance(overallFileProgress(0.8, TranscribePhase::Transcribing, true, 0)) > highest);
        shown = {};
        QCOMPARE(shown.advance(overallFileProgress(0.0, TranscribePhase::Reading, true, 0)), 0.0);
    }

private:
    // The controller's batches hear through the scripted provider.
    void useScriptedSpeech(ApplicationController &controller)
    {
        controller.providerRegistry()->registerSpeechProvider(
            {QStringLiteral("claude"), QStringLiteral("Scripted")},
            [this](QObject *parent) { return new ScriptedTranscriber(&m_script, parent); });
    }

    // The queue's choices for a batch that only transcribes and saves
    // nothing.
    static void chooseSpeechOnly(TranscribeQueue &queue)
    {
        queue.setOverrides(speechOnly());
        queue.setOptions({TranscriptDestination::None});
    }
};

SPEECHER_TEST_SUITE(transcribe_queue, TranscribeQueueTests)

#include "test_transcribe_queue.moc"
