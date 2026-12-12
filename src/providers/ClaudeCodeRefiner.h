#pragma once

#include "providers/TranscriptRefiner.h"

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
    // Reports why the idle session could not start, at most once per failure.
    std::optional<ProviderFailure> prepare(const RefinementSettings &settings,
                                           const AccountSettings &accounts) override;
    void refine(const QString &rawTranscript,
                const QStringList &vocabulary,
                const RefinementContext &context,
                const RefinementSettings &settings,
                const AccountSettings &accounts) override;
    void cancel() override;

private:
    class Process;

    void warm(const ServiceChoice &choice);
    void sendPrompt();
    void readOutput(Process *process, bool atExit = false);
    void handleMessage(const QJsonObject &message);
    void fail(ProviderFailure failure);
    void stopProcess();

    Process *m_process = nullptr;
    QStringList m_arguments;
    std::optional<ProviderFailure> m_startupFailure;
};

} // namespace speecher
