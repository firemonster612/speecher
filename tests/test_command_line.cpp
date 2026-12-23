#include "common/test_suites.h"

#include "app/CommandLine.h"
#include "app/ProvidersCommand.h"
#include "core/SettingsStore.h"

#include <QDir>
#include <QFile>
#include <QScopeGuard>
#include <QTemporaryDir>

#include <iostream>
#include <sstream>
#include <utility>

using namespace speecher;

class CommandLineTests : public QObject {
    Q_OBJECT

private slots:
    void init()
    {
        SettingsStore().raw().clear();
    }

    // A fresh profile opens setup on a plain launch, but --daemon shows no
    // window by itself; the daemon a CLI command starts for setup asks for it.
    void onlyALaunchWithAWindowOpensPendingSetup()
    {
        const auto launch = [](const QStringList &arguments) {
            return parseCommandLine(QStringList{QStringLiteral("speecher")} + arguments, {});
        };
        QVERIFY(opensSetupAtLaunch(launch({}), true));
        QVERIFY(!opensSetupAtLaunch(launch({}), false));
        QVERIFY(!opensSetupAtLaunch(launch({QStringLiteral("--daemon")}), true));
        QVERIFY(opensSetupAtLaunch(launch({QStringLiteral("--daemon"), QStringLiteral("--show-setup")}), false));
    }

    // speecher history reads its words and options; a wrong one is a usage
    // mistake.
    void historyReadsItsSearch()
    {
        const auto parse = [](const QStringList &arguments) {
            return parseCommandLine(QStringList{QStringLiteral("speecher"), QStringLiteral("history")} + arguments, {});
        };
        const CommandLineDecision search = parse({QStringLiteral("retry"), QStringLiteral("--kind"),
                                                  QStringLiteral("file"), QStringLiteral("loop"),
                                                  QStringLiteral("--since"), QStringLiteral("2026-11-01"),
                                                  QStringLiteral("--limit"), QStringLiteral("5"),
                                                  QStringLiteral("--json"), QStringLiteral("--"),
                                                  QStringLiteral("--literal")});
        QCOMPARE(search.mode, LaunchMode::RunCli);
        QCOMPARE(search.ipcCommand, IpcCommand::History);
        QVERIFY(search.json);
        QCOMPARE(search.historySearch, (HistorySearch{QStringLiteral("retry loop --literal"), QStringLiteral("file"),
                                                      QDate(2026, 11, 1), 5}));
        QCOMPARE(parse({}).historySearch, HistorySearch{});
        for (const QStringList &wrong : {QStringList{QStringLiteral("--kind"), QStringLiteral("call")},
                                         QStringList{QStringLiteral("--since"), QStringLiteral("yesterday")},
                                         QStringList{QStringLiteral("--limit"), QStringLiteral("0")},
                                         QStringList{QStringLiteral("--delete")}}) {
            QCOMPARE(parse(wrong).exitCode, 2);
        }
    }

#if defined(Q_OS_LINUX) || defined(Q_OS_WIN)
    void anUpdateRelaunchDropsStartupActions()
    {
        QCOMPARE(updateRelaunchArguments({QStringLiteral("--daemon"),
                                          QStringLiteral("--start-listening"),
                                          QStringLiteral("--format"),
                                          QStringLiteral("plain"),
                                          QStringLiteral("--profile"),
                                          QStringLiteral("custom_deleted"),
                                          QStringLiteral("--language"),
                                          QStringLiteral("de"),
                                          QStringLiteral("--show-settings"),
                                          QStringLiteral("--show-setup")}),
                 QStringList({QStringLiteral("--daemon")}));
        QCOMPARE(updateRelaunchArguments({QStringLiteral("transcribe"), QStringLiteral("memo.wav")}),
                 QStringList());
        QCOMPARE(updateRelaunchArguments({QStringLiteral("memo.wav")}), QStringList());
    }

    void audioFileArgumentsOpenTheTranscribePage()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString audio = dir.filePath(QStringLiteral("memo.wav"));
        const QString notes = dir.filePath(QStringLiteral("notes.txt"));
        for (const auto &[path, bytes] : {std::pair{audio, QByteArrayLiteral("RIFF\0\0\0\0WAVEfmt ")},
                                          std::pair{notes, QByteArrayLiteral("plain text")}}) {
            QFile file(path);
            QVERIFY(file.open(QIODevice::WriteOnly));
            file.write(bytes);
        }

        // What a file manager's "Open with" passes: bare paths, of which only
        // the audio is taken.
        const CommandLineDecision opened = parseCommandLine(
            {QStringLiteral("speecher"), audio, notes}, {});
        QCOMPARE(opened.mode, LaunchMode::RunGui);
        QCOMPARE(opened.transcribeFiles, QStringList{audio});

        const CommandLineDecision verb = parseCommandLine(
            {QStringLiteral("speecher"), QStringLiteral("transcribe"), QStringLiteral("later.mp3")}, {});
        QCOMPARE(verb.mode, LaunchMode::RunGui);
        QCOMPARE(verb.transcribeFiles, QStringList{QDir::current().absoluteFilePath(QStringLiteral("later.mp3"))});
    }

    void transcribeOptionsRunWithoutAWindow()
    {
        QTemporaryDir dir;
        const QString audio = dir.filePath(QStringLiteral("memo.wav"));
        QFile file(audio);
        QVERIFY(file.open(QIODevice::WriteOnly));
        file.close();
        const auto parse = [&audio](QStringList options) {
            return parseCommandLine(QStringList{QStringLiteral("speecher"), QStringLiteral("transcribe")} + options
                                        + QStringList{audio},
                                    {});
        };

        const CommandLineDecision decision = parse({QStringLiteral("--cleanup"), QStringLiteral("light"),
                                                    QStringLiteral("--profile"), QStringLiteral("ai-coding"),
                                                    QStringLiteral("--tone"), QStringLiteral("very-casual"),
                                                    QStringLiteral("--refine"), QStringLiteral("none"),
                                                    QStringLiteral("--output"), dir.path(),
                                                    QStringLiteral("--no-vocabulary"), QStringLiteral("--json")});
        QCOMPARE(decision.mode, LaunchMode::TranscribeHeadless);
        QCOMPARE(decision.transcribeFiles, QStringList{audio});
        QCOMPARE(decision.overrides.cleanupLevel, std::optional(QStringLiteral("light_cleanup")));
        QCOMPARE(decision.overrides.writingProfile, std::optional(QStringLiteral("ai_coding")));
        QCOMPARE(decision.overrides.tone, std::optional(QStringLiteral("very_casual")));
        QCOMPARE(decision.overrides.refinement, std::optional(ServiceChoice{QStringLiteral("none")}));
        QCOMPARE(decision.headless.destination, TranscriptDestination::Folder);
        QCOMPARE(decision.headless.folder, dir.path());
        QVERIFY(!decision.overrides.applyVocabulary);
        QVERIFY(decision.headless.json);
        QCOMPARE(parse({QStringLiteral("--headless")}).mode, LaunchMode::TranscribeHeadless);
        // Without options the files still open in the window.
        QCOMPARE(parse({}).mode, LaunchMode::RunGui);

        QCOMPARE(parse({QStringLiteral("--srt")}).headless.format, TranscriptFormat::Srt);
        QCOMPARE(parse({QStringLiteral("--vtt"), QStringLiteral("--vtt")}).headless.format, TranscriptFormat::WebVtt);
        QCOMPARE(parse({QStringLiteral("--output"), QStringLiteral("NONE"), QStringLiteral("--stdout")})
                     .headless.destination,
                 TranscriptDestination::None);
        QCOMPARE(parse({QStringLiteral("--output"), QStringLiteral("none"), QStringLiteral("--json")}).mode,
                 LaunchMode::TranscribeHeadless);
        QCOMPARE(parse({QStringLiteral("--cleanup"), QStringLiteral("Medium")}).overrides.cleanupLevel,
                 std::optional(QStringLiteral("balanced")));
        // After --, everything is a file, even a name that looks like an option.
        const QString dashed = dir.filePath(QStringLiteral("--memo.wav"));
        QFile dashedFile(dashed);
        QVERIFY(dashedFile.open(QIODevice::WriteOnly));
        dashedFile.close();
        const CommandLineDecision ended = parseCommandLine(
            {QStringLiteral("speecher"), QStringLiteral("transcribe"), QStringLiteral("--json"),
             QStringLiteral("--"), dashed},
            {});
        QCOMPARE(ended.mode, LaunchMode::TranscribeHeadless);
        QCOMPARE(ended.transcribeFiles, QStringList{dashed});

        // - reads stdin, always headless, saving nowhere unless given a folder.
        const auto parseStdin = [](QStringList options) {
            return parseCommandLine(QStringList{QStringLiteral("speecher"), QStringLiteral("transcribe")} + options, {});
        };
        const CommandLineDecision piped = parseStdin({QStringLiteral("--stdout"), QStringLiteral("-")});
        QCOMPARE(piped.mode, LaunchMode::TranscribeHeadless);
        QCOMPARE(piped.transcribeFiles, QStringList{QStringLiteral("-")});
        QCOMPARE(piped.headless.destination, TranscriptDestination::None);
        QCOMPARE(parseStdin({QStringLiteral("--output"), dir.path(), QStringLiteral("-")}).headless.destination,
                 TranscriptDestination::Folder);
        for (const QStringList &mistake : {QStringList{QStringLiteral("-")},
                                           QStringList{QStringLiteral("--headless"), QStringLiteral("-")},
                                           QStringList{QStringLiteral("--stdout"), QStringLiteral("--output"),
                                                       QStringLiteral("beside"), QStringLiteral("-")},
                                           QStringList{QStringLiteral("--output"), QStringLiteral("none"),
                                                       QStringLiteral("-")},
                                           QStringList{QStringLiteral("--stdout"), QStringLiteral("-"), audio}}) {
            QCOMPARE(parseStdin(mistake).exitCode, 2);
        }

        for (const QStringList &mistake : {QStringList{QStringLiteral("--cleanup"), QStringLiteral("extreme")},
                                           QStringList{QStringLiteral("--tone"), QStringLiteral("notes")},
                                           QStringList{QStringLiteral("--frobnicate")},
                                           QStringList{QStringLiteral("--daemon")},
                                           QStringList{QStringLiteral("--srt"), QStringLiteral("--vtt")},
                                           QStringList{QStringLiteral("--vtt"), QStringLiteral("--raw")},
                                           QStringList{QStringLiteral("--output"), dir.filePath(QStringLiteral("nowhere"))},
                                           // Nothing would keep the transcript.
                                           QStringList{QStringLiteral("--output"), QStringLiteral("none")}}) {
            const CommandLineDecision refused = parse(mistake);
            QCOMPARE(refused.mode, LaunchMode::Exit);
            QCOMPARE(refused.exitCode, 2);
        }
        QCOMPARE(parseCommandLine({QStringLiteral("speecher"), QStringLiteral("transcribe"), QStringLiteral("--json")}, {})
                     .exitCode,
                 2);
        QCOMPARE(parseCommandLine({QStringLiteral("speecher"), QStringLiteral("transcribe"), QStringLiteral("--json"),
                                   dir.filePath(QStringLiteral("missing.wav"))},
                                  {})
                     .exitCode,
                 2);
    }

    // listen takes transcribe's choices and --until-silence, with or without
    // its seconds; the --profile and --language it reads are its own.
    void listenTakesTranscribesChoicesAndASilenceTimeout()
    {
        const auto parse = [](QStringList options) {
            return parseCommandLine(QStringList{QStringLiteral("speecher"), QStringLiteral("listen")} + options, {});
        };

        const CommandLineDecision decision =
            parse({QStringLiteral("--until-silence"), QStringLiteral("1.5"), QStringLiteral("--refine"),
                   QStringLiteral("none"), QStringLiteral("--profile"), QStringLiteral("ai-coding"),
                   QStringLiteral("--language"), QStringLiteral("de"), QStringLiteral("--tone"),
                   QStringLiteral("formal"), QStringLiteral("--raw"), QStringLiteral("--json")});
        QCOMPARE(decision.mode, LaunchMode::ListenHeadless);
        QCOMPARE(decision.untilSilenceMs, std::optional(1500));
        QCOMPARE(decision.overrides.refinement, std::optional(ServiceChoice{QStringLiteral("none")}));
        QCOMPARE(decision.overrides.writingProfile, std::optional(QStringLiteral("ai_coding")));
        QCOMPARE(decision.overrides.spokenLanguage, std::optional(QStringLiteral("de")));
        QCOMPARE(decision.overrides.tone, std::optional(QStringLiteral("formal")));
        QVERIFY(decision.headless.raw);
        QVERIFY(decision.headless.json);

        QCOMPARE(parse({}).mode, LaunchMode::ListenHeadless);
        QCOMPARE(parse({}).untilSilenceMs, std::nullopt);

        QTemporaryDir dir;
        const QString vocabulary = dir.filePath(QStringLiteral("terms.txt"));
        QFile vocabularyFile(vocabulary);
        QVERIFY(vocabularyFile.open(QIODevice::WriteOnly));
        vocabularyFile.write("readSharedChoice\nSpeecher CLI\n");
        vocabularyFile.close();
        QCOMPARE(parse({QStringLiteral("--vocab-file"), vocabulary, QStringLiteral("--vocab-file"), vocabulary})
                     .overrides.addedVocabulary,
                 QStringList({QStringLiteral("readSharedChoice"), QStringLiteral("Speecher CLI"),
                              QStringLiteral("readSharedChoice"), QStringLiteral("Speecher CLI")}));
        QCOMPARE(parse({QStringLiteral("--until-silence")}).untilSilenceMs, std::optional(2000));
        QCOMPARE(parse({QStringLiteral("--until-silence"), QStringLiteral("--no-vocabulary")}).untilSilenceMs,
                 std::optional(2000));

        for (const QStringList &mistake : {QStringList{QStringLiteral("--until-silence"), QStringLiteral("soon")},
                                           QStringList{QStringLiteral("--until-silence"), QStringLiteral("0.05")},
                                           QStringList{QStringLiteral("--until-silence"), QStringLiteral("nan")},
                                           QStringList{QStringLiteral("--until-silence"), QStringLiteral("7200")},
                                           QStringList{QStringLiteral("--stdout")},
                                           QStringList{QStringLiteral("--output"), QStringLiteral("none")},
                                           QStringList{QStringLiteral("memo.wav")},
                                           QStringList{QStringLiteral("--vocab-file"), dir.filePath(QStringLiteral("missing.txt"))}}) {
            const CommandLineDecision refused = parse(mistake);
            QCOMPARE(refused.mode, LaunchMode::Exit);
            QCOMPARE(refused.exitCode, 2);
        }

        // A negative number is the seconds, refused for its range.
        std::ostringstream usage;
        std::streambuf *const stderrBuffer = std::cerr.rdbuf(usage.rdbuf());
        const auto restoreStderr = qScopeGuard([stderrBuffer] { std::cerr.rdbuf(stderrBuffer); });
        QCOMPARE(parse({QStringLiteral("--until-silence"), QStringLiteral("-1")}).exitCode, 2);
        QVERIFY2(QString::fromStdString(usage.str())
                     .startsWith(QStringLiteral("--until-silence takes seconds from 0.1 to 3600, not -1\n")),
                 usage.str().c_str());
    }

    // providers takes --json and nothing else. Its table and its JSON say
    // unknown, or null, for what nobody has checked.
    void providersPrintsATableOrJson()
    {
        const auto parse = [](QStringList options) {
            return parseCommandLine(QStringList{QStringLiteral("speecher"), QStringLiteral("providers")} + options,
                                    {});
        };
        QCOMPARE(parse({}).mode, LaunchMode::ListProviders);
        QVERIFY(!parse({}).json);
        QVERIFY(parse({QStringLiteral("--json")}).json);
        {
            std::ostringstream usage;
            std::streambuf *const stderrBuffer = std::cerr.rdbuf(usage.rdbuf());
            const auto restoreStderr = qScopeGuard([stderrBuffer] { std::cerr.rdbuf(stderrBuffer); });
            QCOMPARE(parse({QStringLiteral("--table")}).exitCode, 2);
            QVERIFY(QString::fromStdString(usage.str()).startsWith(QStringLiteral("Unknown providers option: --table\n")));
        }

        const QList<ProviderReport> reports{
            {QStringLiteral("codex"), ProviderRole::Speech, QStringLiteral("ChatGPT Codex"), true, true},
            {QStringLiteral("local"), ProviderRole::Refinement, QStringLiteral("Local Runner"), false, true,
             std::nullopt, false, QStringLiteral("Ollama isn't running.")},
        };
        std::ostringstream json;
        printProviderReports(reports, true, json);
        // The apostrophe stays out of the raw strings: moc reads one there as
        // a character literal and loses the slots that follow.
        QCOMPARE(QString::fromStdString(json.str()),
                 QStringLiteral(R"([{"configured":true,"id":"codex","label":"ChatGPT Codex","problem":null,)"
                                R"("role":"speech","signedIn":null,"signsIn":true,"usable":null},)"
                                R"({"configured":true,"id":"local","label":"Local Runner",)"
                                "\"problem\":\"Ollama isn't running.\","
                                R"("role":"refinement","signedIn":null,)"
                                R"("signsIn":false,"usable":false}])"
                                "\n"));
        std::ostringstream table;
        printProviderReports(reports, false, table);
        QCOMPARE(QString::fromStdString(table.str()),
                 QStringLiteral("Role        ID     Name           Configured  Signed in  Usable   Problem\n"
                                "Speech      codex  ChatGPT Codex  Yes         Unknown    Unknown\n"
                                "Refinement  local  Local Runner   Yes         -          No       "
                                "Ollama isn't running.\n"));
    }

    // meetings' subcommands go to the running Speecher; --to is made absolute
    // and --vocab-file read here, where the shell's directory is known.
    void meetingsIsSentToTheRunningSpeecher()
    {
        const auto parse = [](QStringList arguments) {
            return parseCommandLine(QStringList{QStringLiteral("speecher"), QStringLiteral("meetings")} + arguments, {});
        };

        const CommandLineDecision start =
            parse({QStringLiteral("start"), QStringLiteral("--to"), QStringLiteral("call.md"), QStringLiteral("--mic-only")});
        QCOMPARE(start.mode, LaunchMode::RunCli);
        QCOMPARE(start.ipcCommand, IpcCommand::RecordStart);
        QCOMPARE(start.recordPath, QDir::current().absoluteFilePath(QStringLiteral("call.md")));
        QVERIFY(start.recordMicrophoneOnly);
        QCOMPARE(parse({QStringLiteral("start")}).recordPath, QString());
        QVERIFY(!parse({QStringLiteral("start")}).recordMicrophoneOnly);
        QCOMPARE(parse({QStringLiteral("start"), QStringLiteral("--name"), QStringLiteral(" Weekly sync ")}).recordTitle,
                 QStringLiteral("Weekly sync"));
        QCOMPARE(parse({QStringLiteral("start")}).recordTitle, QString());
        QCOMPARE(parse({QStringLiteral("start"), QStringLiteral("--name")}).exitCode, 2);
        QTemporaryDir dir;
        const QString vocabulary = dir.filePath(QStringLiteral("terms.txt"));
        QFile vocabularyFile(vocabulary);
        QVERIFY(vocabularyFile.open(QIODevice::WriteOnly));
        vocabularyFile.write("readSharedChoice\n# a comment\nSpeecher CLI\n");
        vocabularyFile.close();
        QCOMPARE(parse({QStringLiteral("start"), QStringLiteral("--vocab-file"), vocabulary}).vocabularyTerms,
                 QStringList({QStringLiteral("readSharedChoice"), QStringLiteral("Speecher CLI")}));
        const CommandLineDecision status = parse({QStringLiteral("status"), QStringLiteral("--json")});
        QCOMPARE(status.ipcCommand, IpcCommand::RecordStatus);
        QVERIFY(status.json);
        QCOMPARE(parse({QStringLiteral("stop")}).ipcCommand, IpcCommand::RecordStop);

        std::ostringstream usage;
        std::streambuf *const stderrBuffer = std::cerr.rdbuf(usage.rdbuf());
        const auto restoreStderr = qScopeGuard([stderrBuffer] { std::cerr.rdbuf(stderrBuffer); });
        for (const QStringList &mistake : {QStringList{},
                                           QStringList{QStringLiteral("pause")},
                                           QStringList{QStringLiteral("start"), QStringLiteral("--to")},
                                           QStringList{QStringLiteral("start"), QStringLiteral("--to"), QDir::tempPath()},
                                           QStringList{QStringLiteral("start"), QStringLiteral("--json")},
                                           QStringList{QStringLiteral("start"), QStringLiteral("--vocab-file")},
                                           QStringList{QStringLiteral("start"), QStringLiteral("--vocab-file"),
                                                       dir.filePath(QStringLiteral("missing.txt"))},
                                           QStringList{QStringLiteral("status"), QStringLiteral("--vocab-file"), vocabulary},
                                           QStringList{QStringLiteral("stop"), QStringLiteral("--to"), QStringLiteral("a.md")},
                                           QStringList{QStringLiteral("status"), QStringLiteral("--profile"),
                                                       QStringLiteral("ai-coding")}}) {
            const CommandLineDecision refused = parse(mistake);
            QCOMPARE(refused.mode, LaunchMode::Exit);
            QCOMPARE(refused.exitCode, 2);
        }
    }

    // status --watch keeps asking the running Speecher; --json goes with
    // either.
    void statusTakesJsonAndWatch()
    {
        const auto parse = [](QStringList options) {
            return parseCommandLine(QStringList{QStringLiteral("speecher"), QStringLiteral("status")} + options, {});
        };
        QCOMPARE(parse({}).ipcCommand, IpcCommand::Status);
        QVERIFY(!parse({}).json);
        QVERIFY(parse({QStringLiteral("--json")}).json);
        const CommandLineDecision watch = parse({QStringLiteral("--watch"), QStringLiteral("--json")});
        QCOMPARE(watch.mode, LaunchMode::RunCli);
        QCOMPARE(watch.ipcCommand, IpcCommand::WatchStatus);
        QVERIFY(watch.json);

        std::ostringstream usage;
        std::streambuf *const stderrBuffer = std::cerr.rdbuf(usage.rdbuf());
        const auto restoreStderr = qScopeGuard([stderrBuffer] { std::cerr.rdbuf(stderrBuffer); });
        QCOMPARE(parse({QStringLiteral("--follow")}).exitCode, 2);
        QVERIFY(QString::fromStdString(usage.str()).startsWith(QStringLiteral("Unknown status option: --follow\n")));
    }

    // Every usage mistake prints its message, then --help, and exits 2. An
    // option given last, without its value, says so the same way everywhere.
    void usageMistakesPrintTheMessageThenHelp()
    {
        std::ostringstream usage;
        std::streambuf *const stderrBuffer = std::cerr.rdbuf(usage.rdbuf());
        const auto restoreStderr = qScopeGuard([stderrBuffer] { std::cerr.rdbuf(stderrBuffer); });
        const QList<std::pair<QStringList, QString>> mistakes{
            {{QStringLiteral("start"), QStringLiteral("--format")}, QStringLiteral("--format requires a value")},
            {{QStringLiteral("listen"), QStringLiteral("--tone")}, QStringLiteral("--tone requires a value")},
            {{QStringLiteral("transcribe"), QStringLiteral("--output")}, QStringLiteral("--output requires a value")},
            {{QStringLiteral("meetings"), QStringLiteral("start"), QStringLiteral("--to")},
             QStringLiteral("--to requires a value")},
            {{QStringLiteral("status"), QStringLiteral("--format"), QStringLiteral("html")},
             QStringLiteral("--format can only be used with toggle or start")},
            {{QStringLiteral("start"), QStringLiteral("--silent"), QStringLiteral("--language"), QStringLiteral("de")},
             QStringLiteral("--silent reads English only")},
            // Rather than open the app, which a script would wait on.
            {{QStringLiteral("record"), QStringLiteral("start")}, QStringLiteral("No such command or file: record")},
        };
        for (const auto &[arguments, message] : mistakes) {
            usage.str({});
            QCOMPARE(parseCommandLine(QStringList{QStringLiteral("speecher")} + arguments, {}).exitCode, 2);
            QVERIFY2(QString::fromStdString(usage.str()).startsWith(message + QStringLiteral("\n\nUsage: speecher")),
                     usage.str().c_str());
        }
    }

    void onlyToggleAndStartDictateSilently()
    {
        const auto parse = [](const QStringList &arguments) {
            return parseCommandLine(QStringList{QStringLiteral("speecher")} + arguments, {});
        };
        const QString silent = QStringLiteral("--silent");
        QVERIFY(parse({QStringLiteral("toggle"), silent}).overrides.silent);
        QVERIFY(parse({QStringLiteral("start"), silent}).overrides.silent);
        QVERIFY(!parse({QStringLiteral("toggle")}).overrides.silent);
        QCOMPARE(parse({QStringLiteral("stop"), silent}).exitCode, 2);
    }

    void toggleStartAndTranscribeTakeASpokenLanguage()
    {
        const auto parse = [](const QStringList &arguments) {
            return parseCommandLine(QStringList{QStringLiteral("speecher")} + arguments, {});
        };
        QCOMPARE(parse({QStringLiteral("toggle"), QStringLiteral("--language"), QStringLiteral("DE")})
                     .overrides.spokenLanguage,
                 std::optional(QStringLiteral("de")));
        QCOMPARE(parse({QStringLiteral("start"), QStringLiteral("--language"), QStringLiteral("auto")})
                     .overrides.spokenLanguage,
                 std::optional(QStringLiteral("auto")));
        QTemporaryDir dir;
        const QString audio = dir.filePath(QStringLiteral("memo.wav"));
        QFile file(audio);
        QVERIFY(file.open(QIODevice::WriteOnly));
        file.close();
        QCOMPARE(parse({QStringLiteral("transcribe"), QStringLiteral("--language"), QStringLiteral("fr"), audio})
                     .overrides.spokenLanguage,
                 std::optional(QStringLiteral("fr")));
        for (const QStringList &mistake :
             {QStringList{QStringLiteral("toggle"), QStringLiteral("--language"), QStringLiteral("klingon")},
              QStringList{QStringLiteral("status"), QStringLiteral("--language"), QStringLiteral("de")}}) {
            const CommandLineDecision refused = parse(mistake);
            QCOMPARE(refused.mode, LaunchMode::Exit);
            QCOMPARE(refused.exitCode, 2);
        }
    }

    void toggleAndStartTakeAWritingProfile()
    {
        SettingsStore settings;
        AppSettings draft = settings.snapshot();
        // Created as "Stand up", since renamed.
        draft.refinement.writingProfiles.append({QStringLiteral("custom_stand_up"), QStringLiteral("balanced"),
                                                 QStringLiteral("none"), {}, QStringLiteral("Daily sync")});
        settings.applySnapshot(draft);
        const auto parse = [](const QStringList &arguments) {
            return parseCommandLine(QStringList{QStringLiteral("speecher")} + arguments, {});
        };
        const auto profile = [&parse](const QString &value) {
            return parse({QStringLiteral("toggle"), QStringLiteral("--profile"), value})
                .overrides.writingProfile;
        };

        const CommandLineDecision toggle = parse({QStringLiteral("toggle"), QStringLiteral("--profile"),
                                                  QStringLiteral("Email")});
        QCOMPARE(toggle.mode, LaunchMode::RunCli);
        QCOMPARE(toggle.overrides.writingProfile, std::optional(WritingProfile::Email));
        const CommandLineDecision start = parse({QStringLiteral("start"), QStringLiteral("--profile"),
                                                 QStringLiteral("AI-Coding"), QStringLiteral("--format"),
                                                 QStringLiteral("html")});
        QCOMPARE(start.overrides.writingProfile, std::optional(WritingProfile::AiCoding));
        QCOMPARE(start.overrides.outputFormat, std::optional(OutputFormat::Html));
        QCOMPARE(profile(QStringLiteral("ai coding")), std::optional(WritingProfile::AiCoding));
        QCOMPARE(profile(QStringLiteral("Daily Sync")), std::optional(QStringLiteral("custom_stand_up")));
        QCOMPARE(profile(QStringLiteral("daily-sync")), std::optional(QStringLiteral("custom_stand_up")));
        QVERIFY(!profile(QStringLiteral("stand-up")));
        // What toggle and start pass on to the daemon they start.
        QCOMPARE(parse({QStringLiteral("--daemon"), QStringLiteral("--start-listening"), QStringLiteral("--profile"),
                        QStringLiteral("custom_stand_up")})
                     .overrides.writingProfile,
                 std::optional(QStringLiteral("custom_stand_up")));

        // A custom profile named like a built-in makes that name ambiguous.
        draft.refinement.writingProfiles.append({QStringLiteral("custom_email"), QStringLiteral("balanced"),
                                                 QStringLiteral("none"), {}, QStringLiteral("Email")});
        settings.applySnapshot(draft);
        for (const QStringList &mistake : {QStringList{QStringLiteral("toggle"), QStringLiteral("--profile"),
                                                       QStringLiteral("email")},
                                           QStringList{QStringLiteral("toggle"), QStringLiteral("--profile"),
                                                       QStringLiteral("poetry")},
                                           QStringList{QStringLiteral("start"), QStringLiteral("--profile")},
                                           QStringList{QStringLiteral("status"), QStringLiteral("--profile"),
                                                       QStringLiteral("work")}}) {
            const CommandLineDecision refused = parse(mistake);
            QCOMPARE(refused.mode, LaunchMode::Exit);
            QCOMPARE(refused.exitCode, 2);
        }
    }

    // Every argument after `vocabulary add` is a term; none is a dictation option.
    void vocabularyAddIsAClientCommand()
    {
        const auto parse = [](QStringList arguments) {
            return parseCommandLine(QStringList{QStringLiteral("speecher"), QStringLiteral("vocabulary")} + arguments,
                                    {});
        };
        const CommandLineDecision decision =
            parse({QStringLiteral("add"), QStringLiteral("FileTranscriptionSession"), QStringLiteral("Speecher CLI")});
        QCOMPARE(decision.mode, LaunchMode::RunCli);
        QCOMPARE(decision.ipcCommand, IpcCommand::AddVocabulary);
        QCOMPARE(decision.vocabularyTerms,
                 QStringList({QStringLiteral("FileTranscriptionSession"), QStringLiteral("Speecher CLI")}));
        QCOMPARE(parse({QStringLiteral("add"), QStringLiteral("--"), QStringLiteral("-fsanitize")}).vocabularyTerms,
                 QStringList({QStringLiteral("-fsanitize")}));
        // Not even the options every command takes.
        for (const QString &term : {QStringLiteral("--version"), QStringLiteral("--help"), QStringLiteral("-h"),
                                    QStringLiteral("--daemon")}) {
            const CommandLineDecision escaped = parse({QStringLiteral("add"), QStringLiteral("--"), term});
            QCOMPARE(escaped.mode, LaunchMode::RunCli);
            QCOMPARE(escaped.vocabularyTerms, QStringList({term}));
        }

        std::ostringstream usage;
        std::streambuf *const stderrBuffer = std::cerr.rdbuf(usage.rdbuf());
        const auto restoreStderr = qScopeGuard([stderrBuffer] { std::cerr.rdbuf(stderrBuffer); });
        for (const QStringList &mistake : {QStringList{},
                                           QStringList{QStringLiteral("list")},
                                           QStringList{QStringLiteral("add")},
                                           QStringList{QStringLiteral("add"), QStringLiteral(" ")},
                                           QStringList{QStringLiteral("add"), QStringLiteral("--")},
                                           QStringList{QStringLiteral("add"), QStringLiteral("-fsanitize")},
                                           QStringList{QStringLiteral("add"), QStringLiteral("KWin"),
                                                       QStringLiteral("--profile"), QStringLiteral("ai-coding")}}) {
            const CommandLineDecision refused = parse(mistake);
            QCOMPARE(refused.mode, LaunchMode::Exit);
            QCOMPARE(refused.exitCode, 2);
        }
    }

    void quitIsAClientCommand()
    {
        const CommandLineDecision decision = parseCommandLine(
            {QStringLiteral("speecher"), QStringLiteral("quit")}, {});
        QCOMPARE(decision.mode, LaunchMode::RunCli);
        QCOMPARE(decision.ipcCommand, IpcCommand::Quit);
    }
#endif
};

SPEECHER_TEST_SUITE(command_line, CommandLineTests)

#include "test_command_line.moc"
