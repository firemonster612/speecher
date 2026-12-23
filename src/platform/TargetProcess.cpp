#include "platform/TargetProcess.h"

#include "core/Apps.h"

#include <QFile>
#include <QRegularExpression>
#include <QSet>

#include <unistd.h>

namespace speecher {
namespace {

constexpr int maximumDescendantProcesses = 64;
constexpr int maximumAncestorProcesses = 16;

qint64 parentProcessId(qint64 processId)
{
    QFile file(QStringLiteral("/proc/%1/status").arg(processId));
    if (!file.open(QIODevice::ReadOnly | QIODevice::Text)) return 0;
    const QRegularExpressionMatch match = QRegularExpression(
        QStringLiteral("(?m)^PPid:\\s+(\\d+)")).match(QString::fromUtf8(file.readAll()));
    return match.hasMatch() ? match.captured(1).toLongLong() : 0;
}

bool processLooksLikeAiCodingTool(qint64 processId)
{
    QStringList commandLine;
    QFile file(QStringLiteral("/proc/%1/cmdline").arg(processId));
    if (file.open(QIODevice::ReadOnly)) {
        for (const QByteArray &argument : file.read(16 * 1024).split('\0')) {
            commandLine.append(QString::fromLocal8Bit(argument));
        }
    }
    return isAiCodingProcess(processName(processId), commandLine);
}

} // namespace

QString processName(qint64 processId)
{
    QFile file(QStringLiteral("/proc/%1/comm").arg(processId));
    return file.open(QIODevice::ReadOnly) ? QString::fromUtf8(file.readAll()).trimmed() : QString();
}

bool isProcessOrAncestor(qint64 ancestor, qint64 processId)
{
    for (int depth = 0; processId > 1 && depth < maximumAncestorProcesses; ++depth) {
        if (processId == ancestor) return true;
        processId = parentProcessId(processId);
    }
    return false;
}

bool isForeignPrivilegedProcess(qint64 processId)
{
    if (processId <= 0) {
        return false;
    }
    QFile status(QStringLiteral("/proc/%1/status").arg(processId));
    if (!status.open(QIODevice::ReadOnly | QIODevice::Text)) {
        return false;
    }
    const QRegularExpressionMatch match = QRegularExpression(
        QStringLiteral("(?m)^Uid:\\s+(\\d+)")).match(QString::fromUtf8(status.readAll()));
    return match.hasMatch() && match.captured(1).toUInt() != uint(getuid());
}

bool processHasTerminalAncestor(qint64 processId)
{
    static const QSet<QString> shells{
        QStringLiteral("bash"),
        QStringLiteral("dash"),
        QStringLiteral("fish"),
        QStringLiteral("nu"),
        QStringLiteral("screen"),
        QStringLiteral("sh"),
        QStringLiteral("tmux"),
        QStringLiteral("zsh"),
    };
    const QString currentProcess = processName(processId).toLower();
    if (!shells.contains(currentProcess) && !processLooksLikeAiCodingTool(processId)) {
        return false;
    }

    QSet<qint64> visited;
    for (int depth = 0; processId > 1 && depth < maximumAncestorProcesses; ++depth) {
        processId = parentProcessId(processId);
        if (processId <= 1 || visited.contains(processId)) break;
        visited.insert(processId);

        Target ancestor;
        ancestor.processName = processName(processId);
        QFile cmdline(QStringLiteral("/proc/%1/cmdline").arg(processId));
        if (cmdline.open(QIODevice::ReadOnly)) {
            ancestor.applicationName = QString::fromLocal8Bit(cmdline.read(4096)).replace(QChar::Null, QLatin1Char(' '));
        }
        if (isTerminalTarget(ancestor)) return true;
    }
    return false;
}

bool terminalHasAiCodingTool(const Target &target)
{
    if (terminalTitleNamesAiCodingTool(target)) {
        return true;
    }

    QList<qint64> pending{target.processId};
    QSet<qint64> visited;
    while (!pending.isEmpty() && visited.size() < maximumDescendantProcesses) {
        const qint64 processId = pending.takeFirst();
        if (processId <= 0 || visited.contains(processId)) continue;
        visited.insert(processId);
        if (processLooksLikeAiCodingTool(processId)) return true;

        QFile children(QStringLiteral("/proc/%1/task/%1/children").arg(processId));
        if (!children.open(QIODevice::ReadOnly)) continue;
        const QStringList childIds = QString::fromLatin1(children.readAll()).split(
            QRegularExpression(QStringLiteral("\\s+")), Qt::SkipEmptyParts);
        for (const QString &childId : childIds) {
            bool valid = false;
            const qint64 childProcessId = childId.toLongLong(&valid);
            if (valid && !visited.contains(childProcessId)) pending.append(childProcessId);
        }
    }
    return false;
}

} // namespace speecher
