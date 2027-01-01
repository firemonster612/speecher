#pragma once

#include "providers/TranscriptRefiner.h"

namespace speecher {

class ChatGptRoute;

// Cleans up text on the person's ChatGPT plan, with the ChatGPT sign-in.
class OpenAiTranscriptRefiner final : public TranscriptRefiner {
    Q_OBJECT

public:
    explicit OpenAiTranscriptRefiner(QObject *parent = nullptr);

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
    ChatGptRoute *m_chatGpt;
    bool m_request = false;
};

} // namespace speecher
