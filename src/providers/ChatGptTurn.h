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

// Runs one ephemeral ChatGPT turn at a time through a reusable helper.
class ChatGptTurn final : public QObject {
    Q_OBJECT

public:
    explicit ChatGptTurn(QObject *parent = nullptr);

    // Each runs with the accounts' ChatGPT sign-in; another one than the
    // helper was opened with reopens it. Audio preparation also checks that
    // the signed-in account offers this model.
    void warm(const AccountSettings &accounts, const QString &audioModel = {});
    // The effort and tier use the app-server values. Empty values use its defaults.
    void start(const AccountSettings &accounts, const QString &model, const QString &effort, const QString &tier,
               const QString &instructions, const QJsonArray &input);
    void cancel();
    // Includes requests waiting for the helper to start.
    bool active() const;

signals:
    void ready();
    void failed(const speecher::ProviderFailure &failure);
    void completed(const QString &text);
    void delta(const QString &text);

private:
    enum class State { Idle, Warming, Ready, WaitingForServer, StartingThread, RunningTurn };

    void serverReady();
    void checkAudioModel(const QString &cursor = {});
    void startThread();
    bool releaseThread();
    bool retryStandard(const QJsonObject &error);
    void handleReply(const QString &method, const QJsonObject &result);
    void handleNotification(const QString &method, const QJsonObject &params);
    void handleItem(const QString &method, const QJsonObject &params);
    void clearRequest(State next);
    void close();
    void fail(const ProviderFailure &failure);

    CodexAppServer *m_server;
    // The sign-in the helper was last started with.
    AccountSettings m_accounts;
    QTimer m_timeout;
    State m_state = State::Idle;
    bool m_sentOutput = false;
    bool m_hasAudio = false;
    QJsonObject m_threadParams;
    QJsonObject m_turnParams;
    QString m_audioModel;
    QString m_threadId;
    QString m_turnId;
    QHash<QString, QString> m_itemPhases;
    QString m_finalText;
};

} // namespace speecher
