#pragma once

#include "core/AppSettings.h"
#include "core/ProviderFailure.h"

#include <QHash>
#include <QJsonArray>
#include <QJsonObject>
#include <QObject>
#include <QTimer>

namespace speecher {

class CodexAppServer;
enum class CodexHost;

// Runs one ephemeral ChatGPT turn at a time through a reusable helper.
class ChatGptTurn final : public QObject {
    Q_OBJECT

public:
    explicit ChatGptTurn(CodexHost host, QObject *parent = nullptr);

    // Each runs with the accounts' ChatGPT sign-in; another one than the
    // helper was opened with reopens it. Audio preparation also checks that
    // the signed-in account offers this model.
    void warm(const AccountSettings &accounts, const QString &audioModel = {});
    // The effort and tier use the app-server values. Empty values use its defaults.
    void start(const AccountSettings &accounts, const QString &model, const QString &effort, const QString &tier,
               const QString &instructions, const QJsonArray &input);
    void cancel();
    // Stops the helper, and any turn without a word.
    void close();
    // Includes requests waiting for the helper to start.
    bool active() const;

signals:
    void ready();
    void failed(const speecher::ProviderFailure &failure);
    // In place of failed: this Codex works but can't run the model. It doesn't
    // offer it for what the turn sends, or is too old to keep the turn to itself.
    void declined(const speecher::ProviderFailure &failure);
    void completed(const QString &text);
    void delta(const QString &text);

private:
    enum class State { Idle, Warming, Ready, WaitingForServer, StartingThread, RunningTurn };

    void serverReady();
    void listModels(const QString &cursor = {});
    void startThread();
    bool releaseThread();
    bool retryStandard(const QJsonObject &error);
    void handleReply(const QString &method, const QJsonObject &result);
    void handleNotification(const QString &method, const QJsonObject &params);
    void handleItem(const QString &method, const QJsonObject &params);
    void clearRequest(State next);
    void fail(const ProviderFailure &failure);
    // For a helper that stopped or stalled. An installed Codex that did so
    // before it took the turn is unavailable.
    void failServer(ProviderFailure failure);
    void decline(const QString &message);

    CodexAppServer *m_server;
    QTimer m_timeout;
    State m_state = State::Idle;
    bool m_sentOutput = false;
    bool m_hasAudio = false;
    QJsonObject m_threadParams;
    QJsonObject m_turnParams;
    QString m_audioModel;
    // The models the helper offers and what each takes, where that was asked.
    QHash<QString, QJsonArray> m_models;
    QString m_threadId;
    QString m_turnId;
    QHash<QString, QString> m_itemPhases;
    QString m_finalText;
};

} // namespace speecher
