#pragma once

#include "platform/atspi/AtSpiAccess.h"

#ifdef SPEECHER_WITH_ATSPI

#include <QHash>
#include <QString>
#include <QStringList>

#include <functional>
#include <optional>

namespace speecher::atspi {

// Which processes on the accessibility bus are other apps, asking the bus
// about each once. Speecher's own Qt bridge must never be read from here.
class ForeignProcesses {
public:
    // False too for one the bus can't tell about.
    bool contains(const QString &busName);
    bool owns(AtspiAccessible *accessible);

private:
    QHash<QString, bool> m_foreign;
};

// The control with keyboard focus, and the application it is in.
struct FocusedControl {
    AccessibleHandle application;
    QString applicationName;
    qint64 processId = 0;
    QString processName;
    AccessibleHandle control;
};

// Looks through the other apps for a bounded time. Where no control reports
// focus, control is the likeliest active window. Nothing when there is none,
// the time ran out or accessibility can't be reached.
std::optional<FocusedControl> findFocusedControl(ForeignProcesses &foreign);

// The titles of a program's windows, by the process that uses the sound
// server and what it calls itself there: a browser does that from a process
// of its own ("Google Chrome input"), and from a sandbox under a process id
// that means nothing outside. Empty when there are none, the time ran out or
// accessibility can't be reached.
QStringList windowTitles(qint64 processId, const QString &soundName);

// Visits object, then each object above it up to its application, until visit
// returns true or one isn't another app's.
void visitUpwards(AtspiAccessible *object, ForeignProcesses &foreign,
                  const std::function<bool(AtspiAccessible *)> &visit);

} // namespace speecher::atspi

#endif
