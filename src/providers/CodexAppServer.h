#pragma once

#include "core/ProviderFailure.h"

#include <QHash>
#include <QJsonObject>
#include <QObject>
#include <QTemporaryDir>
#include <QTimer>

class QProcess;

namespace speecher {

// Runs one isolated Codex app-server over stdio and exchanges JSON-RPC
// messages with it. start() also confirms the ChatGPT sign-in before turns.
class CodexAppServer final : public QObject {
    Q_OBJECT
public:
    static constexpr int requestTimeoutMs = 20000;

    explicit CodexAppServer(QObject *parent = nullptr);
    ~CodexAppServer() override;

    static bool available();
    // The private Codex home every Speecher helper shares; empty when the
    // platform has no config location.
    static QString profile();
    // Opens the helper for turns and emits ready once ChatGPT is signed in.
    void start();
    // Opens the helper and forwards every reply, starting with initialize.
    void open();
    void stop();
    void request(const QString &method, const QJsonObject &params);
    bool awaiting(const QString &method) const { return m_requests.key(method) != 0; }
    void ignoreReplies(const QString &method);
    void restartTimeout(int ms) { m_timeout.start(ms); }

signals:
    void ready();
    void reply(const QString &method, const QJsonObject &result);
    void requestRejected(const QJsonObject &error);
    void notification(const QString &method, const QJsonObject &params);
    void failed(const speecher::ProviderFailure &failure);

private:
    void invalidate();
    void send(const QJsonObject &message);
    void receive(const QJsonObject &message);
    void readAccount(const QJsonObject &account);
    void fail(ProviderFailureKind kind, const QString &message);

    QProcess *m_process = nullptr;
    QTemporaryDir m_directory;
    QTimer m_timeout;
    QHash<int, QString> m_requests;
    int m_nextId = 0;
    bool m_forTurns = false;
    bool m_ready = false;
};

} // namespace speecher
