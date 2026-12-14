#include "providers/OpenAiTranscriptRefiner.h"

#include "core/SecretStore.h"
#include "core/SettingsStore.h"
#include "providers/ChatGptTurn.h"
#include "providers/OpenAiRefiner.h"
#include "providers/ScreenCorrections.h"
#include "providers/TranscriptRefinementPrompt.h"

#include <QJsonObject>

#include <memory>
#include <utility>

namespace speecher {

OpenAiTranscriptRefiner::OpenAiTranscriptRefiner(SecretStore *secretStore, QObject *parent)
    : TranscriptRefiner(parent)
    , m_secretStore(secretStore)
    , m_refiner(new OpenAiRefiner(this))
    , m_plan(new ChatGptTurn(this))
{
    connect(m_plan, &ChatGptTurn::completed, this, [this](const QString &text) {
        if (std::exchange(m_planRequest, false)) emit completed(text);
    });
    connect(m_plan, &ChatGptTurn::failed, this, [this](const ProviderFailure &failure) {
        // A warm-up failure must not end a dictation still in progress.
        if (std::exchange(m_planRequest, false)) emit failed(failure);
    });
    connect(m_refiner, &OpenAiRefiner::delta, this, &OpenAiTranscriptRefiner::delta);
    connect(m_refiner, &OpenAiRefiner::completed, this, &OpenAiTranscriptRefiner::completed);
    connect(m_refiner, &OpenAiRefiner::failed, this, &OpenAiTranscriptRefiner::failed);
}

std::optional<PreparationJob> OpenAiTranscriptRefiner::createRefreshJob(const RefinementSettings &,
                                                                        const AccountSettings &accounts)
{
    // A sign-in an earlier job handed over belongs to the preparation it was
    // made for, which may never have come: settings can have changed since.
    m_authResolvedByJob = false;
    if (OpenAiAuthProvider::usesChatGptPlan(accounts)) {
        m_auth = {};
        m_plan->warm(accounts);
        return std::nullopt;
    }
    const bool automatic = accounts.openAiAuthMode == OpenAiAuthMode::Auto;
    const bool unreadKey = m_secretStore && !m_secretStore->isSecretKnown(SecretStore::Secret::OpenAiApiKey);
    if (!automatic && !(accounts.openAiAuthMode == OpenAiAuthMode::Settings && unreadKey)) {
        return std::nullopt;
    }
    if (unreadKey) m_secretStore->apiKey();
    auto resolved = std::make_shared<OpenAiAuth>();
    PreparationJob job;
    job.run = [accounts, resolved]() -> std::optional<ProviderFailure> {
        SettingsStore source;
        *resolved = OpenAiAuthProvider::forRefinement(source.secrets(), accounts).resolve();
        return resolved->failure();
    };
    job.apply = [this, resolved](const std::optional<ProviderFailure> &failure) {
        if (!failure && resolved->ok) {
            m_auth = *resolved;
            m_authResolvedByJob = true;
        }
    };
    return job;
}

std::optional<ProviderFailure> OpenAiTranscriptRefiner::prepare(const RefinementSettings &,
                                                               const AccountSettings &accounts)
{
    if (OpenAiAuthProvider::usesChatGptPlan(accounts)) {
        m_auth = {};
        m_authResolvedByJob = false;
        return std::nullopt;
    }
    if (std::exchange(m_authResolvedByJob, false)) {
        return std::nullopt;
    }
    m_auth = OpenAiAuthProvider::forRefinement(m_secretStore, accounts).resolve(false);
    return m_auth.failure();
}

void OpenAiTranscriptRefiner::refine(const QString &rawTranscript,
                                     const QStringList &vocabulary,
                                     const RefinementContext &context,
                                     const RefinementSettings &settings,
                                     const AccountSettings &accounts)
{
    const ServiceChoice choice = settings.services.choice(providerKey(ProviderId::OpenAi));
    if (OpenAiAuthProvider::usesChatGptPlan(accounts)) {
        m_refiner->cancel();
        const bool screenLearning = !context.learningFrames.isEmpty();
        // A rejected priority tier would replay the images at standard speed.
        const QString speed = screenLearning ? QString() : effectiveOpenAiSpeed(choice.speed, choice.model);
        const QString tier = speed == "fast" ? QStringLiteral("priority")
                           : speed == "ultrafast" ? QStringLiteral("ultrafast") : QStringLiteral("default");
        QJsonArray input;
        if (screenLearning) {
            disconnect(m_plan, &ChatGptTurn::delta, this, &OpenAiTranscriptRefiner::delta);
            input = screenCorrectionContent(rawTranscript, vocabulary, context.learningFrames,
                                            ScreenImageFormat::CodexAppServer);
        } else {
            connect(m_plan, &ChatGptTurn::delta, this, &OpenAiTranscriptRefiner::delta, Qt::UniqueConnection);
            const QString message = transcriptRefinementUserMessage(rawTranscript, vocabulary, context);
            input.append(QJsonObject{{"type", "text"}, {"text", message}});
            if (context.hasScreenshot() && !context.editSelection && !context.target.secure && !context.target.hasSelection()) {
                const QString url = QStringLiteral("data:%1;base64,%2")
                    .arg(context.screenshotMediaType, QString::fromLatin1(context.screenshotData.toBase64()));
                input.append(QJsonObject{{"type", "image"}, {"url", url}});
            }
        }
        m_planRequest = true;
        m_plan->start(accounts, choice.model, openAiReasoningEffort(choice.effort, choice.model), tier,
                      screenLearning ? screenCorrectionSystemPrompt() : refinementSystemPrompt(settings.style, context),
                      input);
        return;
    }
    // Proxy settings can change between requests.
    if (!m_auth.ok || accounts.openAiAuthMode == OpenAiAuthMode::Cliproxy) {
        if (const std::optional<ProviderFailure> failure = prepare(settings, accounts)) {
            emit failed(*failure);
            return;
        }
    }

    m_refiner->refine(rawTranscript,
                      vocabulary,
                      m_auth.bearerToken,
                      m_auth.organization,
                      m_auth.project,
                      m_auth.endpointBase,
                      m_auth.accountId,
                      choice.model,
                      choice.effort,
                      choice.speed,
                      settings.style,
                      context);
}

void OpenAiTranscriptRefiner::cancel()
{
    m_planRequest = false;
    m_plan->cancel();
    m_refiner->cancel();
}

} // namespace speecher
