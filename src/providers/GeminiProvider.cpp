#include "providers/GeminiProvider.h"

#include "core/VocabularyLimit.h"
#include "core/settings/SpokenLanguages.h"
#include "providers/GeminiTurn.h"
#include "providers/PcmWav.h"
#include "providers/SignInCheck.h"
#include "providers/SpeechAudio.h"
#include "providers/TranscriptRefinementPrompt.h"

namespace speecher {

namespace {

// Only a definite sign-out rules out a turn. An inconclusive status check
// leaves the decision to the request.
PreparationJob antigravityLoginCheck(const std::optional<ProviderFailure> &failure)
{
    return PreparationJob{.run = [failure]() -> std::optional<ProviderFailure> {
        if (failure) return failure;
        const auto login = checkAntigravitySignIn();
        if (login.state == SignInState::Missing) {
            return ProviderFailure{ProviderFailureKind::Authentication, login.detail};
        }
        return std::nullopt;
    }};
}

} // namespace

GeminiSpeechTranscriber::GeminiSpeechTranscriber(QObject *parent)
    : UploadSpeechTranscriber(QStringLiteral("Gemini"), parent, 60000, 60000)
    , m_turn(new GeminiTurn(this))
{
    connect(m_turn, &GeminiTurn::completed, this, [this](const QString &text) {
        acceptTranscript(text.trimmed() == kSilenceMarker ? QString() : text);
    });
    connect(m_turn, &GeminiTurn::failed, this, [this](const ProviderFailure &failure) { rejectUpload(failure); });
}

std::optional<PreparationJob> GeminiSpeechTranscriber::createPrepareJob(const SpeechSettings &settings,
                                                                        const AccountSettings &accounts)
{
    if (accounts.geminiAuthMode != GeminiAuthMode::Antigravity) return std::nullopt;
    return antigravityLoginCheck(prepare(settings, accounts));
}

std::optional<ProviderFailure> GeminiSpeechTranscriber::prepare(const SpeechSettings &settings,
                                                                const AccountSettings &accounts)
{
    m_accounts = accounts;
    m_model = geminiModel(settings.services);
    return GeminiTurn::check(accounts, m_model);
}

void GeminiSpeechTranscriber::readSettings(const SpeechSettings &settings)
{
    m_language = requestedSpokenLanguage(settings.language);
    m_vocabulary = VocabularyLimit::limited(settings.vocabulary);
}

void GeminiSpeechTranscriber::startAttempt(quint64 id, const SpeechSettings &settings, const SpeechAttemptOptions &options)
{
    m_cleanup = options.cleanup;
    UploadSpeechTranscriber::startAttempt(id, settings, options);
}

void GeminiSpeechTranscriber::cancelAttempt(quint64 id)
{
    if (id == attemptId()) m_turn->cancel();
    UploadSpeechTranscriber::cancelAttempt(id);
}

bool GeminiSpeechTranscriber::uploading() const
{
    return m_turn->active();
}

void GeminiSpeechTranscriber::postAudio(const QByteArray &pcm, const QString &)
{
    RefinementContext context = m_cleanup ? m_cleanup->context : RefinementContext{};
    if (m_cleanup && m_cleanup->addScreenshotContext && !context.target.secure
        && !context.editSelection && !context.target.hasSelection()) {
        m_cleanup->addScreenshotContext(context);
    }
    const QString instructions = audioTranscriptionSystemPrompt(m_cleanup ? m_cleanup->style : QString(), context,
                                                                m_cleanup.has_value())
        + QStringLiteral("\nFor silence return exactly %1 instead of empty text.").arg(kSilenceMarker);
    const QString message = audioTranscriptionUserMessage(m_language, m_cleanup ? m_cleanup->vocabulary : m_vocabulary,
                                                          context);
    m_turn->start(m_accounts, m_model, instructions, message, context, wavFromPcm16Mono(pcm, kSpeechSampleRateHz));
}

GeminiTranscriptRefiner::GeminiTranscriptRefiner(QObject *parent)
    : TranscriptRefiner(parent)
    , m_turn(new GeminiTurn(this))
{
    connect(m_turn, &GeminiTurn::completed, this, &TranscriptRefiner::completed);
    connect(m_turn, &GeminiTurn::failed, this, &TranscriptRefiner::failed);
}

std::optional<PreparationJob> GeminiTranscriptRefiner::createRefreshJob(const RefinementSettings &settings,
                                                                         const AccountSettings &accounts)
{
    if (accounts.geminiAuthMode != GeminiAuthMode::Antigravity) return std::nullopt;
    return antigravityLoginCheck(prepare(settings, accounts));
}

std::optional<ProviderFailure> GeminiTranscriptRefiner::prepare(const RefinementSettings &settings,
                                                                const AccountSettings &accounts)
{
    return GeminiTurn::check(accounts, geminiModel(settings.services));
}

void GeminiTranscriptRefiner::refine(const QString &rawTranscript, const QStringList &vocabulary,
                                     const RefinementContext &context, const RefinementSettings &settings,
                                     const AccountSettings &accounts)
{
    if (auto failure = prepare(settings, accounts)) {
        emit failed(*failure);
        return;
    }
    if (!context.learningFrames.isEmpty()) {
        emit failed({ProviderFailureKind::Unavailable, QStringLiteral("Gemini doesn't support screen learning.")});
        return;
    }
    m_turn->start(accounts, geminiModel(settings.services),
                  refinementSystemPrompt(settings.style, context),
                  transcriptRefinementUserMessage(rawTranscript, vocabulary, context), context);
}

void GeminiTranscriptRefiner::cancel()
{
    m_turn->cancel();
}

} // namespace speecher
