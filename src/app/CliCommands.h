#pragma once

#include <QList>
#include <QMap>
#include <QString>
#include <QStringList>

#include <optional>

namespace speecher {

// The commands and options --help documents, which the parser takes and a
// completion script offers.

enum class CliPaths { None, Files, Folders };

// What a completion offers after an option, or as a command's plain arguments.
struct CliValues {
    QStringList words;
    // One of the kCompletion lists, read from speecher while completing.
    QString listed{};
    CliPaths paths = CliPaths::None;
};

struct CliOption {
    // What follows it, or nothing for a flag.
    std::optional<CliValues> value;
    // A flag that also takes the next argument unless that is another option,
    // as --until-silence takes its seconds.
    bool optionalValue = false;
};

// Every option, by name.
using CliOptions = QMap<QString, CliOption>;

struct CliCommand {
    // "meetings start" for a subcommand, empty for speecher with no command.
    QString name;
    QStringList options{};
    // Its plain arguments, as a completion offers them.
    CliValues arguments{};
};

// The lists a completion script asks `speecher completions --list <list>` for
// each time it completes, because the settings change them.
inline const QString kCompletionProfiles = QStringLiteral("profiles");
inline const QString kCompletionTones = QStringLiteral("tones");
inline const QString kCompletionCleanupLevels = QStringLiteral("cleanup");

inline const QStringList kCompletionShells{QStringLiteral("bash"), QStringLiteral("zsh"), QStringLiteral("fish")};

inline const QStringList kHistoryKinds{QStringLiteral("dictation"), QStringLiteral("file"),
                                       QStringLiteral("recording")};

// The choices transcribe and listen share.
inline const QStringList kSharedChoices{
    QStringLiteral("--model"),   QStringLiteral("--no-vocabulary"), QStringLiteral("--vocab-file"),
    QStringLiteral("--refine"),  QStringLiteral("--cleanup"),       QStringLiteral("--profile"),
    QStringLiteral("--tone"),    QStringLiteral("--language"),      QStringLiteral("--raw"),
    QStringLiteral("--json")};

// The option values that come with this build rather than from the settings,
// so a completion script carries them.
struct CompletionChoices {
    QStringList speechProviders;
    QStringList refinementProviders;
    QStringList spokenLanguages;
};

// The choices a completion script carries, from the same registry as --help.
CompletionChoices completionChoices();
// Every option --help documents, by name. Only the words offered come from
// choices, so the parser, which reads which options take a value, passes none.
CliOptions cliOptions(const CompletionChoices &choices);
// Every command --help documents, with its options and plain arguments.
// A command with subcommands, such as record, gets its entry from them.
QList<CliCommand> cliCommands();
QString cliHelpText();

} // namespace speecher
