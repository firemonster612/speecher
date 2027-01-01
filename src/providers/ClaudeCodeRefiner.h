#pragma once

#include "providers/TranscriptRefiner.h"

#include <QDeadlineTimer>

class QJsonObject;

namespace speecher {

// Refines transcripts through a local, isolated Claude Code session that
// starts ahead of the prompt and reads its stream JSON output.
class ClaudeCodeRefiner final : public TranscriptRefiner {
    Q_OBJECT

public:
    using TranscriptRefiner::TranscriptRefiner;
    ~ClaudeCodeRefiner() override;

    // Starts an idle session for the selected model so refine() does not wait for it.
    std::optional<PreparationJob> createRefreshJob(const RefinementSettings &settings,
                                                   const AccountSettings &accounts) override;
    // Why Claude Code could not start, for the minute it is then left alone.
    std::optional<ProviderFailure> startFailure() const;
    // As createRefreshJob, then returns startFailure().
    std::optional<ProviderFailure> prepare(const RefinementSettings &settings,
                                           const AccountSettings &accounts) override;
    void refine(const QString &rawTranscript,
                const QStringList &vocabulary,
                const RefinementContext &context,
                const RefinementSettings &settings,
                const AccountSettings &accounts) override;
    void cancel() override;

signals:
    // Instead of failed(), for a prompt Claude Code never took: it doesn't
    // have the model, or didn't start (startFailure).
    void modelNotFound(const QString &model);
    void unavailable();

private:
    class Process;

    void warm(const ServiceChoice &choice);
    void sendPrompt();
    void readOutput(Process *process);
    void handleMessage(const QJsonObject &message);
    void fail(ProviderFailure failure);
    void stopProcess();

    Process *m_process = nullptr;
    QStringList m_arguments;
    std::optional<ProviderFailure> m_startFailure;
    QDeadlineTimer m_retry;
};

} // namespace speecher
