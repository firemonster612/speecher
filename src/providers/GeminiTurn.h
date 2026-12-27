#pragma once

#include "core/AppSettings.h"
#include "core/ProviderFailure.h"

#include <QNetworkAccessManager>
#include <QTimer>

namespace speecher {

// One stateless dictation or cleanup request. Antigravity keeps its own sign-in.
class GeminiTurn final : public QObject {
    Q_OBJECT

public:
    explicit GeminiTurn(QObject *parent);
    ~GeminiTurn() override;

    static std::optional<ProviderFailure> check(const AccountSettings &accounts, const QString &model = kGeminiModel);
    void start(const AccountSettings &accounts, const QString &model, const QString &instructions,
               const QString &message, const RefinementContext &context, const QByteArray &wav = {});
    bool active() const { return m_process || m_reply; }
    void cancel();

signals:
    void completed(const QString &text);
    void failed(const speecher::ProviderFailure &failure);

private:
    void finish(const QString &text);
    void fail(const ProviderFailure &failure);
    void readReply();
    void startAntigravity(const QString &model, const QString &instructions, const QString &message,
                          const QByteArray &wav, const QByteArray &screenshot);
    void readOutput();
    class Process;

    QTimer m_timer;
    QNetworkAccessManager m_network;
    QNetworkReply *m_reply = nullptr;
    Process *m_process = nullptr;
};

} // namespace speecher
