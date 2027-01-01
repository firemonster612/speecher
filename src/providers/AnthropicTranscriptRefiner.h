#pragma once

#include "providers/AnthropicApiRefiner.h"
#include "providers/ClaudeCodeRefiner.h"
#include "providers/TranscriptRefiner.h"

#include <QSet>

#include <functional>

namespace speecher {

// Claude with a plan's sign-in: through a warm Claude Code session where that
// can run it, else with the sign-in's token.
class AnthropicTranscriptRefiner final : public TranscriptRefiner {
    Q_OBJECT

public:
    explicit AnthropicTranscriptRefiner(QObject *parent = nullptr);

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
    bool usesClaudeCode(const RefinementSettings &settings, const AccountSettings &accounts) const;
    PreparationJob tokenJob(const AccountSettings &accounts);

    ClaudeCodeRefiner m_claudeCode;
    AnthropicApiRefiner m_api;
    QString m_accessToken;
    // The models Claude Code turned down since Speecher started.
    QSet<QString> m_missingModels;
    // Cleans up what Claude Code never took.
    std::function<void()> m_retryWithToken;
    // Counts requests, so a retry for one since canceled does nothing.
    quint64 m_request = 0;
};

} // namespace speecher
