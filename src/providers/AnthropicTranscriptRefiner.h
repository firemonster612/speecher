#pragma once

#include "providers/TranscriptRefiner.h"

class QJsonObject;

namespace speecher {

class AnthropicApiRefiner;

class AnthropicTranscriptRefiner final : public TranscriptRefiner {
    Q_OBJECT

public:
    explicit AnthropicTranscriptRefiner(QObject *parent = nullptr);
    ~AnthropicTranscriptRefiner() override;

    std::optional<PreparationJob> createRefreshJob(const RefinementSettings &settings,
                                                   const AccountSettings &accounts) override;
    std::optional<ProviderFailure> prepare(const RefinementSettings &settings,
                                           const AccountSettings &accounts) override;
    void refine(const QString &rawTranscript,
                const QStringList &vocabulary,
                const RefinementContext &context,
                const RefinementSettings &settings,
                const AccountSettings &accounts) override;
    void cancel() override;

private:
    class ClaudeCodeProcess;

    void warmClaudeCode(const ServiceChoice &choice);
    void sendClaudeCodePrompt();
    void readClaudeCodeOutput(ClaudeCodeProcess *process, bool atExit = false);
    void handleClaudeCodeMessage(const QJsonObject &message);
    void failClaudeCode(ProviderFailure failure);
    void stopClaudeCode();

    AnthropicApiRefiner *m_apiRefiner;
    ClaudeCodeProcess *m_claudeCode = nullptr;
    QStringList m_claudeCodeArguments;
    std::optional<ProviderFailure> m_startupFailure;
};

} // namespace speecher
