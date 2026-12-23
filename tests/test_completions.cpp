#include "common/test_suites.h"

#include "app/CommandLine.h"
#include "core/SettingsStore.h"

#include <QDir>
#include <QFile>
#include <QProcess>
#include <QRegularExpression>
#include <QScopeGuard>
#include <QStandardPaths>
#include <QTemporaryDir>

#include <iostream>
#include <sstream>
#include <utility>

using namespace speecher;

namespace {

// What speecher prints on stdout for the arguments after its name.
QString printedBy(const QStringList &arguments, int *exitCode = nullptr)
{
    std::ostringstream out;
    std::streambuf *const stdoutBuffer = std::cout.rdbuf(out.rdbuf());
    const auto restoreStdout = qScopeGuard([stdoutBuffer] { std::cout.rdbuf(stdoutBuffer); });
    const int status = parseCommandLine(QStringList{QStringLiteral("speecher")} + arguments, {}).exitCode;
    if (exitCode) {
        *exitCode = status;
    }
    return QString::fromStdString(out.str());
}

// What bash's completion function in script offers for words, the first the
// command and the last the word being completed, run in dir, which is also
// HOME, after prelude.
// line is the command line bash split into words, by default the words
// between spaces.
QStringList bashCompletions(const QString &script, const QStringList &words, const QString &dir = {},
                            const QString &line = {}, const QString &prelude = {})
{
    QProcess bash;
    bash.setWorkingDirectory(dir);
    if (!dir.isEmpty()) {
        QProcessEnvironment environment = QProcessEnvironment::systemEnvironment();
        environment.insert(QStringLiteral("HOME"), dir);
        bash.setProcessEnvironment(environment);
    }
    bash.start(QStringLiteral("bash"),
               QStringList{QStringLiteral("--norc"), QStringLiteral("--noprofile"), QStringLiteral("-c"),
                           prelude + QLatin1Char('\n') + script
                               + QStringLiteral("COMP_LINE=$1; COMP_POINT=${#COMP_LINE}; shift; "
                                                "COMP_WORDS=(\"$@\"); COMP_CWORD=$(($# - 1)); _speecher; "
                                                "printf '%s\\n' \"${COMPREPLY[@]}\""),
                           QStringLiteral("bash"), line.isEmpty() ? words.join(QLatin1Char(' ')) : line}
                   + words);
    if (!bash.waitForFinished() || bash.exitCode() != 0) {
        qWarning().noquote() << "bash failed:" << bash.readAllStandardError();
        return {QStringLiteral("<bash failed>")};
    }
    return QString::fromUtf8(bash.readAllStandardOutput()).split(QLatin1Char('\n'), Qt::SkipEmptyParts);
}

// What zsh's completion function in script offers for words, as
// bashCompletions has them, with compadd and _files printing what they are
// given in place of zsh's completion system.
QStringList zshCompletions(const QString &script, const QStringList &words)
{
    QProcess zsh;
    zsh.start(QStringLiteral("zsh"),
              QStringList{QStringLiteral("-f"), QStringLiteral("-c"),
                          QStringLiteral("compdef() { :; }; _files() { print -r -- '<files>'; }; "
                                         "compadd() { while [[ $1 != -- ]]; do shift; done; shift; "
                                         "print -rl -- \"$@\"; }\n")
                              + script
                              + QStringLiteral("words=(\"$@\"); CURRENT=$#; PREFIX=${words[CURRENT]}; _speecher"),
                          QStringLiteral("zsh")}
                  + words);
    if (!zsh.waitForFinished() || zsh.exitCode() != 0) {
        qWarning().noquote() << "zsh failed:" << zsh.readAllStandardError();
        return {QStringLiteral("<zsh failed>")};
    }
    return QString::fromUtf8(zsh.readAllStandardOutput()).split(QLatin1Char('\n'), Qt::SkipEmptyParts);
}

// Writes a speecher into dir that prints listed whatever it is asked, as
// `speecher completions --list` would, and returns its path, or nothing when
// it cannot.
QString fakeSpeecher(const QString &dir, const QString &listed)
{
    const QString path = QDir(dir).filePath(QStringLiteral("speecher"));
    QFile fake(path);
    if (!fake.open(QIODevice::WriteOnly)) {
        return {};
    }
    fake.write("#!/bin/sh\ncat <<'EOF'\n" + listed.toUtf8() + "EOF\n");
    fake.close();
    return fake.setPermissions(fake.permissions() | QFileDevice::ExeOwner) ? path : QString();
}

} // namespace

class CompletionTests : public QObject {
    Q_OBJECT

private slots:
    void init()
    {
        SettingsStore().raw().clear();
    }

    // Each shell's script offers every command and subcommand --help
    // documents where it is typed, and each command's options after it.
    void completionsCoverEveryCommandInHelp()
    {
        const QStringList dictation{QStringLiteral("--format"), QStringLiteral("--profile"),
                                    QStringLiteral("--language"), QStringLiteral("--silent")};
        const QStringList shared{QStringLiteral("--model"),   QStringLiteral("--no-vocabulary"),
                                 QStringLiteral("--vocab-file"), QStringLiteral("--refine"),
                                 QStringLiteral("--cleanup"), QStringLiteral("--profile"),
                                 QStringLiteral("--tone"),    QStringLiteral("--language"),
                                 QStringLiteral("--raw"),     QStringLiteral("--json")};
        // Read off --help by hand.
        const QMap<QString, QStringList> documented{
            {QString(), {QStringLiteral("--daemon"), QStringLiteral("--version"), QStringLiteral("--help")}},
            {QStringLiteral("toggle"), dictation},
            {QStringLiteral("start"), dictation},
            {QStringLiteral("stop"), {}},
            {QStringLiteral("cancel"), {}},
            {QStringLiteral("status"), {QStringLiteral("--json"), QStringLiteral("--watch")}},
            {QStringLiteral("last"), {}},
            {QStringLiteral("history"),
             {QStringLiteral("--kind"), QStringLiteral("--since"), QStringLiteral("--limit"), QStringLiteral("--json")}},
            {QStringLiteral("vocabulary add"), {}},
            {QStringLiteral("settings"), {}},
            {QStringLiteral("setup"), {}},
            {QStringLiteral("quit"), {}},
            {QStringLiteral("transcribe"),
             shared
                 + QStringList{QStringLiteral("--headless"), QStringLiteral("--output"), QStringLiteral("--stdout"),
                               QStringLiteral("--srt"), QStringLiteral("--vtt")}},
            {QStringLiteral("listen"), shared + QStringList{QStringLiteral("--until-silence")}},
            {QStringLiteral("live"),
             {QStringLiteral("--rate"), QStringLiteral("--voice"), QStringLiteral("--instructions"),
              QStringLiteral("--instructions-file"), QStringLiteral("--audio-out"), QStringLiteral("--json"),
              QStringLiteral("--linger"), QStringLiteral("--protocol"), QStringLiteral("--echo-cancel"),
              QStringLiteral("--accept-slow")}},
            {QStringLiteral("providers"), {QStringLiteral("--json")}},
            {QStringLiteral("meetings start"),
             {QStringLiteral("--to"), QStringLiteral("--name"), QStringLiteral("--mic-only"), QStringLiteral("--vocab-file")}},
            {QStringLiteral("meetings status"), {QStringLiteral("--json")}},
            {QStringLiteral("meetings stop"), {}},
            {QStringLiteral("completions bash"), {}},
            {QStringLiteral("completions zsh"), {}},
            {QStringLiteral("completions fish"), {}},
        };

        // The table above has every command and option --help has: a command
        // starts a line, after two spaces and maybe "speecher", and ends it or
        // comes before its arguments or description, unlike a line of prose;
        // words between | are alternatives. The options in brackets after a
        // command are all it takes.
        int exitCode = -1;
        const QString help = printedBy({QStringLiteral("--help")}, &exitCode);
        QStringList helpCommands;
        const QRegularExpression commandLine(
            QStringLiteral("^  (?:speecher )?([a-z][a-z|]*(?: [a-z|]+)*)(?=  | [\\[<]|$)(.*)$"),
            QRegularExpression::MultilineOption);
        const QRegularExpression bracketedOption(QStringLiteral("\\[(--[a-z][a-z-]*)"));
        for (const QRegularExpressionMatch &match : commandLine.globalMatch(help)) {
            QStringList commands{QString()};
            for (const QString &word :
                 match.captured(1).replace(QStringLiteral(" | "), QStringLiteral("|")).split(QLatin1Char(' '))) {
                QStringList longer;
                for (const QString &command : std::as_const(commands)) {
                    for (const QString &alternative : word.split(QLatin1Char('|'))) {
                        longer << (command + QLatin1Char(' ') + alternative).trimmed();
                    }
                }
                commands = longer;
            }
            QStringList bracketed;
            for (const QRegularExpressionMatch &option : bracketedOption.globalMatch(match.captured(2))) {
                bracketed << option.captured(1);
            }
            if (!bracketed.isEmpty()) {
                for (const QString &command : std::as_const(commands)) {
                    QCOMPARE(documented.value(command), bracketed);
                }
            }
            helpCommands << commands;
        }
        helpCommands.removeDuplicates();
        helpCommands.prepend(QString());
        helpCommands.sort();
        QCOMPARE(helpCommands, documented.keys());
        QStringList documentedOptions;
        for (const QStringList &options : documented) {
            documentedOptions << options;
        }
        for (const QRegularExpressionMatch &match :
             QRegularExpression(QStringLiteral("--[a-z][a-z-]*")).globalMatch(help)) {
            QVERIFY2(documentedOptions.contains(match.captured()), qPrintable(match.captured()));
        }

        // What each script offers after a command: its options, when the word
        // typed starts with -, or else its arguments. bash's is run; zsh's and
        // fish's are read off the script.
#ifdef Q_OS_WIN
        // The bash on a Windows PATH may be WSL's launcher, with no Linux to
        // run it in.
        const bool haveBash = false;
#else
        const bool haveBash = !QStandardPaths::findExecutable(QStringLiteral("bash")).isEmpty();
#endif
        const auto offered = [](const QString &shell, const QString &script, const QString &command, bool options) {
            if (shell == QStringLiteral("bash")) {
                return bashCompletions(script, QStringList{QStringLiteral("speecher")}
                                                   + command.split(QLatin1Char(' '), Qt::SkipEmptyParts)
                                                   + QStringList{options ? QStringLiteral("-") : QString()});
            }
            const QString escaped = QRegularExpression::escape(command);
            const QString pattern = shell == QStringLiteral("zsh")
                ? (options ? QStringLiteral("^    \\('%1'\\) options=\\(([^)]*)\\) ;;$")
                           : QStringLiteral("^    \\('%1'\\) compadd -- ([^;]*)"))
                : (options ? QStringLiteral("^complete -c speecher -n '__speecher_is%1' -l (\\S+)")
                           : QStringLiteral("^complete -c speecher -n '__speecher_is%1' -a '([^']*)'"));
            QStringList words;
            const QRegularExpression found(
                pattern.arg(shell == QStringLiteral("fish") && !command.isEmpty() ? QLatin1Char(' ') + escaped
                                                                                   : escaped),
                QRegularExpression::MultilineOption);
            for (const QRegularExpressionMatch &match : found.globalMatch(script)) {
                for (const QString &word : match.captured(1).split(QLatin1Char(' '), Qt::SkipEmptyParts)) {
                    words << (shell == QStringLiteral("fish") && options ? QStringLiteral("--") + word : word);
                }
            }
            return words;
        };
        for (const QString &shell : {QStringLiteral("bash"), QStringLiteral("zsh"), QStringLiteral("fish")}) {
            if (shell == QStringLiteral("bash") && !haveBash) {
                continue;
            }
            const QString script = printedBy({QStringLiteral("completions"), shell}, &exitCode);
            QCOMPARE(exitCode, 0);
            for (auto command = documented.cbegin(); command != documented.cend(); ++command) {
                const QStringList given = offered(shell, script, command.key(), true);
                for (const QString &option : command.value()) {
                    QVERIFY2(given.contains(option),
                             qPrintable(QStringLiteral("%1: speecher %2 %3").arg(shell, command.key(), option)));
                }
                if (command.key().isEmpty()) {
                    continue;
                }
                const QString parent = command.key().section(QLatin1Char(' '), 0, -2);
                QVERIFY2(offered(shell, script, parent, false).contains(command.key().section(QLatin1Char(' '), -1)),
                         qPrintable(QStringLiteral("%1: speecher %2").arg(shell, command.key())));
            }
        }

        std::ostringstream usage;
        std::streambuf *const stderrBuffer = std::cerr.rdbuf(usage.rdbuf());
        const auto restoreStderr = qScopeGuard([stderrBuffer] { std::cerr.rdbuf(stderrBuffer); });
        for (const QStringList &mistake : {QStringList{}, QStringList{QStringLiteral("tcsh")},
                                           QStringList{QStringLiteral("--list"), QStringLiteral("files")}}) {
            printedBy(QStringList{QStringLiteral("completions")} + mistake, &exitCode);
            QCOMPARE(exitCode, 2);
        }
    }

    // Where two profiles share a command-line name, --profile takes it for
    // neither, so each is offered by its id; a built-in, whose id is its
    // name, is not offered at all. So is a name the command line would read
    // as another option. Every name offered picks its profile.
    void completedProfileNamesPickTheirProfile()
    {
        SettingsStore settings;
        AppSettings draft = settings.snapshot();
        for (const auto &[id, name] : {std::pair{QStringLiteral("custom_stand_up"), QStringLiteral("Stand up")},
                                       std::pair{QStringLiteral("custom_standup"), QStringLiteral("Stand-up")},
                                       std::pair{QStringLiteral("custom_work"), QStringLiteral("work")},
                                       std::pair{QStringLiteral("custom_toms"), QStringLiteral("Tom's  notes")},
                                       std::pair{QStringLiteral("custom_help"), QStringLiteral("--help")},
                                       std::pair{QStringLiteral("custom_version"), QStringLiteral("--version")},
                                       std::pair{QStringLiteral("custom_daemon"), QStringLiteral("--daemon")}}) {
            draft.refinement.writingProfiles.append(
                {id, QStringLiteral("balanced"), QStringLiteral("none"), {}, name});
        }
        settings.applySnapshot(draft);

        const QStringList names =
            printedBy({QStringLiteral("completions"), QStringLiteral("--list"), QStringLiteral("profiles")})
                .split(QLatin1Char('\n'), Qt::SkipEmptyParts);
        QCOMPARE(names, QStringList({QStringLiteral("Email"), QStringLiteral("Personal"), QStringLiteral("AI-coding"),
                                     QStringLiteral("Meeting"), QStringLiteral("Other"), QStringLiteral("custom_stand_up"),
                                     QStringLiteral("custom_standup"), QStringLiteral("custom_work"),
                                     QStringLiteral("Tom's-notes"), QStringLiteral("custom_help"),
                                     QStringLiteral("custom_version"), QStringLiteral("custom_daemon")}));
        const QStringList ids{QStringLiteral("email"),          QStringLiteral("personal"),
                              QStringLiteral("ai_coding"),      QStringLiteral("meeting"),
                              QStringLiteral("other"),
                              QStringLiteral("custom_stand_up"), QStringLiteral("custom_standup"),
                              QStringLiteral("custom_work"),    QStringLiteral("custom_toms"),
                              QStringLiteral("custom_help"),    QStringLiteral("custom_version"),
                              QStringLiteral("custom_daemon")};
        for (qsizetype index = 0; index < names.size(); ++index) {
            const CommandLineDecision decision = parseCommandLine(
                {QStringLiteral("speecher"), QStringLiteral("toggle"), QStringLiteral("--profile"), names.at(index)},
                {});
            QCOMPARE(decision.overrides.writingProfile, std::optional(ids.at(index)));
        }
    }

    // bash offers a listed name as it is, escaped for the command line or
    // for the quote the word typed opens, never running or expanding what is
    // in it, with bash-completion loaded or not.
    void bashCompletesListedNamesLiterally()
    {
#ifdef Q_OS_WIN
        QSKIP("The fake speecher is a shell script");
#endif
        if (QStandardPaths::findExecutable(QStringLiteral("bash")).isEmpty()) {
            QSKIP("bash is not installed");
        }
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        // A glob would match these.
        for (const QString &name : {QStringLiteral("globa"), QStringLiteral("x")}) {
            QFile file(dir.filePath(name));
            QVERIFY(file.open(QIODevice::WriteOnly));
        }
        QVERIFY(!fakeSpeecher(dir.path(), QStringLiteral("Demo$(id>ran)\nDemo`id>ran2`\nTom's-notes\n$HOME\n~\n"
                                                         "{a,b}\n*\nglob[ab]\nAI:-notes\n"))
                     .isEmpty());

        const QString script = printedBy({QStringLiteral("completions"), QStringLiteral("bash")});
        const QString bashCompletion = QStringLiteral("/usr/share/bash-completion/bash_completion");
        QStringList preludes{QString()};
        if (QFile::exists(bashCompletion)) {
            preludes << QStringLiteral("source ") + bashCompletion;
        }
        for (const QString &prelude : std::as_const(preludes)) {
            // speecher is run from HOME, as ~/speecher.
            const auto offered = [&](const QStringList &typed, const QString &line = {}) {
                return bashCompletions(script,
                                       QStringList{QStringLiteral("~/speecher"), QStringLiteral("transcribe"),
                                                   QStringLiteral("--profile")}
                                           + typed,
                                       dir.path(), line, prelude);
            };
            QCOMPARE(offered({QString()}),
                     QStringList({QStringLiteral("Demo\\$\\(id\\>ran\\)"), QStringLiteral("Demo\\`id\\>ran2\\`"),
                                  QStringLiteral("Tom\\'s-notes"), QStringLiteral("\\$HOME"), QStringLiteral("\\~"),
                                  QStringLiteral("\\{a\\,b\\}"), QStringLiteral("\\*"),
                                  QStringLiteral("glob\\[ab\\]"), QStringLiteral("AI:-notes")}));
            // bash puts back the quote the word opens.
            QCOMPARE(offered({QStringLiteral("'Tom")}), QStringList{QStringLiteral("Tom'\\''s-notes")});
            QCOMPARE(offered({QStringLiteral("\"Demo")}),
                     QStringList({QStringLiteral("Demo\\$(id>ran)"), QStringLiteral("Demo\\`id>ran2\\`")}));
            // bash splits AI: in two and replaces what follows the :.
            QCOMPARE(offered({QStringLiteral("AI"), QStringLiteral(":")},
                             QStringLiteral("~/speecher transcribe --profile AI:")),
                     QStringList{QStringLiteral("-notes")});
        }
        QVERIFY(!QFile::exists(dir.filePath(QStringLiteral("ran"))));
        QVERIFY(!QFile::exists(dir.filePath(QStringLiteral("ran2"))));
    }

    // zsh asks speecher for the profiles each time it completes them, so it
    // offers one added after its script was generated.
    void zshCompletesProfilesAddedLater()
    {
#ifdef Q_OS_WIN
        QSKIP("The fake speecher is a shell script");
#endif
        if (QStandardPaths::findExecutable(QStringLiteral("zsh")).isEmpty()) {
            QSKIP("zsh is not installed");
        }
        const QString script = printedBy({QStringLiteral("completions"), QStringLiteral("zsh")});
        SettingsStore settings;
        AppSettings draft = settings.snapshot();
        draft.refinement.writingProfiles.append({QStringLiteral("custom_stand_up"), QStringLiteral("balanced"),
                                                 QStringLiteral("none"), {}, QStringLiteral("Stand up")});
        settings.applySnapshot(draft);
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString speecher = fakeSpeecher(
            dir.path(),
            printedBy({QStringLiteral("completions"), QStringLiteral("--list"), QStringLiteral("profiles")}));
        QVERIFY(!speecher.isEmpty());

        const QStringList offered =
            zshCompletions(script, {speecher, QStringLiteral("transcribe"), QStringLiteral("--profile"), QString()});
        QVERIFY2(offered.contains(QStringLiteral("Stand-up")), qPrintable(offered.join(QLatin1Char(' '))));
    }
};

SPEECHER_TEST_SUITE(completions, CompletionTests)

#include "test_completions.moc"
