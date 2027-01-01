#include "providers/OpenAiTranscriptRefiner.h"

#include "providers/ChatGptRoute.h"
#include "providers/OpenAiRefiner.h"
#include "providers/ScreenCorrections.h"
#include "providers/TranscriptRefinementPrompt.h"

#include <QJsonObject>

#include <utility>

namespace speecher {
namespace {

ServiceChoice chatGptChoice(const RefinementSettings &settings)
{
    return settings.services.choice(providerKey(ProviderId::OpenAi));
}

} // namespace

OpenAiTranscriptRefiner::OpenAiTranscriptRefiner(QObject *parent)
    : TranscriptRefiner(parent)
    , m_chatGpt(new ChatGptRoute(this))
{
    connect(m_chatGpt, &ChatGptRoute::completed, this, [this](const QString &text) {
        if (std::exchange(m_request, false)) emit completed(text);
    });
    connect(m_chatGpt, &ChatGptRoute::failed, this, [this](const ProviderFailure &failure) {
        // A warm-up failure must not end a dictation still in progress.
        if (std::exchange(m_request, false)) emit failed(failure);
    });
}

std::optional<PreparationJob> OpenAiTranscriptRefiner::createRefreshJob(const RefinementSettings &settings,
                                                                        const AccountSettings &accounts)
{
    m_chatGpt->warm(accounts, chatGptChoice(settings).model);
    return std::nullopt;
}

std::optional<ProviderFailure> OpenAiTranscriptRefiner::prepare(const RefinementSettings &, const AccountSettings &)
{
    return std::nullopt;
}

void OpenAiTranscriptRefiner::refine(const QString &rawTranscript,
                                     const QStringList &vocabulary,
                                     const RefinementContext &context,
                                     const RefinementSettings &settings,
                                     const AccountSettings &accounts)
{
    const ServiceChoice choice = chatGptChoice(settings);
    const bool screenLearning = !context.learningFrames.isEmpty();
    // A rejected priority tier would replay the images at standard speed.
    const QString speed = screenLearning ? QString() : effectiveOpenAiSpeed(choice.speed, choice.model);
    const QString tier = speed == "fast" ? QStringLiteral("priority")
                       : speed == "ultrafast" ? QStringLiteral("ultrafast") : QStringLiteral("default");
    QJsonArray input;
    if (screenLearning) {
        disconnect(m_chatGpt, &ChatGptRoute::delta, this, &OpenAiTranscriptRefiner::delta);
        input = screenCorrectionContent(rawTranscript, vocabulary, context.learningFrames,
                                        ScreenImageFormat::CodexAppServer);
    } else {
        connect(m_chatGpt, &ChatGptRoute::delta, this, &OpenAiTranscriptRefiner::delta, Qt::UniqueConnection);
        const QString message = transcriptRefinementUserMessage(rawTranscript, vocabulary, context);
        input.append(QJsonObject{{"type", "text"}, {"text", message}});
        if (context.hasScreenshot() && !context.editSelection && !context.target.secure && !context.target.hasSelection()) {
            const QString url = QStringLiteral("data:%1;base64,%2")
                .arg(context.screenshotMediaType, QString::fromLatin1(context.screenshotData.toBase64()));
            input.append(QJsonObject{{"type", "image"}, {"url", url}});
        }
    }
    m_request = true;
    m_chatGpt->start(accounts, choice.model, openAiReasoningEffort(choice.effort, choice.model), tier,
                     screenLearning ? screenCorrectionSystemPrompt() : refinementSystemPrompt(settings.style, context),
                     input);
}

void OpenAiTranscriptRefiner::cancel()
{
    m_request = false;
    m_chatGpt->cancel();
}

} // namespace speecher
