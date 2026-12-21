#include "app/ShellCompletions.h"

#include "app/CliCommands.h"
#include "app/CliNames.h"

#include <QMap>

#include <iostream>
#include <optional>

namespace speecher {
namespace {

// The documented commands, then one for each command with subcommands,
// whose arguments are those subcommands. speecher with no command also takes
// each command's first word.
QList<CliCommand> completedCommands(QList<CliCommand> commands)
{
    QStringList firstWords;
    QMap<QString, QStringList> subcommands;
    for (const CliCommand &command : std::as_const(commands)) {
        const QStringList words = command.name.split(QLatin1Char(' '), Qt::SkipEmptyParts);
        if (!words.isEmpty() && !firstWords.contains(words.first())) {
            firstWords << words.first();
        }
        if (words.size() == 2) {
            subcommands[words.first()] << words.last();
        }
    }
    commands.first().arguments.words = firstWords;
    for (auto parent = subcommands.cbegin(); parent != subcommands.cend(); ++parent) {
        commands.append({parent.key(), {}, CliValues{parent.value()}});
    }
    return commands;
}

// The commands with subcommands, by name, as a shell's case pattern.
QString parentPattern(const QList<CliCommand> &commands)
{
    QStringList parents;
    for (const CliCommand &command : commands) {
        if (command.name.contains(QLatin1Char(' '))) {
            const QString parent = command.name.section(QLatin1Char(' '), 0, 0);
            if (!parents.contains(parent)) {
                parents << parent;
            }
        }
    }
    return parents.join(QLatin1Char('|'));
}

QString quoted(const QString &word)
{
    return QLatin1Char('\'') + word + QLatin1Char('\'');
}

QString zshValues(const CliValues &values)
{
    QStringList actions;
    if (!values.words.isEmpty()) {
        actions << QStringLiteral("compadd -- ") + values.words.join(QLatin1Char(' '));
    }
    if (!values.listed.isEmpty()) {
        actions << QStringLiteral("compadd -- ${(f)\"$(${~words[1]} completions --list %1 2>/dev/null)\"}")
                       .arg(values.listed);
    }
    if (values.paths == CliPaths::Files) {
        actions << QStringLiteral("_files");
    } else if (values.paths == CliPaths::Folders) {
        actions << QStringLiteral("_files -/");
    }
    return actions.isEmpty() ? QStringLiteral("return 1") : actions.join(QStringLiteral("; "));
}

QString zshScript(const CliOptions &options, const QList<CliCommand> &commands)
{
    QStringList lines{
        QStringLiteral("#compdef speecher"),
        QStringLiteral("# speecher's completions for zsh, from `speecher completions zsh`."),
        {},
        QStringLiteral("_speecher() {"),
        QStringLiteral("  local command="),
        QStringLiteral("  (( CURRENT > 2 )) && command=${words[2]}"),
        QStringLiteral("  case $command in"),
        QStringLiteral("    (%1) (( CURRENT > 3 )) && command+=\" ${words[3]}\" ;;").arg(parentPattern(commands)),
        QStringLiteral("  esac"),
        QStringLiteral("  case ${words[CURRENT-1]} in"),
    };
    for (auto option = options.cbegin(); option != options.cend(); ++option) {
        if (option->value) {
            lines << QStringLiteral("    (%1) %2; return ;;").arg(option.key(), zshValues(*option->value));
        }
    }
    lines << QStringLiteral("  esac") << QStringLiteral("  local -a options")
          << QStringLiteral("  case $command in");
    for (const CliCommand &command : commands) {
        lines << QStringLiteral("    (%1) options=(%2) ;;")
                     .arg(quoted(command.name), command.options.join(QLatin1Char(' ')));
    }
    lines << QStringLiteral("  esac") << QStringLiteral("  if [[ $PREFIX == -* ]]; then")
          << QStringLiteral("    compadd -- $options") << QStringLiteral("    return") << QStringLiteral("  fi")
          << QStringLiteral("  case $command in");
    for (const CliCommand &command : commands) {
        // A command with no plain arguments offers its options instead.
        lines << QStringLiteral("    (%1) %2 ;;")
                     .arg(quoted(command.name),
                          command.arguments.words.isEmpty() && command.arguments.paths == CliPaths::None
                              ? QStringLiteral("compadd -- $options")
                              : zshValues(command.arguments));
    }
    lines << QStringLiteral("  esac") << QStringLiteral("}") << QString()
          // Loaded from $fpath, the file is the function; sourced, it registers it.
          << QStringLiteral("if [[ $zsh_eval_context[-1] == loadautofunc ]]; then")
          << QStringLiteral("  _speecher \"$@\"") << QStringLiteral("else")
          << QStringLiteral("  compdef _speecher speecher") << QStringLiteral("fi");
    return lines.join(QLatin1Char('\n')) + QLatin1Char('\n');
}

QString bashValues(const CliValues &values)
{
    QStringList actions;
    if (!values.words.isEmpty()) {
        actions << QStringLiteral("COMPREPLY+=($(compgen -W '%1' -- \"$cur\"))")
                       .arg(values.words.join(QLatin1Char(' ')));
    }
    if (!values.listed.isEmpty()) {
        actions << QStringLiteral("_speecher_list %1").arg(values.listed);
    }
    // Read a line each, so a file name with a space stays one.
    if (values.paths != CliPaths::None) {
        actions << QStringLiteral("compopt -o filenames 2>/dev/null")
                << QStringLiteral("mapfile -t -O ${#COMPREPLY[@]} COMPREPLY < <(compgen -%1 -- \"$cur\")")
                       .arg(values.paths == CliPaths::Files ? QLatin1Char('f') : QLatin1Char('d'));
    }
    return actions.isEmpty() ? QStringLiteral(":") : actions.join(QStringLiteral("; "));
}

// What surrounds the generated _speecher_reply: _speecher works out the
// words, calls it, and fits its replies to what bash replaces.
const char kBashHelpers[] = R"(# The words as bash-completion's _get_comp_words_by_ref -n =: gives them, for
# a bash without it: bash's, joined again where bash split them at = or :,
# which a name may have, the last cut at the cursor.
_speecher_words() {
  local line=${COMP_LINE:0:COMP_POINT} trimmed word i
  words=() cword=-1
  for ((i = 0; i <= COMP_CWORD; i++)); do
    trimmed=${line#"${line%%[![:space:]]*}"}
    word=${COMP_WORDS[i]}
    (( i == COMP_CWORD )) && word=$trimmed
    if [[ $cword -ge 0 && $trimmed == "$line" && ( $word == [=:]* || ${words[cword]} == *[=:] ) ]]; then
      words[cword]+=$word
    else
      words[++cword]=$word
    fi
    line=${trimmed#"$word"}
  done
  cur=${words[cword]} prev=${words[cword-1]}
}

# Offers the names `speecher completions --list $1` prints that start with
# the word typed, escaped as the command line reads them inside the quote the
# word opens, if any. Not through compgen -W, which would expand a name from
# the settings and run what is in it. The word typed may be escaped already,
# as a common prefix bash inserted.
_speecher_list() {
  local open= typed=$cur name quoted c i
  [[ $cur == [\"\']* ]] && open=${cur:0:1} typed=${cur:1}
  while IFS= read -r name; do
    if [[ -z $open ]]; then
      printf -v quoted %q "$name"
    else
      quoted=
      for ((i = 0; i < ${#name}; i++)); do
        c=${name:i:1}
        if [[ $open == \' && $c == \' ]]; then
          quoted+=\'\\\'\'
        elif [[ $open == \" && $c == [\\\"\$\`] ]]; then
          quoted+=\\$c
        else
          quoted+=$c
        fi
      done
    fi
    [[ $name == "$typed"* || $quoted == "$typed"* ]] && COMPREPLY+=("$quoted")
  done < <("$speecher" completions --list "$1" 2>/dev/null)
}

_speecher() {
  local cur prev words cword speecher split= breaks=${COMP_WORDBREAKS//[^=:]}
  COMPREPLY=()
  if declare -F _get_comp_words_by_ref >/dev/null; then
    _get_comp_words_by_ref -n =: cur prev words cword
  else
    _speecher_words
  fi
  # bash leaves a ~/ path to speecher as it was typed.
  speecher=${words[0]}
  [[ $speecher == '~/'* ]] && speecher=$HOME/${speecher:2}
  _speecher_reply
  # bash replaces only what follows the last = or : it split the word at.
  [[ -n $breaks && $cur != [\"\']* ]] && split=${cur%"${cur##*[$breaks]}"}
  [[ -n $split ]] && COMPREPLY=("${COMPREPLY[@]#"$split"}")
}
)";

QString bashScript(const CliOptions &options, const QList<CliCommand> &commands)
{
    QStringList lines{
        QStringLiteral("# speecher's completions for bash, from `speecher completions bash`."),
        {},
        QString::fromLatin1(kBashHelpers),
        QStringLiteral("_speecher_reply() {"),
        QStringLiteral("  local command= options="),
        QStringLiteral("  (( cword > 1 )) && command=${words[1]}"),
        QStringLiteral("  case $command in"),
        QStringLiteral("    %1) (( cword > 2 )) && command+=\" ${words[2]}\" ;;").arg(parentPattern(commands)),
        QStringLiteral("  esac"),
        QStringLiteral("  case $prev in"),
    };
    for (auto option = options.cbegin(); option != options.cend(); ++option) {
        if (option->value) {
            lines << QStringLiteral("    %1) %2; return ;;").arg(option.key(), bashValues(*option->value));
        }
    }
    lines << QStringLiteral("  esac") << QStringLiteral("  case $command in");
    for (const CliCommand &command : commands) {
        lines << QStringLiteral("    %1) options=%2 ;;")
                     .arg(quoted(command.name), quoted(command.options.join(QLatin1Char(' '))));
    }
    lines << QStringLiteral("  esac") << QStringLiteral("  if [[ $cur == -* ]]; then")
          << QStringLiteral("    COMPREPLY=($(compgen -W \"$options\" -- \"$cur\"))") << QStringLiteral("    return")
          << QStringLiteral("  fi") << QStringLiteral("  case $command in");
    for (const CliCommand &command : commands) {
        lines << QStringLiteral("    %1) %2 ;;")
                     .arg(quoted(command.name),
                          command.arguments.words.isEmpty() && command.arguments.paths == CliPaths::None
                              ? QStringLiteral("COMPREPLY=($(compgen -W \"$options\" -- \"$cur\"))")
                              : bashValues(command.arguments));
    }
    lines << QStringLiteral("  esac") << QStringLiteral("}") << QString()
          << QStringLiteral("complete -F _speecher speecher");
    return lines.join(QLatin1Char('\n')) + QLatin1Char('\n');
}

// fish's -a arguments for values other than files.
QString fishArguments(const CliValues &values)
{
    QStringList arguments = values.words;
    if (!values.listed.isEmpty()) {
        arguments << QStringLiteral("(__speecher_list %1)").arg(values.listed);
    }
    if (values.paths == CliPaths::Folders) {
        arguments << QStringLiteral("(__fish_complete_directories)");
    }
    return quoted(arguments.join(QLatin1Char(' ')));
}

QString fishScript(const CliOptions &options, const QList<CliCommand> &commands)
{
    QStringList lines{
        QStringLiteral("# speecher's completions for fish, from `speecher completions fish`."),
        {},
        QStringLiteral("function __speecher_command"),
        QStringLiteral("    set -l words (commandline -opc)"),
        QStringLiteral("    set -e words[1]"),
        QStringLiteral("    set -l command $words[1]"),
        QStringLiteral("    if contains -- \"$command\" %1; and set -q words[2]")
            .arg(parentPattern(commands).replace(QLatin1Char('|'), QLatin1Char(' '))),
        QStringLiteral("        set command \"$command $words[2]\""),
        QStringLiteral("    end"),
        QStringLiteral("    echo $command"),
        QStringLiteral("end"),
        {},
        QStringLiteral("function __speecher_is"),
        QStringLiteral("    set -l command (__speecher_command)"),
        QStringLiteral("    test \"$command\" = \"$argv\""),
        QStringLiteral("end"),
        {},
        QStringLiteral("function __speecher_list"),
        QStringLiteral("    set -l speecher (commandline -opc)[1]"),
        QStringLiteral("    $speecher completions --list $argv 2>/dev/null"),
        QStringLiteral("end"),
        {},
        QStringLiteral("complete -c speecher -f"),
    };
    for (const CliCommand &command : commands) {
        const QString test = QStringLiteral("__speecher_is %1").arg(command.name).trimmed();
        const QString condition = QStringLiteral("complete -c speecher -n '%1'").arg(test);
        const CliValues &arguments = command.arguments;
        if (!arguments.words.isEmpty() || !arguments.listed.isEmpty() || arguments.paths == CliPaths::Folders) {
            lines << condition + QStringLiteral(" -a ") + fishArguments(arguments);
        }
        if (arguments.paths == CliPaths::Files) {
            lines << condition + QStringLiteral(" -F");
        }
        for (const QString &name : command.options) {
            const std::optional<CliValues> value = options.value(name).value;
            QString line = condition + QStringLiteral(" -l ") + name.mid(2);
            if (value && value->paths == CliPaths::Files) {
                line += QStringLiteral(" -r -F");
            } else if (value) {
                line += QStringLiteral(" -x -a ") + fishArguments(*value);
            }
            lines << line;
        }
    }
    return lines.join(QLatin1Char('\n')) + QLatin1Char('\n');
}

// The script that completes commands and options in shell, one of
// kCompletionShells, or empty for any other.
QString completionScript(const QString &shell, const CliOptions &options, const QList<CliCommand> &documented)
{
    const QList<CliCommand> commands = completedCommands(documented);
    if (shell == QStringLiteral("bash")) {
        return bashScript(options, commands);
    }
    if (shell == QStringLiteral("zsh")) {
        return zshScript(options, commands);
    }
    if (shell == QStringLiteral("fish")) {
        return fishScript(options, commands);
    }
    return {};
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

} // namespace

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

} // namespace speecher
