#include "app/CliCommands.h"

#include "app/CliNames.h"
#include "app/HeadlessTranscribe.h"
#include "app/ProviderSetup.h"
#include "core/ProviderTable.h"
#include "core/settings/SpokenLanguages.h"
#include "providers/GptLiveProtocol.h"
#include "providers/ProviderRegistry.h"

namespace speecher {
namespace {

const char kHelp[] = R"(Usage: speecher [command] [options]

Commands (sent to the running Speecher):
  toggle | start | stop    control dictation
  cancel                   throw away the dictation in progress
  status [--json] [--watch]
                           print the dictation state; --json prints one
                           object with the recording as meetings status --json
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

Record a meeting into files, in the running Speecher (started if needed):
  speecher meetings start [--to <file>] [--name <title>] [--mic-only] [--vocab-file <path>]
                           record the microphone as "me" and the call as
                           "Speaker 1" and so on, by name where Speecher
                           knows the voice, or as "them" where it can't tell
                           people apart, and print the file's path once the
                           speech provider is connected, or exit with
                           status 1 and no file;
                           each utterance is appended as one line,
                           "[hh:mm:ss] me: text" or "[hh:mm:ss] Speaker 1: text"
                           (default file: <name>-<yyyy-mm-dd-hhmm>.md, or
                           .txt, in the folder Meetings saves to)
  --name <title>           the meeting's name, and its files'
  --mic-only               record the microphone alone, without system audio
  --vocab-file <path>      add the file's terms to the custom vocabulary for
                           this meeting, as transcribe does
  speecher meetings status [--json]
                           print the file, duration and streams; exit status
                           1 when not recording
  speecher meetings stop   write the last utterance, then print the file;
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
  --silent                 read your lips with the camera instead of listening,
                           for toggle and start
  --daemon                 run without a window
  --version                print the version
  --help                   print this help
)";

// Alphabetical: the registry orders providers by label.
QStringList sortedProviderIds(const QList<ProviderDescriptor> &providers)
{
    QStringList ids = providerIds(providers);
    ids.sort();
    return ids;
}

// The options toggle and start take.
const QStringList kDictationChoices{QStringLiteral("--format"), QStringLiteral("--profile"),
                                    QStringLiteral("--language"), QStringLiteral("--silent")};

} // namespace

CompletionChoices completionChoices()
{
    ProviderRegistry registry;
    registerProviders(registry, nullptr, nullptr);
    return {sortedProviderIds(registry.speechProviders()), sortedProviderIds(registry.refinementProviders()),
            knownSpokenLanguages()};
}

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
        {QStringLiteral("--silent"), flag},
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
        {QStringLiteral("meetings start"),
         {QStringLiteral("--to"), QStringLiteral("--name"), QStringLiteral("--mic-only"), QStringLiteral("--vocab-file")}},
        {QStringLiteral("meetings status"), {QStringLiteral("--json")}},
        {QStringLiteral("meetings stop")},
    };
    for (const QString &shell : kCompletionShells) {
        commands.append({QStringLiteral("completions ") + shell});
    }
    return commands;
}

// Lists the providers from the registry the app builds; registering creates
// no provider, so this is cheap and needs no credentials.
QString cliHelpText()
{
    ProviderRegistry registry;
    registerProviders(registry, nullptr, nullptr);
    const QString separator = QStringLiteral(", ");
    return QString::fromUtf8(kHelp)
        .arg(sortedProviderIds(registry.speechProviders()).join(separator),
             sortedProviderIds(registry.refinementProviders()).join(separator),
             cliNames(cleanupNames()).join(separator),
             writingProfileNames(),
             cliNames(toneNames()).join(separator));
}

} // namespace speecher
