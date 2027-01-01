#pragma once

#include "core/AppSettings.h"
#include "core/ProviderFailure.h"

#include <QDeadlineTimer>
#include <QObject>
#include <QSet>

#include <functional>

class QJsonArray;

namespace speecher {

class ChatGptTurn;

// Runs ChatGPT turns with the ChatGPT sign-in: in the installed Codex when
// that is the sign-in and it can run the model, else in Speecher's own helper.
class ChatGptRoute final : public QObject {
    Q_OBJECT

public:
    explicit ChatGptRoute(QObject *parent = nullptr);

    void warm(const AccountSettings &accounts, const QString &model, bool audio = false);
    void start(const AccountSettings &accounts, const QString &model, const QString &effort, const QString &tier,
               const QString &instructions, const QJsonArray &input);
    void cancel();
    bool active() const;

signals:
    void ready();
    void failed(const speecher::ProviderFailure &failure);
    void completed(const QString &text);
    void delta(const QString &text);

private:
    void run(const AccountSettings &accounts, const QString &model, const std::function<void(ChatGptTurn *)> &request);
    void leaveCodex(const ProviderFailure &failure);

    ChatGptTurn *m_codex;
    ChatGptTurn *m_helper;
    QSet<QString> m_missingModels;
    QDeadlineTimer m_retry;
    // Only the installed CLI's pending request can fall back, before any output.
    QString m_model;
    std::function<void(ChatGptTurn *)> m_fallback;
};

} // namespace speecher
