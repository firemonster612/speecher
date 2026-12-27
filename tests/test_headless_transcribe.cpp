#include "common/test_suites.h"
#include "common/transcription_fixtures.h"

#include "app/HeadlessTranscribe.h"

#include <QDir>
#include <QDirIterator>
#include <QElapsedTimer>
#include <QJsonDocument>
#include <QJsonObject>
#include <QScopeGuard>
#include <QTimer>

#include <sstream>
#ifdef Q_OS_UNIX
#include <csignal>
#include <sys/resource.h>
#endif

using namespace speecher;
using namespace speecher::test;

namespace {

// Points the temporary folder at folder until the returned guard ends: Unix
// reads TMPDIR, Windows TEMP and TMP.
auto redirectTemporaryFolder(const QString &folder)
{
    const QList<QByteArray> names{"TMPDIR", "TEMP", "TMP"};
    QList<std::optional<QByteArray>> saved;
    for (const QByteArray &name : names) {
        saved << (qEnvironmentVariableIsSet(name.constData()) ? std::optional(qgetenv(name.constData()))
                                                               : std::nullopt);
        qputenv(name.constData(), QFile::encodeName(QDir::toNativeSeparators(folder)));
    }
    return qScopeGuard([names, saved] {
        for (qsizetype index = 0; index < names.size(); ++index) {
            if (saved.at(index)) {
                qputenv(names.at(index).constData(), *saved.at(index));
            } else {
                qunsetenv(names.at(index).constData());
            }
        }
    });
}

// Stdin that, when first read, records the names of the files under folder,
// where a run spooling it has created its file by then.
class SpoolRecordingInput final : public std::stringbuf {
public:
    SpoolRecordingInput(const std::string &data, const QString &folder)
        : std::stringbuf(data)
        , m_folder(folder)
    {
    }

    QStringList spooled() const { return m_spooled.value_or(QStringList()); }

protected:
    std::streamsize xsgetn(char *buffer, std::streamsize count) override
    {
        if (!m_spooled) {
            m_spooled.emplace();
            QDirIterator files(m_folder, QDir::Files, QDirIterator::Subdirectories);
            while (files.hasNext()) {
                files.next();
                *m_spooled << files.fileName();
            }
        }
        return std::stringbuf::xsgetn(buffer, count);
    }

private:
    QString m_folder;
    std::optional<QStringList> m_spooled;
};

} // namespace

// speecher transcribe and speecher listen, which run without a window.
class HeadlessTranscribeTests : public TranscriptionSuite {
    Q_OBJECT

private slots:
    void init()
    {
        resetProviders();
    }

    // Stopping, as Enter and Ctrl-C do, keeps what was said and prints it.
    void listenPrintsWhatWasSaidWhenStopped()
    {
        SettingsStore settings;
        FakeAudioInput microphone;
        bool stop = false;
        microphone.onStart = [&] {
            microphone.pushAudio(microphoneChunk(8000));
            QTimer::singleShot(200, &microphone, [&] {
                microphone.pushAudio(microphoneChunk(8000));
                stop = true;
            });
        };
        RunOverrides run;
        HeadlessTranscribeOptions options;
        run.speech = ServiceChoice{QStringLiteral("claude")};
        run.refinement = ServiceChoice{QStringLiteral("none")};
        std::ostringstream out;
        std::ostringstream err;

        QCOMPARE(runHeadlessListen(run, options, std::nullopt, &microphone, [&] { return stop; }, true, &settings,
                                   m_registry.get(), out, err),
                 0);
        QCOMPARE(QString::fromStdString(out.str()), QStringLiteral("heard 6400\n"));
        QVERIFY(!microphone.active);
        QVERIFY(QString::fromStdString(err.str()).contains(QStringLiteral("Press Enter or Ctrl-C to stop.")));

        run.refinement = ServiceChoice{QStringLiteral("openai")};
        run.cleanupLevel = QStringLiteral("balanced");
        options.json = true;
        stop = false;
        out.str({});
        QCOMPARE(runHeadlessListen(run, options, std::nullopt, &microphone, [&] { return stop; }, true, &settings,
                                   m_registry.get(), out, err),
                 0);
        QCOMPARE(QJsonDocument::fromJson(QByteArray::fromStdString(out.str())).object(),
                 QJsonObject({{QStringLiteral("ok"), true}, {QStringLiteral("text"), QStringLiteral("Heard it.")}}));
    }

    // --until-silence ends the recording once speech has started and gone
    // quiet, and not during the silence before it.
    void listenStopsAfterSilenceOnceSpeechStarted()
    {
        SettingsStore settings;
        FakeAudioInput microphone;
        QElapsedTimer sinceSpeech;
        microphone.onStart = [&microphone, &sinceSpeech] {
            for (int i = 0; i < 5; ++i) {
                QTimer::singleShot(i * 100, &microphone, [&microphone] { microphone.pushAudio(microphoneChunk(0)); });
            }
            QTimer::singleShot(500, &microphone, [&microphone, &sinceSpeech] {
                microphone.pushAudio(microphoneChunk(8000));
                sinceSpeech.start();
            });
        };
        RunOverrides run;
        HeadlessTranscribeOptions options;
        run.speech = ServiceChoice{QStringLiteral("claude")};
        run.refinement = ServiceChoice{QStringLiteral("none")};
        std::ostringstream out;
        std::ostringstream err;
        // A run the 0.3 s pause does not end stops here instead, which fails
        // below: well past the pause after speech, or 10 s in all.
        QElapsedTimer clock;
        clock.start();
        bool stoppedByTest = false;
        const auto stop = [&] {
            stoppedByTest = (sinceSpeech.isValid() && sinceSpeech.elapsed() > 1500) || clock.elapsed() > 10000;
            return stoppedByTest;
        };

        QCOMPARE(runHeadlessListen(run, options, 300, &microphone, stop, false, &settings, m_registry.get(), out, err), 0);
        QVERIFY(!stoppedByTest);
        QCOMPARE(QString::fromStdString(out.str()), QStringLiteral("heard 19200\n"));
        // Enter is not read here, so the hint leaves it out.
        QVERIFY(QString::fromStdString(err.str()).contains(QStringLiteral("Press Ctrl-C to stop, or pause for 0.3 s.")));
    }

    void listenFailsWithoutAMicrophoneOrAKnownProvider()
    {
        SettingsStore settings;
        FakeAudioInput microphone;
        microphone.startResult = false;
        microphone.startError = QStringLiteral("No microphone was found.");
        RunOverrides overrides;
        HeadlessTranscribeOptions options;
        overrides.speech = ServiceChoice{QStringLiteral("claude")};
        overrides.refinement = ServiceChoice{QStringLiteral("none")};
        options.json = true;
        std::ostringstream out;
        std::ostringstream err;
        const auto run = [&] {
            return runHeadlessListen(overrides, options, std::nullopt, &microphone, [] { return true; }, false,
                                     &settings, m_registry.get(), out, err);
        };

        QCOMPARE(run(), 1);
        QCOMPARE(QJsonDocument::fromJson(QByteArray::fromStdString(out.str())).object(),
                 QJsonObject({{QStringLiteral("ok"), false},
                              {QStringLiteral("text"), QString()},
                              {QStringLiteral("error"), QStringLiteral("No microphone was found.")}}));
        QVERIFY(QString::fromStdString(err.str()).contains(QStringLiteral("No microphone was found.")));

        // Refused microphone access, which macOS asks about, fails the same way.
        out.str({});
        QCOMPARE(runHeadlessListen(overrides, options, std::nullopt, nullptr, [] { return true; }, false, &settings,
                                   m_registry.get(), out, err),
                 1);
        const QJsonObject refused = QJsonDocument::fromJson(QByteArray::fromStdString(out.str())).object();
        QCOMPARE(refused.value(QStringLiteral("ok")), QJsonValue(false));
        QVERIFY(refused.value(QStringLiteral("error")).toString().startsWith(
            QStringLiteral("Microphone access is off")));

        microphone.startResult = true;
        overrides.speech = ServiceChoice{QStringLiteral("nope")};
        out.str({});
        QCOMPARE(run(), 2);
        QVERIFY(!microphone.started);
        QCOMPARE(QJsonDocument::fromJson(QByteArray::fromStdString(out.str())).object().value(QStringLiteral("ok")),
                 QJsonValue(false));
    }

    void headlessRunSavesPrintsAndReportsFailure_data()
    {
        QTest::addColumn<QString>("service");
        QTest::newRow("separate refinement") << QStringLiteral("claude");
        QTest::newRow("one pass") << QStringLiteral("chatgpt-astra");
    }

    void headlessRunSavesPrintsAndReportsFailure()
    {
        QFETCH(QString, service);
        const bool astra = service == QStringLiteral("chatgpt-astra");
        if (astra) {
            m_registry->registerSpeechProvider({service, QStringLiteral("ChatGPT")}, [this](QObject *parent) {
                return new ScriptedTranscriber(&m_script, parent);
            });
        }
        QTemporaryDir dir;
        const QString audio = dir.filePath(QStringLiteral("memo.wav"));
        writeWav(audio);
        const QString broken = dir.filePath(QStringLiteral("broken.wav"));
        QFile file(broken);
        QVERIFY(file.open(QIODevice::WriteOnly));
        file.write("not audio at all");
        file.close();
        SettingsStore settings;
        RunOverrides run;
        HeadlessTranscribeOptions options;
        run.speech = ServiceChoice{service};
        run.refinement = ServiceChoice{QStringLiteral("openai"), QStringLiteral("gpt-6.3-astra")};
        run.cleanupLevel = QStringLiteral("balanced");
        options.json = true;
        std::istringstream in;
        std::ostringstream out;
        std::ostringstream err;

        QCOMPARE(runHeadlessTranscribe({audio}, run, options, &settings, m_registry.get(), in, out, err, false), 0);
        QCOMPARE(m_script.cleanup.has_value(), astra);
        const QString finished = astra ? QStringLiteral("Cleaned words.") : QStringLiteral("Heard it.");
        QStringList lines = QString::fromStdString(out.str()).split(QLatin1Char('\n'), Qt::SkipEmptyParts);
        QCOMPARE(lines.size(), 2);
        const QJsonObject result = QJsonDocument::fromJson(lines.at(0).toUtf8()).object();
        QCOMPARE(result.value(QStringLiteral("file")).toString(), audio);
        QCOMPARE(result.value(QStringLiteral("ok")).toBool(), true);
        QCOMPARE(result.value(QStringLiteral("text")).toString(), finished);
        const QString saved = dir.filePath(QStringLiteral("memo-transcribed.txt"));
        QCOMPARE(result.value(QStringLiteral("saved")).toString(), saved);
        QCOMPARE(readFile(saved), finished);
        QCOMPARE(QJsonDocument::fromJson(lines.at(1).toUtf8()).object(),
                 QJsonObject({{QStringLiteral("summary"), true}, {QStringLiteral("files"), 1},
                              {QStringLiteral("succeeded"), 1}, {QStringLiteral("failed"), 0}}));
        QVERIFY(QString::fromStdString(err.str()).contains(QStringLiteral("saved ")));

        // Raw text to stdout, saved nowhere; the unreadable file fails alone.
        m_refinedWith.clear();
        options.json = false;
        options.printTranscripts = true;
        options.raw = true;
        options.destination = TranscriptDestination::None;
        out.str({});
        QCOMPARE(runHeadlessTranscribe({broken, audio}, run, options, &settings, m_registry.get(), in, out, err, false), 1);
        const QString printed = QString::fromStdString(out.str());
        QVERIFY2(printed.startsWith(QStringLiteral("# memo.wav\n\nheard ")), qPrintable(printed));
        QVERIFY(!printed.contains(QStringLiteral("broken.wav")));
        QVERIFY(!m_script.cleanup.has_value());
        QVERIFY(m_refinedWith.isEmpty());
        QVERIFY(QString::fromStdString(err.str()).contains(QStringLiteral("broken.wav: failed: ")));
        QVERIFY(!QFile::exists(dir.filePath(QStringLiteral("memo-transcribed (2).txt"))));
    }

    // A transcript stdout did not take, as on a full disk, fails the run.
    void headlessRunFailsWhenStdoutTakesNothing()
    {
        struct FullBuffer : std::streambuf {
            int overflow(int) override { return traits_type::eof(); }
        };
        QTemporaryDir dir;
        const QString audio = dir.filePath(QStringLiteral("memo.wav"));
        writeWav(audio);
        SettingsStore settings;
        RunOverrides run;
        run.speech = ServiceChoice{QStringLiteral("claude")};
        run.refinement = ServiceChoice{kNoRefinementProvider};
        HeadlessTranscribeOptions options;
        options.printTranscripts = true;
        options.destination = TranscriptDestination::None;
        std::istringstream in;
        FullBuffer full;
        std::ostream out(&full);
        std::ostringstream err;

        QCOMPARE(runHeadlessTranscribe({audio}, run, options, &settings, m_registry.get(), in, out, err, false), 1);
        QVERIFY(QString::fromStdString(err.str()).contains(QStringLiteral("Could not write to stdout")));
    }

    // `transcribe --profile` runs the profile's own refinement provider, with
    // the model it picked; `--refine` still replaces it.
    void headlessRunUsesTheProfilesServicesUnlessTold()
    {
        QString anthropicModel;
        m_registry->registerRefinementProvider({QStringLiteral("anthropic"), QStringLiteral("Anthropic")},
                                               [&anthropicModel](QObject *parent) {
                                                   auto *refiner = new FakeRefiner(parent);
                                                   refiner->providerId = QStringLiteral("anthropic");
                                                   refiner->autoComplete = true;
                                                   refiner->autoCompleteText = QStringLiteral("Anthropic heard it.");
                                                   connect(refiner, &TranscriptRefiner::completed, parent,
                                                           [refiner, &anthropicModel] {
                                                               anthropicModel = refiner->lastAnthropicModel;
                                                           });
                                                   return refiner;
                                               });
        QTemporaryDir dir;
        const QString audio = dir.filePath(QStringLiteral("memo.wav"));
        writeWav(audio);
        SettingsStore settings;
        AppSettings stored = settings.snapshot();
        stored.refinement.services.order = {QStringLiteral("openai")};
        stored.speech.services.order = {QStringLiteral("claude")};
        stored.refinement.writingProfiles[1].refinementFirst = ServiceChoice{QStringLiteral("anthropic"), QStringLiteral("claude-sonnet-5-5")};
        settings.applySnapshot(stored);
        RunOverrides run;
        HeadlessTranscribeOptions options;
        run.writingProfile = WritingProfile::Email;
        options.destination = TranscriptDestination::None;
        options.json = true;
        std::istringstream in;
        std::ostringstream out;
        std::ostringstream err;
        const auto text = [&out] {
            const QString first = QString::fromStdString(out.str()).section(QLatin1Char('\n'), 0, 0);
            return QJsonDocument::fromJson(first.toUtf8()).object().value(QStringLiteral("text")).toString();
        };

        QCOMPARE(runHeadlessTranscribe({audio}, run, options, &settings, m_registry.get(), in, out, err, false), 0);
        QCOMPARE(text(), QStringLiteral("Anthropic heard it."));
        QCOMPARE(anthropicModel, QStringLiteral("claude-sonnet-5-5"));

        run.refinement = ServiceChoice{QStringLiteral("openai")};
        out.str({});
        QCOMPARE(runHeadlessTranscribe({audio}, run, options, &settings, m_registry.get(), in, out, err, false), 0);
        QCOMPARE(text(), QStringLiteral("Heard it."));

        // A profile's speech service this build lacks is passed over for the
        // settings' one, not refused as an unknown --model.
        stored = settings.snapshot();
        stored.refinement.writingProfiles[1].speechFirst = ServiceChoice{QStringLiteral("local")};
        settings.applySnapshot(stored);
        out.str({});
        QCOMPARE(runHeadlessTranscribe({audio}, run, options, &settings, m_registry.get(), in, out, err, false), 0);
        QCOMPARE(text(), QStringLiteral("Heard it."));
    }

    // A transcript that could not be saved fails its file; a run that cannot
    // start says why instead of exiting quietly.
    void headlessRunFailsUnsavedTranscriptsAndRefusalsOutLoud()
    {
        QTemporaryDir dir;
        const QString audio = dir.filePath(QStringLiteral("memo.wav"));
        writeWav(audio);
        SettingsStore settings;
        RunOverrides run;
        HeadlessTranscribeOptions options;
        run.speech = ServiceChoice{QStringLiteral("claude")};
        run.refinement = ServiceChoice{QStringLiteral("none")};
        options.destination = TranscriptDestination::Folder;
        options.folder = dir.filePath(QStringLiteral("gone"));
        options.json = true;
        std::istringstream in;
        std::ostringstream out;
        std::ostringstream err;

        QCOMPARE(runHeadlessTranscribe({audio}, run, options, &settings, m_registry.get(), in, out, err, false), 1);
        QStringList lines = QString::fromStdString(out.str()).split(QLatin1Char('\n'), Qt::SkipEmptyParts);
        QCOMPARE(lines.size(), 2);
        const QJsonObject result = QJsonDocument::fromJson(lines.at(0).toUtf8()).object();
        QCOMPARE(result.value(QStringLiteral("ok")).toBool(), false);
        QVERIFY(result.value(QStringLiteral("error")).toString().startsWith(QStringLiteral("Could not save")));
        QCOMPARE(QJsonDocument::fromJson(lines.at(1).toUtf8()).object().value(QStringLiteral("failed")).toInt(), 1);
        QVERIFY(QString::fromStdString(err.str()).contains(QStringLiteral("memo.wav: failed: Could not save")));

        out.str({});
        err.str({});
        QCOMPARE(runHeadlessTranscribe({}, run, options, &settings, m_registry.get(), in, out, err, false), 2);
        QVERIFY(!err.str().empty());
        QVERIFY(QJsonDocument::fromJson(QByteArray::fromStdString(out.str())).object().value(QStringLiteral("summary")).toBool());

        // Files a run never reached did not succeed.
        out.str({});
        run.speech = ServiceChoice{QStringLiteral("nonexistent")};
        QCOMPARE(runHeadlessTranscribe({audio, audio}, run, options, &settings, m_registry.get(), in, out, err, false), 2);
        QCOMPARE(QJsonDocument::fromJson(QByteArray::fromStdString(out.str())).object().value(QStringLiteral("succeeded")).toInt(), 0);
    }

    // `transcribe -` names the piped audio stdin, fails on empty stdin, and
    // removes the spooled audio either way.
    void headlessRunReadsAudioFromStdin()
    {
        QTemporaryDir dir;
        QTemporaryDir spool;
        const auto restoreTemporaryFolder = redirectTemporaryFolder(spool.path());
        const QString audio = dir.filePath(QStringLiteral("memo.wav"));
        writeWav(audio);
        QFile wav(audio);
        QVERIFY(wav.open(QIODevice::ReadOnly));
        SpoolRecordingInput audioInput(wav.readAll().toStdString(), spool.path());
        std::istream in(&audioInput);
        SettingsStore settings;
        RunOverrides run;
        HeadlessTranscribeOptions options;
        run.speech = ServiceChoice{QStringLiteral("claude")};
        run.refinement = ServiceChoice{QStringLiteral("none")};
        options.destination = TranscriptDestination::Folder;
        options.folder = dir.path();
        options.json = true;
        std::ostringstream out;
        std::ostringstream err;

        QCOMPARE(runHeadlessTranscribe({kStdinFile}, run, options, &settings, m_registry.get(), in, out, err, false), 0);
        const QJsonObject result =
            QJsonDocument::fromJson(QByteArray::fromStdString(out.str().substr(0, out.str().find('\n')))).object();
        QCOMPARE(result.value(QStringLiteral("file")).toString(), QStringLiteral("-"));
        QCOMPARE(result.value(QStringLiteral("ok")).toBool(), true);
        QCOMPARE(result.value(QStringLiteral("saved")).toString(), dir.filePath(QStringLiteral("stdin-transcribed.txt")));
        QVERIFY2(QString::fromStdString(err.str()).contains(QStringLiteral("stdin: saved ")), err.str().c_str());
        // A log says once that stdin is being read.
        QCOMPARE(QString::fromStdString(err.str()).count(QStringLiteral("stdin: Reading")), 1);
        QCOMPARE(audioInput.spooled(), QStringList{QStringLiteral("stdin")});
        QVERIFY(QDir(spool.path()).isEmpty());

        SpoolRecordingInput emptyInput({}, spool.path());
        std::istream empty(&emptyInput);
        out.str({});
        err.str({});
        QCOMPARE(runHeadlessTranscribe({kStdinFile}, run, options, &settings, m_registry.get(), empty, out, err, false), 1);
        QCOMPARE(QString::fromStdString(err.str()), QStringLiteral("stdin: Reading the audio\u2026\nNo audio on stdin\n"));
        const QJsonObject summary = QJsonDocument::fromJson(QByteArray::fromStdString(out.str())).object();
        QCOMPARE(summary.value(QStringLiteral("failed")).toInt(), 1);
        QCOMPARE(summary.value(QStringLiteral("succeeded")).toInt(), 0);
        QCOMPARE(emptyInput.spooled(), QStringList{QStringLiteral("stdin")});
        QVERIFY(QDir(spool.path()).isEmpty());
    }

#ifdef Q_OS_UNIX
    // A disk that fills while stdin is spooled fails the run, rather than
    // transcribing what fit. A file size limit stands in for the full disk.
    void headlessRunFailsWhenStdinDoesNotFit()
    {
        QTemporaryDir spool;
        const auto restoreTemporaryFolder = redirectTemporaryFolder(spool.path());
        rlimit savedLimit{};
        QVERIFY(getrlimit(RLIMIT_FSIZE, &savedLimit) == 0);
        constexpr rlim_t kLimit = 64 * 1024;
        rlimit limit = savedLimit;
        limit.rlim_cur = kLimit;
        QVERIFY(setrlimit(RLIMIT_FSIZE, &limit) == 0);
        // Over the limit a write fails with EFBIG instead of ending the process.
        const auto savedXfsz = std::signal(SIGXFSZ, SIG_IGN);
        const auto restore = qScopeGuard([&] {
            std::signal(SIGXFSZ, savedXfsz);
            setrlimit(RLIMIT_FSIZE, &savedLimit);
        });
        // Fills the limit, then leaves a tail that only the last flush writes.
        SpoolRecordingInput tooLong(std::string(kLimit + 100, 'a'), spool.path());
        std::istream in(&tooLong);
        SettingsStore settings;
        RunOverrides run;
        HeadlessTranscribeOptions options;
        run.speech = ServiceChoice{QStringLiteral("claude")};
        run.refinement = ServiceChoice{QStringLiteral("none")};
        options.printTranscripts = true;
        options.destination = TranscriptDestination::None;
        std::ostringstream out;
        std::ostringstream err;

        QCOMPARE(runHeadlessTranscribe({kStdinFile}, run, options, &settings, m_registry.get(), in, out, err, false), 1);
        QVERIFY2(QString::fromStdString(err.str()).contains(QStringLiteral("\nCould not read stdin: ")),
                 err.str().c_str());
        QVERIFY(out.str().empty());
        QCOMPARE(tooLong.spooled(), QStringList{QStringLiteral("stdin")});
        QVERIFY(QDir(spool.path()).isEmpty());
    }
#endif

    // Subtitles are saved and printed in place of text, and fail a file whose
    // speech provider returned no timings with the window's reason.
    void headlessRunWritesSubtitlesOnlyFromTimings()
    {
        QTemporaryDir dir;
        const QString audio = dir.filePath(QStringLiteral("memo.wav"));
        writeWav(audio);
        SettingsStore settings;
        RunOverrides run;
        HeadlessTranscribeOptions options;
        run.speech = ServiceChoice{QStringLiteral("claude")};
        run.refinement = ServiceChoice{QStringLiteral("openai")};
        run.cleanupLevel = QStringLiteral("balanced");
        options.format = TranscriptFormat::Srt;
        options.printTranscripts = true;
        m_script.segments = {{0, 1000, QStringLiteral("heard words")}};
        std::istringstream in;
        std::ostringstream out;
        std::ostringstream err;

        QCOMPARE(runHeadlessTranscribe({audio}, run, options, &settings, m_registry.get(), in, out, err, false), 0);
        // Subtitles come from the timings, so nothing is refined.
        QVERIFY(m_refinedWith.isEmpty());
        const QString srt = QStringLiteral("1\n00:00:00,000 --> 00:00:01,000\nheard words");
        QFile saved(dir.filePath(QStringLiteral("memo-transcribed.srt")));
        QVERIFY(saved.open(QIODevice::ReadOnly));
        QCOMPARE(QString::fromUtf8(saved.readAll()), srt + QLatin1Char('\n'));
        QCOMPARE(QString::fromStdString(out.str()), srt + QLatin1Char('\n'));

        options.format = TranscriptFormat::WebVtt;
        options.printTranscripts = false;
        options.json = true;
        out.str({});
        QCOMPARE(runHeadlessTranscribe({audio}, run, options, &settings, m_registry.get(), in, out, err, false), 0);
        const QJsonObject vtt = QJsonDocument::fromJson(out.str().substr(0, out.str().find('\n')).c_str()).object();
        QCOMPARE(vtt.value(QStringLiteral("saved")).toString(), dir.filePath(QStringLiteral("memo-transcribed.vtt")));
        QCOMPARE(vtt.value(QStringLiteral("text")).toString(),
                 QStringLiteral("WEBVTT\n\n00:00:00.000 --> 00:00:01.000\nheard words"));

        m_script.segments.clear();
        options.format = TranscriptFormat::Srt;
        options.json = false;
        options.printTranscripts = true;
        out.str({});
        err.str({});
        QCOMPARE(runHeadlessTranscribe({audio}, run, options, &settings, m_registry.get(), in, out, err, false), 1);
        QVERIFY(out.str().empty());
        QVERIFY2(QString::fromStdString(err.str())
                     .contains(QStringLiteral("memo.wav: failed: Subtitles need timings, and Scripted returned none.")),
                 err.str().c_str());
        QVERIFY(!QFile::exists(dir.filePath(QStringLiteral("memo-transcribed (2).srt"))));
    }
};

SPEECHER_TEST_SUITE(headless_transcribe, HeadlessTranscribeTests)

#include "test_headless_transcribe.moc"
