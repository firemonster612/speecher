#include "app/CommandLine.h"

#include "app/ProviderSetup.h"
#include "app/ShellCompletions.h"
#include "core/ProviderTable.h"
#include "core/Vocabulary.h"
#include "core/settings/SettingsCodecs.h"
#include "core/settings/SpokenLanguages.h"
#include "dictation/DictationTypes.h"
#include "providers/GptLiveProtocol.h"
#include "providers/ProviderRegistry.h"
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

const char kHelp[] = R"(Usage: speecher [command] [options]

Commands (sent to the running Speecher):
  toggle | start | stop    control dictation
  cancel                   throw away the dictation in progress
  status [--json] [--watch]
                           print the dictation state; --json prints one
                           object with the recording as record status --json
                           has it, or false; --watch prints a line now and on
                           each change until Ctrl-C, and waits for a Speecher
                           to start when none runs
  last                     print the last transcript, or History's newest
  history [<words>] [--kind <kind>] [--since <day>] [--limit <n>] [--json]
                           print what History kept that holds every word,
                           newest first: 20, or up to 1000 with --limit;
                           --kind is dictation, file or recording, --since a
                           yyyy-mm-dd day. Deleting is in the History page
  vocabulary add [--] <terms...>
                           save the terms to the custom vocabulary
  settings | setup         open settings or the setup assistant
  quit                     quit the running Speecher

  transcribe <files...>    open the files in the Transcribe window
  <audio files...>         the same, as a file manager's "Open with" does

Transcribe without a window, printing the results:
  speecher transcribe [options] <files...>
  --headless               transcribe with the settings' choices; any option
                           below also implies it
  --model <id>             speech provider: %1
  --no-vocabulary          skip the custom vocabulary and corrections
  --vocab-file <path>      add the file's terms, one per line, to the custom
                           vocabulary for this run, even with
                           --no-vocabulary; # starts a comment line
  --refine <id|none>       refinement provider: %2, none
  --cleanup <level>        %3
  --profile <name>         writing profile; seeds its services, cleanup and
                           tone: %4
  --tone <name>            %5
  --language <code>        spoken language: a code such as de, or auto
  --output <beside|none|DIR>
                           where to save <name>-transcribed.txt (default
                           beside); none needs --stdout or --json
  -                        as the only file, read the audio from stdin; needs
                           --stdout, --json or --output DIR, and saves as
                           stdin-transcribed.txt
  --stdout                 also print each transcript
  --raw                    print and save the raw transcript, not the refined one
  --srt | --vtt            save and print SRT or WebVTT subtitles instead, from
                           the raw transcript; only local models that time
                           their segments, such as Whisper, give timings
  --json                   print one JSON object per file, then a summary
  Exit status: 0 all files transcribed, 1 some failed, 2 usage error.

Record from the microphone once and print what was said:
  speecher listen [options]
  --until-silence [seconds]
                           also stop after this much silence once speech has
                           started (default 2); Ctrl-C, and Enter at a
                           terminal, always stop, keeping what was said
  Takes --model, --no-vocabulary, --vocab-file, --refine, --cleanup,
  --profile, --tone, --language, --raw and --json as transcribe does; --json
  prints one object.
  Exit status: 0 transcript printed, 1 failed or heard no speech, 2 usage
  error.

Talk with GPT-Live, ChatGPT's voice model, with the Codex ChatGPT sign-in:
  speecher live [options] <file | ->
  speecher live --protocol jsonl [options]
  <file>                   an audio file, sent as fast as it was spoken
  -                        raw 16-bit mono PCM on stdin, streamed at the
                           pace it was spoken
  --rate <hz>              stdin's sample rate (default 24000)
  --voice <name>           the assistant's voice, fixed for the session:
                           juniper (default), breeze, cove, ember, maple,
                           arbor, spruce, vale, sol
  --instructions <text>    how the assistant should behave
  --instructions-file <path>
                           the same, from a file
  --audio-out <file|->     write the assistant's audio as a WAV file, or as
                           raw 24 kHz 16-bit mono PCM to stdout with -
  --json                   print a JSON object a line for each event:
                           session.started, user.transcript.delta,
                           user.turn, assistant.transcript.delta,
                           assistant.turn, assistant.audio (base64 PCM, left
                           out with --audio-out), usage, session.closed and
                           error
  --linger <seconds>       once the input has all gone out, how long to wait
                           with nothing said before closing (default 30)
  --protocol jsonl         a long session for a host app: commands on stdin
                           and events on stdout, one JSON object a line, as
                           docs/live-protocol.md describes
  --echo-cancel            take the assistant's audio, as played, out of
                           the input, so it does not hear itself
  --accept-slow            keep a session GPT-Live runs at half speed,
                           rather than calling again
  Without --json, prints "user: ..." and "assistant: ..." for each turn.
  Exit status: 0 the session ran and closed, 1 it failed, 2 usage error.

Check which speech and refinement services can work:
  speecher providers [--json]
                           list each provider: configured, signed in and
                           usable, as Speecher's settings judge them; asks the
                           running Speecher, and asks no server, so a sign-in
                           nothing has seen is unknown
  --json                   print a JSON array of objects instead of a table

Record a call into a file, in the running Speecher (started if needed):
  speecher record start [--to <file>] [--name <title>] [--mic-only] [--vocab-file <path>]
                           record the microphone as "me" and system audio
                           as "them", and print the file's path once the
                           speech provider is connected, or exit with
                           status 1 and no file;
                           each utterance is appended as one line,
                           "[hh:mm:ss] me: text" or "[hh:mm:ss] them: text"
                           (default file: <name>-<yyyy-mm-dd-hhmm>.md, or
                           .txt, in the folder Recordings saves to)
  --name <title>           the recording's name in History and its file's
  --mic-only               record the microphone alone, without system audio
  --vocab-file <path>      add the file's terms to the custom vocabulary for
                           this recording, as transcribe does
  speecher record status [--json]
                           print the file, duration and streams; exit status
                           1 when not recording
  speecher record stop     write the last utterance, then print the file;
                           exit status 1 when the recording missed something,
                           which it says on stderr

Complete speecher's commands and options in a shell:
  speecher completions bash|zsh|fish
                           print the shell's completion script; it asks
                           speecher for the profile, tone and cleanup names
                           each time it completes them

Options:
  --format plain|html      output format for toggle and start
  --profile <name>         writing profile for toggle and start: %4
  --language <code>        spoken language for toggle and start: a code such
                           as de, or auto
  --daemon                 run without a window
  --version                print the version
  --help                   print this help
)";

// Each stored id and the name the command line gives it. Made from the ids
// rather than the settings labels, so renaming a label never changes the
// command line.
using CliNames = QList<std::pair<QString, QString>>;

// The cleanup levels the command line names by how much they change.
const QHash<QString, QString> kCleanupCliNames{{QStringLiteral("light_cleanup"), QStringLiteral("light")},
                                               {QStringLiteral("balanced"), QStringLiteral("medium")},
                                               {QStringLiteral("strong_polish"), QStringLiteral("high")}};

// The built-in ids, each named by its id with - for _ unless renamed says
// otherwise.
CliNames cliNamesFor(const QStringList &builtIn, const QHash<QString, QString> &renamed = {})
{
    CliNames names;
    for (const QString &id : builtIn) {
        names.append({id, renamed.value(id, QString(id).replace(QLatin1Char('_'), QLatin1Char('-')))});
    }
    return names;
}

CliNames cleanupNames()
{
    return cliNamesFor(kBuiltInCleanupLevels, kCleanupCliNames);
}

CliNames toneNames()
{
    return cliNamesFor(kBuiltInTones);
}

QStringList cliNames(const CliNames &choices)
{
    QStringList names;
    for (const auto &[id, name] : choices) {
        names << name;
    }
    return names;
}

// Alphabetical: the registry orders providers by label.
QStringList sortedProviderIds(const QList<ProviderDescriptor> &providers)
{
    QStringList ids = providerIds(providers);
    ids.sort();
    return ids;
}

// A Writing Profile as the command line names it: a built-in's label or a
// custom profile's name.
struct NamedProfile {
    QString id;
    QString label;
};

// The built-in profiles, then the custom ones the settings hold.
QList<NamedProfile> writingProfiles()
{
    const QList<WritingProfileSettings> saved = SettingsCodecs().writingProfileSettings();
    QList<NamedProfile> profiles;
    for (const WritingProfileSettings &builtIn : defaultWritingProfileSettings()) {
        profiles.append({builtIn.profile, writingProfileLabel(builtIn.profile, {})});
    }
    for (const WritingProfileSettings &profile : saved) {
        if (!isBuiltInWritingProfile(profile.profile)) {
            profiles.append({profile.profile, profile.name});
        }
    }
    return profiles;
}

// The profiles' current names, for --help and errors. A name with a space is
// quoted, as a shell needs it.
QString writingProfileNames(const QList<NamedProfile> &profiles)
{
    QStringList names;
    for (const NamedProfile &profile : profiles) {
        names << (profile.label.contains(QLatin1Char(' ')) ? QStringLiteral("\"%1\"").arg(profile.label)
                                                           : profile.label);
    }
    return names.join(QStringLiteral(", "));
}

// A profile's name as the command line gives it: its words joined by -, so
// no shell splits it. --profile takes this or the name itself, in any case.
QString writingProfileCliName(const QString &label)
{
    return label.simplified().replace(QLatin1Char(' '), QLatin1Char('-'));
}

// The profiles a command-line value names by their current name, in any case,
// or that name with - between words.
QList<NamedProfile> writingProfilesNamed(const QList<NamedProfile> &profiles, const QString &value)
{
    const QString wanted = value.trimmed().toLower();
    QList<NamedProfile> matches;
    for (const NamedProfile &profile : profiles) {
        const QString name = profile.label.simplified().toLower();
        if (!name.isEmpty() && (wanted == name || wanted == writingProfileCliName(name))) {
            matches << profile;
        }
    }
    return matches;
}

// The id of the Writing Profile a command-line value names: a profile's name,
// as writingProfilesNamed matches it. Failing that, an exact id, which is how
// a command hands the profile to the daemon it starts. Sets error when the
// value names no profile or more than one.
std::optional<QString> writingProfileNamed(const QString &value, QString *error)
{
    const QList<NamedProfile> profiles = writingProfiles();
    const QList<NamedProfile> matches = writingProfilesNamed(profiles, value);
    if (matches.size() == 1) {
        return matches.first().id;
    }
    if (matches.size() > 1) {
        QStringList described;
        for (const NamedProfile &match : std::as_const(matches)) {
            described << QStringLiteral("%1 (%2)").arg(match.label,
                                                       isBuiltInWritingProfile(match.id) ? QStringLiteral("built-in")
                                                                                         : QStringLiteral("custom"));
        }
        *error = QStringLiteral("Writing profile %1 matches more than one profile: %2. Rename one of them.")
                     .arg(value, described.join(QStringLiteral(", ")));
        return std::nullopt;
    }
    for (const NamedProfile &profile : profiles) {
        if (profile.id == value) {
            return profile.id;
        }
    }
    *error = QStringLiteral("Unknown writing profile: %1 (expected %2)").arg(value, writingProfileNames(profiles));
    return std::nullopt;
}

// The name `completions --list profiles` offers for each profile, one that
// --profile takes for it alone: its command-line name, or its id where
// another profile has that name too or the name starts with -, as --help
// and --version do, which the command line reads before --profile.
QStringList writingProfileCompletions()
{
    const QList<NamedProfile> profiles = writingProfiles();
    QStringList names;
    for (const NamedProfile &profile : profiles) {
        const QString name = writingProfileCliName(profile.label);
        if (name.isEmpty()) {
            continue;
        }
        if (!name.startsWith(QLatin1Char('-')) && writingProfilesNamed(profiles, name).size() == 1) {
            names << name;
        } else if (writingProfilesNamed(profiles, profile.id).isEmpty()) {
            names << profile.id;
        }
    }
    return names;
}

// Lists the providers from the registry the app builds; registering creates
// no provider, so this is cheap and needs no credentials.
QString helpText()
{
    ProviderRegistry registry;
    registerProviders(registry, nullptr, nullptr);
    const QString separator = QStringLiteral(", ");
    return QString::fromUtf8(kHelp)
        .arg(sortedProviderIds(registry.speechProviders()).join(separator),
             sortedProviderIds(registry.refinementProviders()).join(separator),
             cliNames(cleanupNames()).join(separator),
             writingProfileNames(writingProfiles()),
             cliNames(toneNames()).join(separator));
}

// The option values that come with this build rather than from the settings,
// so a completion script carries them.
struct CompletionChoices {
    QStringList speechProviders;
    QStringList refinementProviders;
    QStringList spokenLanguages;
};

// The choices a completion script carries, from the same registry as --help.
CompletionChoices completionChoices()
{
    ProviderRegistry registry;
    registerProviders(registry, nullptr, nullptr);
    return {sortedProviderIds(registry.speechProviders()), sortedProviderIds(registry.refinementProviders()),
            knownSpokenLanguages()};
}

const QStringList kHistoryKinds{QStringLiteral("dictation"), QStringLiteral("file"), QStringLiteral("recording")};

// The options toggle and start take, and the choices transcribe and listen share.
const QStringList kDictationChoices{QStringLiteral("--format"), QStringLiteral("--profile"),
                                    QStringLiteral("--language")};
const QStringList kSharedChoices{QStringLiteral("--model"),   QStringLiteral("--no-vocabulary"),
                                 QStringLiteral("--vocab-file"), QStringLiteral("--refine"),
                                 QStringLiteral("--cleanup"), QStringLiteral("--profile"),
                                 QStringLiteral("--tone"),    QStringLiteral("--language"),
                                 QStringLiteral("--raw"),     QStringLiteral("--json")};

// Every option --help documents, by name. Only the words offered come from
// choices, so the parser, which reads which options take a value, passes none.
CliOptions cliOptions(const CompletionChoices &choices)
{
    const CliOption flag;
    // Words of the person's own, so nothing is offered for them.
    const CliOption text{CliValues{}};
    const CliOption file{CliValues{{}, {}, CliPaths::Files}};
    return {
        {QStringLiteral("--format"), {CliValues{{QStringLiteral("plain"), QStringLiteral("html")}}}},
        {QStringLiteral("--profile"), {CliValues{{}, kCompletionProfiles}}},
        {QStringLiteral("--language"), {CliValues{choices.spokenLanguages}}},
        {QStringLiteral("--daemon"), flag},
        {QStringLiteral("--version"), flag},
        {QStringLiteral("--help"), flag},
        {QStringLiteral("--json"), flag},
        {QStringLiteral("--watch"), flag},
        {QStringLiteral("--kind"), {CliValues{kHistoryKinds}}},
        {QStringLiteral("--since"), text},
        {QStringLiteral("--limit"), text},
        {QStringLiteral("--headless"), flag},
        {QStringLiteral("--model"), {CliValues{choices.speechProviders}}},
        {QStringLiteral("--no-vocabulary"), flag},
        {QStringLiteral("--vocab-file"), file},
        {QStringLiteral("--refine"), {CliValues{choices.refinementProviders + QStringList{kNoRefinementProvider}}}},
        {QStringLiteral("--cleanup"), {CliValues{{}, kCompletionCleanupLevels}}},
        {QStringLiteral("--tone"), {CliValues{{}, kCompletionTones}}},
        {QStringLiteral("--output"),
         {CliValues{{QStringLiteral("beside"), QStringLiteral("none")}, {}, CliPaths::Folders}}},
        {QStringLiteral("--stdout"), flag},
        {QStringLiteral("--raw"), flag},
        {QStringLiteral("--srt"), flag},
        {QStringLiteral("--vtt"), flag},
        // Its seconds are optional, so nothing is offered for them.
        {QStringLiteral("--until-silence"), {std::nullopt, true}},
        {QStringLiteral("--to"), file},
        {QStringLiteral("--name"), text},
        {QStringLiteral("--mic-only"), flag},
        {QStringLiteral("--voice"), {CliValues{gptLiveVoices()}}},
        {QStringLiteral("--instructions"), text},
        {QStringLiteral("--instructions-file"), file},
        {QStringLiteral("--audio-out"), {CliValues{{kStdinFile}, {}, CliPaths::Files}}},
        {QStringLiteral("--rate"), {CliValues{{QStringLiteral("8000"), QStringLiteral("16000"),
                                               QStringLiteral("24000"), QStringLiteral("48000")}}}},
        {QStringLiteral("--linger"), text},
        {QStringLiteral("--protocol"), {CliValues{{QStringLiteral("jsonl")}}}},
        {QStringLiteral("--echo-cancel"), flag},
        {QStringLiteral("--accept-slow"), flag},
    };
}

// Every command --help documents, with its options and plain arguments.
// A command with subcommands, such as record, gets its entry from them.
QList<CliCommand> cliCommands()
{
    const CliValues files{{}, {}, CliPaths::Files};
    QList<CliCommand> commands{
        {{}, {QStringLiteral("--daemon"), QStringLiteral("--version"), QStringLiteral("--help")}, files},
        {QStringLiteral("toggle"), kDictationChoices},
        {QStringLiteral("start"), kDictationChoices},
        {QStringLiteral("stop")},
        {QStringLiteral("cancel")},
        {QStringLiteral("status"), {QStringLiteral("--json"), QStringLiteral("--watch")}},
        {QStringLiteral("last")},
        {QStringLiteral("history"),
         {QStringLiteral("--kind"), QStringLiteral("--since"), QStringLiteral("--limit"), QStringLiteral("--json")}},
        {QStringLiteral("vocabulary add")},
        {QStringLiteral("settings")},
        {QStringLiteral("setup")},
        {QStringLiteral("quit")},
        {QStringLiteral("transcribe"),
         kSharedChoices
             + QStringList{QStringLiteral("--headless"), QStringLiteral("--output"), QStringLiteral("--stdout"),
                           QStringLiteral("--srt"), QStringLiteral("--vtt")},
         files},
        {QStringLiteral("listen"), kSharedChoices + QStringList{QStringLiteral("--until-silence")}},
        {QStringLiteral("live"),
         {QStringLiteral("--rate"), QStringLiteral("--voice"), QStringLiteral("--instructions"),
          QStringLiteral("--instructions-file"), QStringLiteral("--audio-out"), QStringLiteral("--json"),
          QStringLiteral("--linger"), QStringLiteral("--protocol"), QStringLiteral("--echo-cancel"),
          QStringLiteral("--accept-slow")},
         files},
        {QStringLiteral("providers"), {QStringLiteral("--json")}},
        {QStringLiteral("record start"),
         {QStringLiteral("--to"), QStringLiteral("--name"), QStringLiteral("--mic-only"), QStringLiteral("--vocab-file")}},
        {QStringLiteral("record status"), {QStringLiteral("--json")}},
        {QStringLiteral("record stop")},
    };
    for (const QString &shell : kCompletionShells) {
        commands.append({QStringLiteral("completions ") + shell});
    }
    return commands;
}

// The names `completions --list` prints for one of the lists a completion
// script reads while completing, or nothing for another list.
std::optional<QStringList> completionList(const QString &list)
{
    if (list == kCompletionProfiles) {
        return writingProfileCompletions();
    }
    if (list == kCompletionTones) {
        return cliNames(toneNames());
    }
    if (list == kCompletionCleanupLevels) {
        return cliNames(cleanupNames());
    }
    return std::nullopt;
}

// `speecher completions <shell>` prints the shell's completion script, and
// `completions --list <list>`, which those scripts run, one name a line.
// Reads the settings without starting Speecher, so completing stays quick.
// Returns an error message for a usage mistake.
QString printCompletions(const QStringList &arguments)
{
    if (arguments.size() == 1 && kCompletionShells.contains(arguments.first())) {
        std::cout << completionScript(arguments.first(), cliOptions(completionChoices()), cliCommands())
                         .toStdString();
        return {};
    }
    const std::optional<QStringList> names = arguments.size() == 2 && arguments.first() == QStringLiteral("--list")
        ? completionList(arguments.last())
        : std::nullopt;
    if (names) {
        for (const QString &name : *names) {
            std::cout << name.toStdString() << "\n";
        }
        return {};
    }
    const QString shells = kCompletionShells.mid(0, kCompletionShells.size() - 1).join(QStringLiteral(", "))
        + QStringLiteral(" or ") + kCompletionShells.last();
    return arguments.isEmpty() ? QStringLiteral("completions needs a shell: %1").arg(shells)
                               : QStringLiteral("Unknown completions argument: %1 (expected %2)")
                                     .arg(arguments.join(QLatin1Char(' ')), shells);
}

// The stored id for a command-line name, or nothing for a name not offered.
std::optional<QString> storedId(const CliNames &choices, const QString &name)
{
    const qsizetype index = cliNames(choices).indexOf(name.toLower());
    return index < 0 ? std::nullopt : std::optional(choices.at(index).first);
}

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

// Reads `speecher record`'s subcommand and options. Returns an error message
// for a usage mistake.
QString parseRecordArguments(const QStringList &arguments, CommandLineDecision *decision)
{
    const QString subcommand = arguments.value(0).toLower();
    if (subcommand != QStringLiteral("start") && subcommand != QStringLiteral("status")
        && subcommand != QStringLiteral("stop")) {
        return QStringLiteral("record needs start, status or stop");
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
    if (const QString error = readCommandArguments(arguments.mid(1), QStringLiteral("record ") + subcommand, read);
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
        || verb == QStringLiteral("record")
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
    }

    if (isCliCommand) {
        if (verb != QStringLiteral("toggle") && verb != QStringLiteral("start")) {
            const char *misplaced = overrides.outputFormat ? "--format"
                : overrides.writingProfile                 ? "--profile"
                : overrides.spokenLanguage                 ? "--language"
                                                           : nullptr;
            if (misplaced) {
                return QStringLiteral("%1 can only be used with toggle or start").arg(QLatin1String(misplaced));
            }
        }
        decision->mode = LaunchMode::RunCli;
        if (verb == QStringLiteral("record")) {
            return parseRecordArguments(arguments.mid(2), decision);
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
        std::cout << helpText().toStdString();
        return {LaunchMode::Exit};
    }

    CommandLineDecision decision;
    if (const QString error = parseArguments(arguments, &decision); !error.isEmpty()) {
        std::cerr << error.toStdString() << "\n\n"
                  << helpText().toStdString();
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

bool quitOnLastWindowClosed(LaunchMode mode)
{
#if defined(Q_OS_LINUX) || defined(Q_OS_MACOS) || defined(Q_OS_WIN)
    Q_UNUSED(mode)
    return false;
#else
    return mode != LaunchMode::RunDaemon;
#endif
}

} // namespace speecher
