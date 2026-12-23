#pragma once

#include <QList>
#include <QString>
#include <QStringList>

#include <optional>

// The apps whose calls Speecher notices, and what it does about a call.

namespace speecher {

// What Speecher does when an app's call starts: "ask", "record" or "ignore".
enum class CallAppChoice { Ask, Record, Ignore };
QString callAppChoiceName(CallAppChoice choice);
std::optional<CallAppChoice> callAppChoiceFromName(const QString &name);

// What Speecher does about the call's recording when the call ends: "stop"
// (after 15 seconds), "ask" or "keep".
enum class CallEndChoice { Stop, Ask, Keep };
QString callEndChoiceName(CallEndChoice choice);
CallEndChoice callEndChoiceFromName(const QString &name);

struct CallApp {
    QString id;
    // As settings list it.
    QString name;
    // What it calls a call: "Slack huddle".
    QString callName;
};

// In the order settings list them.
const QList<CallApp> &callApps();
// The app a program is, by the id a system knows it by (a program name or
// a bundle id), or null. Never Google Meet, which is a page in a browser.
const CallApp *callAppFor(const QString &programId);
const CallApp &googleMeet();
// Whether a program can have Google Meet open.
bool isBrowserProgram(const QString &programId);
// Whether one of a browser's windows shows a Google Meet call, rather than
// Meet's own start page.
bool showsMeetCall(const QStringList &windowTitles);

} // namespace speecher
