#pragma once

#include "core/Target.h"

#include <QString>

namespace speecher {

// What /proc says about the process a Target belongs to.

// Empty when there is no such process.
QString processName(qint64 processId);
// Whether processId is ancestor, or was started by it, however far down.
bool isProcessOrAncestor(qint64 ancestor, qint64 processId);
// Whether another user, such as root, runs it.
bool isForeignPrivilegedProcess(qint64 processId);
// Whether it is a shell or an AI coding tool that a terminal runs.
bool processHasTerminalAncestor(qint64 processId);
// Whether an AI coding tool runs in the terminal target is, by its title or
// among the processes below it.
bool terminalHasAiCodingTool(const Target &target);

} // namespace speecher
