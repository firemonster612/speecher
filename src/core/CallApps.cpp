#include "core/CallApps.h"

#include "core/Apps.h"

#include <QRegularExpression>

#include <algorithm>

namespace speecher {

QString callAppChoiceName(CallAppChoice choice)
{
    switch (choice) {
    case CallAppChoice::Record:
        return QStringLiteral("record");
    case CallAppChoice::Ignore:
        return QStringLiteral("ignore");
    case CallAppChoice::Ask:
        break;
    }
    return QStringLiteral("ask");
}

std::optional<CallAppChoice> callAppChoiceFromName(const QString &name)
{
    for (const CallAppChoice choice : {CallAppChoice::Ask, CallAppChoice::Record, CallAppChoice::Ignore}) {
        if (name == callAppChoiceName(choice)) {
            return choice;
        }
    }
    return std::nullopt;
}

QString callEndChoiceName(CallEndChoice choice)
{
    switch (choice) {
    case CallEndChoice::Ask:
        return QStringLiteral("ask");
    case CallEndChoice::Keep:
        return QStringLiteral("keep");
    case CallEndChoice::Stop:
        break;
    }
    return QStringLiteral("stop");
}

CallEndChoice callEndChoiceFromName(const QString &name)
{
    return name == u"ask" ? CallEndChoice::Ask : name == u"keep" ? CallEndChoice::Keep : CallEndChoice::Stop;
}

const QList<CallApp> &callApps()
{
    static const QList<CallApp> apps{
        {QStringLiteral("slack"), QStringLiteral("Slack"), QStringLiteral("Slack huddle")},
        {QStringLiteral("teams"), QStringLiteral("Microsoft Teams"), QStringLiteral("Teams call")},
        {QStringLiteral("zoom"), QStringLiteral("Zoom"), QStringLiteral("Zoom call")},
        {QStringLiteral("discord"), QStringLiteral("Discord"), QStringLiteral("Discord call")},
        {QStringLiteral("meet"), QStringLiteral("Google Meet"), QStringLiteral("Google Meet call")},
    };
    return apps;
}

const CallApp *callAppFor(const QString &programId)
{
    // Each where a word starts, as ids run on after it: "DiscordCanary",
    // "com.microsoft.teams2", "com.tinyspeck.slackmacgap". Zoom alone is a
    // whole word, since other programs' names start with it.
    static const QRegularExpression word(
        QStringLiteral("(?:^|[^a-z])(?:(slack)|(teams)|(zoom)(?![a-z])|(discord))"),
        QRegularExpression::CaseInsensitiveOption);
    const QRegularExpressionMatch match = word.match(programId);
    if (!match.hasMatch()) {
        return nullptr;
    }
    const QString id = match.captured(match.lastCapturedIndex()).toLower();
    return &*std::ranges::find(callApps(), id, &CallApp::id);
}

const CallApp &googleMeet()
{
    return callApps().last();
}

bool isBrowserProgram(const QString &programId)
{
    // Browsers whose program names the catalog's words miss.
    static const QRegularExpression others(QStringLiteral("(?:^|[^a-z])(?:brave|edgemac|vivaldi|opera|librewolf|zen)(?:[^a-z]|$)"),
                                           QRegularExpression::CaseInsensitiveOption);
    Target program;
    program.applicationId = programId;
    return resolveApp(program, {}).category == AppCategory::Browser || others.match(programId).hasMatch();
}

bool showsMeetCall(const QStringList &windowTitles)
{
    // "Meet - abc-defg-hij" or "Meet – Weekly sync", after the app's own name
    // where Meet is installed as an app. The start page is "Google Meet".
    static const QRegularExpression call(QStringLiteral("^(?:Google Meet - )?Meet [-\\x{2013}\\x{2014}] \\S"));
    return std::ranges::any_of(windowTitles, [](const QString &title) { return call.match(title).hasMatch(); });
}

} // namespace speecher
