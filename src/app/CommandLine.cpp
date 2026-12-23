#include "app/CommandLine.h"

#include "app/CliCommands.h"
#include "app/CliNames.h"
#include "app/ShellCompletions.h"
#include "core/Vocabulary.h"
#include "core/settings/SpokenLanguages.h"
#include "dictation/DictationTypes.h"
#include "providers/GptLiveProtocol.h"
#include "transcribe/FileTranscriptionSession.h"

#include <QFile>
#include <QFileInfo>

#include <functional>
#include <iostream>

namespace speecher {
namespace {

QStringList absolutePaths(const QStringList &paths)
{
    QStringList absolute;
    for (const QString &path : paths) {
        absolute << QFileInfo(path).absoluteFilePath();
    }
    return absolute;
}

// How long `listen --until-silence` waits without speech when given no
// seconds, and the least and most it takes.
constexpr double kDefaultUntilSilenceSeconds = 2;
constexpr double kMinUntilSilenceSeconds = 0.1;
constexpr int kMaxUntilSilenceSeconds = 3600;

// A Spoken Language a command line names, by code.
std::optional<QString> spokenLanguageNamed(const QString &value, QString *error)
{
    const QString code = value.trimmed().toLower();
    if (isKnownSpokenLanguage(code)) {
        return code;
    }
    *error = QStringLiteral("Unknown spoken language: %1 (expected a language code such as de, or auto)").arg(value);
    return std::nullopt;
}

// An output format a command line names: plain or html.
std::optional<OutputFormat> outputFormatNamed(const QString &value, QString *error)
{
    const std::optional<OutputFormat> format = outputFormatFromString(value);
    if (!format) {
        *error = QStringLiteral("Unknown output format: %1").arg(value.trimmed().toLower());
    }
    return format;
}

// The value of the option at index, the argument after it, which index moves
// to. Sets error when the option is the last argument.
std::optional<QString> optionValue(const QStringList &arguments, qsizetype &index, QString *error)
{
    if (index + 1 < arguments.size()) {
        return arguments.at(++index);
    }
    *error = QStringLiteral("%1 requires a value").arg(arguments.at(index));
    return std::nullopt;
}

// The value of a dictation option read wherever it is given, as --format,
// --profile and --language are, or nothing when it is not given. Sets error
// when it has no value.
std::optional<QString> dictationOptionValue(const QStringList &arguments, const QString &option, QString *error)
{
    qsizetype index = arguments.indexOf(option);
    return index < 0 ? std::nullopt : optionValue(arguments, index, error);
}

// The error for an option a command does not take. transcribe opens a
// window or runs headless, never as the daemon, and says so.
QString unknownOption(const QString &command, const QString &option)
{
    if (command == QStringLiteral("transcribe") && option == QStringLiteral("--daemon")) {
        return QStringLiteral("--daemon cannot be used with transcribe");
    }
    return QStringLiteral("Unknown %1 option: %2").arg(command, option);
}

// Reads a command's options as cliCommands() lists them, each through read
// with its value, or none for a flag or an optional value not given. With
// plain, the command takes plain arguments too, all of them after --, and -
// where it takes files, as stdin; without it, those are unknown options.
// Returns an error message for a usage mistake.
QString readCommandArguments(const QStringList &arguments,
                             const QString &command,
                             const std::function<QString(const QString &, const std::optional<QString> &)> &read,
                             const std::function<QString(const QString &)> &plain = {})
{
    // Only which options take a value; the parser needs no words to offer.
    static const CliOptions options = cliOptions({});
    CliCommand taken;
    for (const CliCommand &documented : cliCommands()) {
        if (documented.name == command) {
            taken = documented;
        }
    }
    const bool takesStdin = taken.arguments.paths == CliPaths::Files;
    bool optionsEnded = false;
    for (qsizetype index = 0; index < arguments.size(); ++index) {
        const QString argument = arguments.at(index);
        QString error;
        const bool isPlain =
            optionsEnded || !argument.startsWith(QLatin1Char('-')) || (takesStdin && argument == kStdinFile);
        if (plain && isPlain) {
            error = plain(argument);
        } else if (plain && argument == QStringLiteral("--")) {
            optionsEnded = true;
        } else if (!taken.options.contains(argument)) {
            return unknownOption(command, argument);
        } else if (options.value(argument).value) {
            if (const std::optional<QString> value = optionValue(arguments, index, &error)) {
                error = read(argument, value);
            }
        } else {
            std::optional<QString> value;
            // An optional value is the next argument unless that is another
            // option. A negative number is still the value, given wrong.
            if (options.value(argument).optionalValue && index + 1 < arguments.size()) {
                const QString next = arguments.at(index + 1);
                bool number = false;
                next.toDouble(&number);
                if (number || !next.startsWith(QLatin1Char('-'))) {
                    value = arguments.at(++index);
                }
            }
            error = read(argument, value);
        }
        if (!error.isEmpty()) {
            return error;
        }
    }
    return {};
}

// Adds the terms in --vocab-file's file to terms. Returns an error message
// when the file cannot be read.
QString addVocabularyFile(const QString &path, QStringList *terms)
{
    const std::optional<QStringList> read = readVocabularyFile(path);
    if (!read) {
        return QStringLiteral("Cannot read vocabulary file %1").arg(path);
    }
    *terms += *read;
    return {};
}

// Reads one of the choices transcribe and listen share, kSharedChoices, and
// its value into decision. Returns an error message for a usage mistake.
QString readSharedChoice(const QString &option, const QString &value, CommandLineDecision *decision)
{
    RunOverrides &overrides = decision->overrides;
    HeadlessTranscribeOptions &options = decision->headless;
    QString error;
    const auto choice = [&](const CliNames &choices, std::optional<QString> *target) {
        *target = storedId(choices, value);
        if (!*target) {
            error = QStringLiteral("Unknown %1 value: %2 (expected %3)")
                        .arg(option, value, cliNames(choices).join(QStringLiteral(", ")));
        }
    };
    if (option == QStringLiteral("--no-vocabulary")) {
        overrides.applyVocabulary = false;
    } else if (option == QStringLiteral("--raw")) {
        options.raw = true;
    } else if (option == QStringLiteral("--json")) {
        options.json = true;
    } else if (option == QStringLiteral("--model")) {
        // Checked against the registry once it exists; this only reads it.
        overrides.speech = ServiceChoice{value.toLower()};
    } else if (option == QStringLiteral("--refine")) {
        overrides.refinement = ServiceChoice{value.toLower()};
    } else if (option == QStringLiteral("--cleanup")) {
        choice(cleanupNames(), &overrides.cleanupLevel);
    } else if (option == QStringLiteral("--profile")) {
        overrides.writingProfile = writingProfileNamed(value, &error);
    } else if (option == QStringLiteral("--language")) {
        overrides.spokenLanguage = spokenLanguageNamed(value, &error);
    } else if (option == QStringLiteral("--tone")) {
        choice(toneNames(), &overrides.tone);
    } else if (option == QStringLiteral("--vocab-file")) {
        error = addVocabularyFile(value, &overrides.addedVocabulary);
    }
    return error;
}

// Reads --output's value into options. Returns an error message for a folder
// that does not exist.
QString readTranscriptDestination(const QString &value, HeadlessTranscribeOptions *options)
{
    const QString lowered = value.toLower();
    if (lowered == QStringLiteral("beside")) {
        options->destination = TranscriptDestination::BesideInput;
    } else if (lowered == QStringLiteral("none")) {
        options->destination = TranscriptDestination::None;
    } else if (QFileInfo(value).isDir()) {
        options->destination = TranscriptDestination::Folder;
        options->folder = QFileInfo(value).absoluteFilePath();
    } else {
        return QStringLiteral("--output folder does not exist: %1").arg(value);
    }
    return {};
}

// Finishes reading `speecher transcribe -`, which always runs headless and
// has no folder to save beside, so it saves nowhere unless given one. Returns
// an error message for a usage mistake.
QString finishStdinTranscribe(const QStringList &files, bool besideGiven, CommandLineDecision *decision)
{
    HeadlessTranscribeOptions &options = decision->headless;
    if (files.size() > 1) {
        return QStringLiteral("- reads stdin and must be the only file");
    }
    if (besideGiven) {
        return QStringLiteral("--output beside cannot be used with -, which has no folder");
    }
    if (options.destination == TranscriptDestination::BesideInput) {
        options.destination = TranscriptDestination::None;
    }
    if (!options.printTranscripts && !options.json && options.destination != TranscriptDestination::Folder) {
        return QStringLiteral("transcribe - needs --stdout, --json or --output <folder>");
    }
    decision->transcribeFiles = files;
    decision->mode = LaunchMode::TranscribeHeadless;
    return {};
}

// Reads `speecher transcribe`'s arguments. Returns an error message for a
// usage mistake.
QString parseTranscribeArguments(const QStringList &arguments, CommandLineDecision *decision)
{
    HeadlessTranscribeOptions &options = decision->headless;
    bool headless = false;
    bool besideGiven = false;
    QStringList files;
    const auto read = [&](const QString &option, const std::optional<QString> &value) -> QString {
        headless = true;
        if (kSharedChoices.contains(option)) {
            return readSharedChoice(option, value.value_or(QString()), decision);
        }
        if (option == QStringLiteral("--stdout")) {
            options.printTranscripts = true;
        } else if (option == QStringLiteral("--srt") || option == QStringLiteral("--vtt")) {
            const TranscriptFormat format =
                option == QStringLiteral("--srt") ? TranscriptFormat::Srt : TranscriptFormat::WebVtt;
            if (options.format != TranscriptFormat::Text && options.format != format) {
                return QStringLiteral("--srt and --vtt cannot be used together");
            }
            options.format = format;
        } else if (option == QStringLiteral("--output")) {
            besideGiven = value->toLower() == QStringLiteral("beside");
            return readTranscriptDestination(*value, &options);
        }
        return {};
    };
    const auto file = [&](const QString &argument) {
        files << argument;
        return QString();
    };
    if (const QString error = readCommandArguments(arguments, QStringLiteral("transcribe"), read, file);
        !error.isEmpty()) {
        return error;
    }
    if (options.raw && options.format != TranscriptFormat::Text) {
        return QStringLiteral("--raw cannot be used with --srt or --vtt, whose subtitles always come from the raw "
                              "transcript");
    }
    if (files.isEmpty()) {
        return QStringLiteral("transcribe needs at least one audio file");
    }
    if (files.contains(kStdinFile)) {
        return finishStdinTranscribe(files, besideGiven, decision);
    }
    decision->transcribeFiles = absolutePaths(files);
    if (!headless) {
        return {};
    }
    if (options.destination == TranscriptDestination::None && !options.printTranscripts && !options.json) {
        return QStringLiteral("--output none needs --stdout or --json, or the transcripts go nowhere");
    }
    for (const QString &path : std::as_const(decision->transcribeFiles)) {
        if (!QFileInfo(path).isReadable() || !QFileInfo(path).isFile()) {
            return QStringLiteral("Cannot read %1").arg(path);
        }
    }
    decision->mode = LaunchMode::TranscribeHeadless;
    return {};
}

// Reads `speecher listen`'s arguments. Returns an error message for a usage
// mistake.
QString parseListenArguments(const QStringList &arguments, CommandLineDecision *decision)
{
    const auto read = [&](const QString &option, const std::optional<QString> &value) {
        if (option != QStringLiteral("--until-silence")) {
            return readSharedChoice(option, value.value_or(QString()), decision);
        }
        double seconds = kDefaultUntilSilenceSeconds;
        if (value) {
            bool ok = false;
            seconds = value->toDouble(&ok);
            // Written so that nan, which fails every comparison, fails it.
            if (!(ok && seconds >= kMinUntilSilenceSeconds && seconds <= kMaxUntilSilenceSeconds)) {
                return QStringLiteral("--until-silence takes seconds from %1 to %2, not %3")
                    .arg(kMinUntilSilenceSeconds)
                    .arg(kMaxUntilSilenceSeconds)
                    .arg(*value);
            }
        }
        decision->untilSilenceMs = int(seconds * 1000);
        return QString();
    };
    if (const QString error = readCommandArguments(arguments, QStringLiteral("listen"), read); !error.isEmpty()) {
        return error;
    }
    decision->mode = LaunchMode::ListenHeadless;
    return {};
}

// Reads `speecher live`'s arguments. Returns an error message for a usage
// mistake.
QString parseLiveArguments(const QStringList &arguments, CommandLineDecision *decision)
{
    LiveOptions &live = decision->live;
    bool rateGiven = false;
    bool lingerGiven = false;
    const auto read = [&](const QString &option, const std::optional<QString> &value) -> QString {
        if (option == QStringLiteral("--json")) {
            live.json = true;
        } else if (option == QStringLiteral("--protocol")) {
            live.hostProtocol = true;
            if (*value != QStringLiteral("jsonl")) {
                return QStringLiteral("Unknown --protocol value: %1 (expected jsonl)").arg(*value);
            }
        } else if (option == QStringLiteral("--accept-slow")) {
            live.session.acceptSlowSession = true;
        } else if (option == QStringLiteral("--echo-cancel")) {
            live.echoCancel = true;
        } else if (option == QStringLiteral("--voice")) {
            live.session.voice = value->toLower();
            if (!gptLiveVoices().contains(live.session.voice)) {
                return QStringLiteral("Unknown --voice value: %1 (expected %2)")
                    .arg(*value, gptLiveVoices().join(QStringLiteral(", ")));
            }
        } else if (option == QStringLiteral("--instructions")) {
            live.session.instructions = *value;
        } else if (option == QStringLiteral("--instructions-file")) {
            QFile file(*value);
            if (!file.open(QIODevice::ReadOnly)) {
                return QStringLiteral("Cannot read instructions file %1").arg(*value);
            }
            live.session.instructions = QString::fromUtf8(file.readAll()).trimmed();
        } else if (option == QStringLiteral("--audio-out")) {
            live.audioOut = *value;
            if (live.audioOut != kStdinFile && !QFileInfo(QFileInfo(live.audioOut).absolutePath()).isDir()) {
                return QStringLiteral("--audio-out folder does not exist: %1").arg(live.audioOut);
            }
        } else if (option == QStringLiteral("--rate")) {
            bool ok = false;
            live.stdinRate = value->toInt(&ok);
            rateGiven = true;
            if (!ok || live.stdinRate < 8000 || live.stdinRate > 48000) {
                return QStringLiteral("--rate takes a sample rate from 8000 to 48000, not %1").arg(*value);
            }
        } else if (option == QStringLiteral("--linger")) {
            lingerGiven = true;
            bool ok = false;
            const int seconds = value->toInt(&ok);
            live.lingerMs = seconds * 1000;
            if (!ok || seconds < 1 || seconds > 600) {
                return QStringLiteral("--linger takes seconds from 1 to 600, not %1").arg(*value);
            }
        }
        return {};
    };
    const auto input = [&](const QString &argument) {
        if (!live.input.isEmpty()) {
            return QStringLiteral("live takes one audio file, or -");
        }
        live.input = argument;
        return QString();
    };
    if (const QString error = readCommandArguments(arguments, QStringLiteral("live"), read, input);
        !error.isEmpty()) {
        return error;
    }
    if (live.hostProtocol) {
        if (!live.input.isEmpty()) {
            return QStringLiteral("--protocol jsonl takes its audio from stdin's commands, not %1").arg(live.input);
        }
        if (live.audioOut == kStdinFile) {
            return QStringLiteral("--protocol jsonl writes its events to stdout, so --audio-out - cannot");
        }
        if (lingerGiven) {
            return QStringLiteral("--linger is for a file or -; --protocol jsonl runs until the host ends it");
        }
        decision->mode = LaunchMode::LiveHeadless;
        return {};
    }
    if (live.input.isEmpty()) {
        return QStringLiteral("live needs an audio file, or - for raw PCM on stdin");
    }
    if (rateGiven && live.input != kStdinFile) {
        return QStringLiteral("--rate is for -, raw PCM on stdin; a file says its own rate");
    }
    if (live.json && live.audioOut == kStdinFile) {
        return QStringLiteral("--json and --audio-out - would both write to stdout");
    }
    if (live.input != kStdinFile) {
        live.input = QFileInfo(live.input).absoluteFilePath();
        if (!QFileInfo(live.input).isFile() || !QFileInfo(live.input).isReadable()) {
            return QStringLiteral("Cannot read %1").arg(live.input);
        }
    }
    decision->mode = LaunchMode::LiveHeadless;
    return {};
}

// Reads `speecher vocabulary`'s arguments. Returns an error message for a
// usage mistake.
QString parseVocabularyArguments(const QStringList &arguments, CommandLineDecision *decision)
{
    if (arguments.isEmpty()) {
        return QStringLiteral("vocabulary needs a command: add");
    }
    if (arguments.first().toLower() != QStringLiteral("add")) {
        return QStringLiteral("Unknown vocabulary command: %1 (expected add)").arg(arguments.first());
    }
    QStringList terms;
    bool optionsEnded = false;
    for (const QString &argument : arguments.mid(1)) {
        if (!optionsEnded && argument == QStringLiteral("--")) {
            optionsEnded = true;
            continue;
        }
        if (!optionsEnded && argument.startsWith(QLatin1Char('-'))) {
            return QStringLiteral("Unknown vocabulary add option: %1 (put -- before a term that starts with -)")
                .arg(argument);
        }
        if (argument.simplified().isEmpty()) {
            return QStringLiteral("vocabulary add cannot save a blank term");
        }
        terms << argument;
    }
    if (terms.isEmpty()) {
        return QStringLiteral("vocabulary add needs at least one term");
    }
    decision->mode = LaunchMode::RunCli;
    decision->ipcCommand = IpcCommand::AddVocabulary;
    decision->vocabularyTerms = terms;
    return {};
}

// Reads `speecher meetings`'s subcommand and options. Returns an error message
// for a usage mistake.
QString parseMeetingsArguments(const QStringList &arguments, CommandLineDecision *decision)
{
    const QString subcommand = arguments.value(0).toLower();
    if (subcommand != QStringLiteral("start") && subcommand != QStringLiteral("status")
        && subcommand != QStringLiteral("stop")) {
        return QStringLiteral("meetings needs start, status or stop");
    }
    const auto read = [&](const QString &option, const std::optional<QString> &value) -> QString {
        if (option == QStringLiteral("--to")) {
            if (value->isEmpty()) {
                return QStringLiteral("--to requires a file");
            }
            if (QFileInfo(*value).isDir()) {
                return QStringLiteral("--to needs a file, not a folder: %1").arg(*value);
            }
            decision->recordPath = QFileInfo(*value).absoluteFilePath();
        } else if (option == QStringLiteral("--name")) {
            decision->recordTitle = value->trimmed();
        } else if (option == QStringLiteral("--mic-only")) {
            decision->recordMicrophoneOnly = true;
        } else if (option == QStringLiteral("--vocab-file")) {
            return addVocabularyFile(*value, &decision->vocabularyTerms);
        } else if (option == QStringLiteral("--json")) {
            decision->json = true;
        }
        return {};
    };
    if (const QString error = readCommandArguments(arguments.mid(1), QStringLiteral("meetings ") + subcommand, read);
        !error.isEmpty()) {
        return error;
    }
    decision->ipcCommand = subcommand == QStringLiteral("start") ? IpcCommand::RecordStart
        : subcommand == QStringLiteral("status")                 ? IpcCommand::RecordStatus
                                                                 : IpcCommand::RecordStop;
    return {};
}

// Reads `speecher history`'s words and options. Returns an error message
// for a usage mistake.
QString parseHistoryArguments(const QStringList &arguments, CommandLineDecision *decision)
{
    HistorySearch &search = decision->historySearch;
    QStringList words;
    const auto read = [&](const QString &option, const std::optional<QString> &value) -> QString {
        if (option == QStringLiteral("--json")) {
            decision->json = true;
        } else if (option == QStringLiteral("--kind")) {
            search.kind = value->toLower();
            if (!kHistoryKinds.contains(search.kind)) {
                return QStringLiteral("Unknown --kind value: %1 (expected dictation, file or recording)").arg(*value);
            }
        } else if (option == QStringLiteral("--since")) {
            search.since = QDate::fromString(*value, Qt::ISODate);
            if (!search.since.isValid()) {
                return QStringLiteral("--since takes a date as yyyy-mm-dd, not %1").arg(*value);
            }
        } else if (option == QStringLiteral("--limit")) {
            bool ok = false;
            search.limit = value->toInt(&ok);
            if (!ok || search.limit < 1 || search.limit > 1000) {
                return QStringLiteral("--limit takes a number from 1 to 1000, not %1").arg(*value);
            }
        }
        return {};
    };
    const auto word = [&](const QString &argument) {
        words << argument;
        return QString();
    };
    if (const QString error = readCommandArguments(arguments, QStringLiteral("history"), read, word);
        !error.isEmpty()) {
        return error;
    }
    search.text = words.join(QLatin1Char(' '));
    decision->ipcCommand = IpcCommand::History;
    return {};
}

// Reads `speecher status`'s options. Returns an error message for a usage
// mistake.
QString parseStatusArguments(const QStringList &arguments, CommandLineDecision *decision)
{
    decision->ipcCommand = IpcCommand::Status;
    return readCommandArguments(arguments, QStringLiteral("status"), [&](const QString &option, const auto &) {
        if (option == QStringLiteral("--json")) {
            decision->json = true;
        } else {
            decision->ipcCommand = IpcCommand::WatchStatus;
        }
        return QString();
    });
}

// Reads `speecher providers`' options. Returns an error message for a usage
// mistake.
QString parseProvidersArguments(const QStringList &arguments, CommandLineDecision *decision)
{
    decision->mode = LaunchMode::ListProviders;
    return readCommandArguments(arguments, QStringLiteral("providers"), [&](const QString &, const auto &) {
        decision->json = true;
        return QString();
    });
}

// Reads what the process is for into decision, after --version and --help.
// Returns an error message for a usage mistake.
QString parseArguments(const QStringList &arguments, CommandLineDecision *decision)
{
    const QString verb = arguments.size() >= 2 ? arguments.at(1).trimmed().toLower() : QString();
    if (verb == QStringLiteral("completions")) {
        decision->mode = LaunchMode::Exit;
        return printCompletions(arguments.mid(2));
    }
    // Before the dictation options below, which vocabulary does not take.
    if (verb == QStringLiteral("vocabulary")) {
        return parseVocabularyArguments(arguments.mid(2), decision);
    }
    const bool isCliCommand = verb == QStringLiteral("toggle")
        || verb == QStringLiteral("start")
        || verb == QStringLiteral("stop")
        || verb == QStringLiteral("cancel")
        || verb == QStringLiteral("status")
        || verb == QStringLiteral("last")
        || verb == QStringLiteral("history")
        || verb == QStringLiteral("settings")
        || verb == QStringLiteral("setup")
        || verb == QStringLiteral("meetings")
        || verb == QStringLiteral("quit");
    decision->startListening = arguments.contains(QStringLiteral("--start-listening"));
    decision->showSettings = arguments.contains(QStringLiteral("--show-settings"));
    decision->showSetup = arguments.contains(QStringLiteral("--show-setup"));

    QString error;
    RunOverrides &overrides = decision->overrides;
    if (const std::optional<QString> format = dictationOptionValue(arguments, QStringLiteral("--format"), &error)) {
        overrides.outputFormat = outputFormatNamed(*format, &error);
    }
    if (!error.isEmpty()) {
        return error;
    }
    // transcribe and listen read their own --profile and --language.
    if (verb != QStringLiteral("transcribe") && verb != QStringLiteral("listen")) {
        if (const std::optional<QString> profile =
                dictationOptionValue(arguments, QStringLiteral("--profile"), &error)) {
            overrides.writingProfile = writingProfileNamed(*profile, &error);
        }
        if (!error.isEmpty()) {
            return error;
        }
        if (const std::optional<QString> language =
                dictationOptionValue(arguments, QStringLiteral("--language"), &error)) {
            overrides.spokenLanguage = spokenLanguageNamed(*language, &error);
        }
        if (!error.isEmpty()) {
            return error;
        }
        overrides.silent = arguments.mid(0, arguments.indexOf(QStringLiteral("--"))).contains(QStringLiteral("--silent"));
        if (overrides.silent && !QStringList{{}, QStringLiteral("en"), QStringLiteral("auto")}.contains(overrides.spokenLanguage.value_or(QString()))) {
            return QStringLiteral("--silent reads English only");
        }
    }

    if (isCliCommand) {
        if (verb != QStringLiteral("toggle") && verb != QStringLiteral("start")) {
            const char *misplaced = overrides.outputFormat ? "--format"
                : overrides.writingProfile                 ? "--profile"
                : overrides.spokenLanguage                 ? "--language"
                : overrides.silent                         ? "--silent"
                                                           : nullptr;
            if (misplaced) {
                return QStringLiteral("%1 can only be used with toggle or start").arg(QLatin1String(misplaced));
            }
        }
        decision->mode = LaunchMode::RunCli;
        if (verb == QStringLiteral("meetings")) {
            return parseMeetingsArguments(arguments.mid(2), decision);
        }
        if (verb == QStringLiteral("status")) {
            return parseStatusArguments(arguments.mid(2), decision);
        }
        if (verb == QStringLiteral("history")) {
            return parseHistoryArguments(arguments.mid(2), decision);
        }
        // The other verbs are their commands' names.
        decision->ipcCommand = verb == QStringLiteral("settings") ? IpcCommand::ShowSettings
            : verb == QStringLiteral("setup")                     ? IpcCommand::ShowSetup
                                                                  : ipcCommandNamed(verb).value();
        return {};
    }

    decision->mode = arguments.contains(QStringLiteral("--daemon"))
        ? LaunchMode::RunDaemon
        : LaunchMode::RunGui;
    if (verb == QStringLiteral("transcribe")) {
        error = parseTranscribeArguments(arguments.mid(2), decision);
        if (!error.isEmpty() || decision->mode == LaunchMode::TranscribeHeadless) {
            return error;
        }
    } else if (verb == QStringLiteral("listen")) {
        return parseListenArguments(arguments.mid(2), decision);
    } else if (verb == QStringLiteral("live")) {
        return parseLiveArguments(arguments.mid(2), decision);
    } else if (verb == QStringLiteral("providers")) {
        return parseProvidersArguments(arguments.mid(2), decision);
    } else {
        QStringList files;
        for (const QString &argument : arguments.mid(1)) {
            if (isAudioFile(argument)) {
                files << argument;
            }
        }
        // A mistyped command would open the app, and a script would wait on it.
        const QString first = arguments.value(1);
        if (files.isEmpty() && !first.isEmpty() && !first.startsWith(QLatin1Char('-')) && !QFileInfo::exists(first)) {
            return QStringLiteral("No such command or file: %1").arg(first);
        }
        decision->transcribeFiles = absolutePaths(files);
    }
    if (!decision->transcribeFiles.isEmpty()) {
        decision->mode = LaunchMode::RunGui;
    }
    return {};
}

} // namespace

CommandLineDecision parseCommandLine(const QStringList &arguments, const QString &logPath)
{
    // After --, an argument is a term or a file, never one of these.
    const QStringList options = arguments.mid(0, arguments.indexOf(QStringLiteral("--")));
    if (options.contains(QStringLiteral("--version"))) {
        std::cout << "speecher " << SPEECHER_VERSION << " (build " << SPEECHER_BUILD_NUMBER << ")\n";
        std::cout << "log " << logPath.toStdString() << "\n";
        return {LaunchMode::Exit};
    }

    if (options.contains(QStringLiteral("--help")) || options.contains(QStringLiteral("-h"))) {
        std::cout << cliHelpText().toStdString();
        return {LaunchMode::Exit};
    }

    CommandLineDecision decision;
    if (const QString error = parseArguments(arguments, &decision); !error.isEmpty()) {
        std::cerr << error.toStdString() << "\n\n"
                  << cliHelpText().toStdString();
        return {LaunchMode::Exit, 2};
    }
    return decision;
}

QStringList updateRelaunchArguments(const QStringList &arguments)
{
    const QString daemon = QStringLiteral("--daemon");
    return arguments.contains(daemon) ? QStringList{daemon} : QStringList{};
}

bool opensSetupAtLaunch(const CommandLineDecision &decision, bool setupPending)
{
    return decision.showSetup || (setupPending && decision.mode != LaunchMode::RunDaemon);
}

#if defined(Q_OS_LINUX) || defined(Q_OS_MACOS) || defined(Q_OS_WIN)
bool quitOnLastWindowClosed(LaunchMode)
{
    return false;
}
#else
bool quitOnLastWindowClosed(LaunchMode mode)
{
    return mode != LaunchMode::RunDaemon;
}
#endif

} // namespace speecher
