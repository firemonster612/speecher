#include "providers/CliSession.h"

#include <QDir>
#include <QJsonDocument>
#include <QJsonObject>

namespace speecher {

CliSession::CliSession(const QString &prefix, QObject *parent)
    : QProcess(parent)
    , directory(QDir::temp().filePath(prefix + QStringLiteral("-XXXXXX")))
{
    timeout.setSingleShot(true);
    setWorkingDirectory(directory.path());
    setStandardErrorFile(QProcess::nullDevice());
}

CliSession::~CliSession()
{
    // A headless run can exit as soon as the result arrives, before the event
    // loop observes the child exiting. Keep its directory alive until the
    // process has stopped.
    if (state() != QProcess::NotRunning) {
        kill();
        waitForFinished(250);
    }
}

std::optional<QByteArray> CliSession::nextLine()
{
    if (!canReadLine() && (state() != QProcess::NotRunning || !bytesAvailable())) return std::nullopt;
    return readLine().trimmed();
}

QJsonValue CliSession::waitForResult(int id, const QDeadlineTimer &deadline)
{
    while (!deadline.hasExpired()) {
        if (const auto line = nextLine()) {
            const auto message = QJsonDocument::fromJson(*line).object();
            if (message.value("id").toInt() == id) return message.value("result");
        } else if (overflowed() || !waitForReadyRead(int(deadline.remainingTime()))) {
            break;
        }
    }
    return {};
}

void CliSession::retire(QObject *owner, int graceMs)
{
    disconnect(owner);
    timeout.disconnect(owner);
    timeout.stop();
    if (state() == QProcess::NotRunning) {
        deleteLater();
        return;
    }
    connect(this, &QProcess::stateChanged, this, [this](QProcess::ProcessState state) {
        if (state == QProcess::NotRunning) deleteLater();
    });
    if (graceMs) {
        closeWriteChannel();
        connect(&timeout, &QTimer::timeout, this, &QProcess::kill);
        timeout.start(graceMs);
    } else {
        connect(this, &QProcess::started, this, &QProcess::kill);
        kill();
    }
}

} // namespace speecher
