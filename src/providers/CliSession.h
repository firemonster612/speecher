#pragma once

#include <QByteArray>
#include <QCoreApplication>
#include <QDeadlineTimer>
#include <QJsonValue>
#include <QProcess>
#include <QTemporaryDir>
#include <QTimer>

#include <optional>

namespace speecher {

// A provider's CLI, started ahead of the one prompt it answers, in an empty
// private directory that goes away with it.
class CliSession : public QProcess {
public:
    static constexpr int startupTimeoutMs = 10000;
    static constexpr int idleTimeoutMs = 5 * 60 * 1000;
    static constexpr int promptTimeoutMs = 120000;

    // A worker passes nullptr. Otherwise the session can outlive its owner while exiting.
    explicit CliSession(const QString &prefix, QObject *parent = QCoreApplication::instance());
    ~CliSession() override;

    std::optional<QByteArray> nextLine();
    bool overflowed() const { return bytesAvailable() > maxLineBytes; }
    // Blocking JSON-RPC probes run on workers. An error or timeout has no result.
    QJsonValue waitForResult(int id, const QDeadlineTimer &deadline);
    void retire(QObject *owner, int graceMs = 0);

    QTemporaryDir directory;
    QTimer timeout;

private:
    static constexpr qsizetype maxLineBytes = 16 * 1024 * 1024;
};

} // namespace speecher
