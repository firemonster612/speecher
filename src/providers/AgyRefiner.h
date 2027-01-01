#pragma once

#include "core/ProviderFailure.h"
#include "core/ProviderRatings.h"

#include <QDeadlineTimer>
#include <QObject>
#include <QSet>

#include <functional>

class QJsonArray;
class QJsonObject;

namespace speecher {

struct AccountSettings;
struct RefinementContext;

// Cleans up text or a recording through the Antigravity CLI's Agent Client
// Protocol server, in a private session without tools that starts ahead of the
// prompt.
class AgyRefiner final : public QObject {
    Q_OBJECT

public:
    // With audio, the CLI must also take recordings.
    explicit AgyRefiner(bool audio = false, QObject *parent = nullptr);
    ~AgyRefiner() override;

    // The models the CLI offers in a session, its own default first, or none
    // while it isn't installed or signed in. Blocking, worker threads only.
    static QList<RefinementModel> offeredModels();
    // As offeredModels, asked again only once a session has failed.
    static QList<RefinementModel> knownModels();

    // Whether the model runs here rather than with the sign-in's token.
    bool usesAntigravityCli(const AccountSettings &accounts, const QString &model) const;
    // Starts a session with the model unless one is waiting.
    void warm(const QString &model);
    void refine(const QString &model, const QString &instructions, const QString &message,
                const RefinementContext &context, std::function<void()> fallback, const QByteArray &wav = {});
    void cancel();

signals:
    void delta(const QString &text);
    void completed(const QString &text);
    void failed(const speecher::ProviderFailure &failure);

private:
    class Process;

    void sendPrompt();
    void readOutput(Process *process);
    void handleMessage(const QJsonObject &message);
    void handleResult(const QJsonObject &result);
    void turnDown(const QString &reason);
    void fail(const ProviderFailure &failure);
    void stopProcess();

    const bool m_audio;
    Process *m_process = nullptr;
    QString m_model;
    // The models the CLI can't run, as found since Speecher started.
    QSet<QString> m_missingModels;
    // The CLI takes no recordings, which this job needs.
    bool m_deaf = false;
    // A CLI that didn't start is left alone until then.
    QDeadlineTimer m_retry;
};

} // namespace speecher
