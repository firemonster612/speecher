#include "providers/AstraPlanTranscriber.h"

#include "core/VocabularyLimit.h"
#include "core/settings/SpokenLanguages.h"
#include "providers/ChatGptTurn.h"
#include "providers/CodexAppServer.h"
#include "providers/PcmWav.h"
#include "providers/SpeechAudio.h"
#include "providers/TranscriptRefinementPrompt.h"

#include <QFuture>
#include <QJsonArray>
#include <QJsonObject>

#include <utility>

namespace speecher {
namespace {

constexpr int answerTimeoutMs = 60000;
constexpr qsizetype maxPcmBytes = 20 * 60 * kSpeechBytesPerSecond;
constexpr qsizetype maxInlineBytes = 50 * 1024 * 1024;
constexpr qsizetype wavHeaderBytes = 44;
const auto astraModel = QStringLiteral("gpt-6.3-astra");
const auto silenceMarker = QStringLiteral("[SPEECHER_NO_SPEECH]");

} // namespace

AstraPlanTranscriber::AstraPlanTranscriber(QObject *parent)
    : UploadSpeechTranscriber(QStringLiteral("ChatGPT"), parent, answerTimeoutMs, answerTimeoutMs)
    , m_turn(new ChatGptTurn(this))
{
    connect(m_turn, &ChatGptTurn::ready, this, [this] { finishPreparation(std::nullopt); });
    connect(m_turn, &ChatGptTurn::failed, this, [this](const ProviderFailure &failure) {
        const bool wasUploading = std::exchange(m_uploading, false);
        if (!wasUploading || m_preparation) finishPreparation(failure);
        if (wasUploading) rejectUpload(failure);
    });
    connect(m_turn, &ChatGptTurn::completed, this, [this](const QString &text) {
        m_uploading = false;
        acceptTranscript(text == silenceMarker ? QString() : text);
    });
    connect(this, &SpeechTranscriber::attemptConnected, this, [this] { m_attemptActive = true; });
    connect(this, &SpeechTranscriber::attemptCompleted, this, [this] { m_attemptActive = false; });
    connect(this, &SpeechTranscriber::failed, this, [this] { m_attemptActive = false; });
}

// Let SpeechChain try the next service while it still has the audio.
// QProcess stays on the event loop. Only the preparation worker waits.
std::optional<PreparationJob> AstraPlanTranscriber::createPrepareJob(const SpeechSettings &, const AccountSettings &)
{
    auto &pending = m_preparation.emplace();
    pending.start();
    auto result = pending.future();
    m_turn->warm(astraModel);
    return PreparationJob{.run = [result]() mutable -> std::optional<ProviderFailure> {
        result.waitForFinished();
        if (result.isCanceled()) return ProviderFailure{ProviderFailureKind::Cancelled, {}};
        return result.result();
    }};
}

void AstraPlanTranscriber::finishPreparation(std::optional<ProviderFailure> failure)
{
    m_prepareFailure = failure;
    if (m_preparation) {
        m_preparation->addResult(std::move(failure));
        m_preparation->finish();
        m_preparation.reset();
    }
}

std::optional<ProviderFailure> AstraPlanTranscriber::prepare(const SpeechSettings &, const AccountSettings &)
{
    if (!CodexAppServer::available()) {
        return ProviderFailure{ProviderFailureKind::Unavailable, QStringLiteral("ChatGPT needs the Codex app-server helper.")};
    }
    m_prepareFailure.reset();
    m_turn->warm(astraModel);
    return std::exchange(m_prepareFailure, std::nullopt);
}

void AstraPlanTranscriber::readSettings(const SpeechSettings &settings)
{
    const auto choice = settings.services.choice(QStringLiteral("chatgpt-astra"));
    m_tier = choice.speed == QStringLiteral("fast") ? QStringLiteral("priority") : QStringLiteral("default");
    m_language = requestedSpokenLanguage(settings.language);
    m_vocabulary = VocabularyLimit::limited(settings.vocabulary);
}

void AstraPlanTranscriber::startAttempt(quint64 id, const SpeechSettings &settings, const SpeechAttemptOptions &options)
{
    m_cleanup = options.cleanup;
    UploadSpeechTranscriber::startAttempt(id, settings, options);
}

void AstraPlanTranscriber::cancelAttempt(quint64 id)
{
    UploadSpeechTranscriber::cancelAttempt(id);
    if (id == attemptId() && std::exchange(m_attemptActive, false)) {
        m_uploading = false;
        m_prepareFailure.reset();
        m_preparation.reset();
        m_turn->cancel();
    }
}

bool AstraPlanTranscriber::uploading() const
{
    return m_turn->active();
}

void AstraPlanTranscriber::postAudio(const QByteArray &pcm, const QString &)
{
    const auto audioPrefix = QStringLiteral("data:audio/wav;base64,");
    if (pcm.size() > maxPcmBytes) {
        rejectUpload({ProviderFailureKind::Unavailable,
                      QStringLiteral("ChatGPT accepts at most 20 minutes of audio per request.")});
        return;
    }
    if (audioPrefix.size() + 4 * ((pcm.size() + wavHeaderBytes + 2) / 3) > maxInlineBytes) {
        rejectUpload({ProviderFailureKind::Unavailable,
                      QStringLiteral("ChatGPT accepts at most 50 MiB of inline audio per request.")});
        return;
    }
    if (const auto failure = std::exchange(m_prepareFailure, std::nullopt)) {
        rejectUpload(*failure);
        return;
    }

    RefinementContext context = m_cleanup ? m_cleanup->context : RefinementContext{};
    if (context.target.secure || context.editSelection || context.target.hasSelection()) {
        context.screenshotData.clear();
        context.screenshotMediaType.clear();
    } else if (m_cleanup && m_cleanup->addScreenshotContext) {
        m_cleanup->addScreenshotContext(context);
    }
    const QString text = audioTranscriptionUserMessage(m_language, m_cleanup ? m_cleanup->vocabulary : m_vocabulary,
                                                       context);
    const QString audioUrl = audioPrefix + QString::fromLatin1(wavFromPcm16Mono(pcm, kSpeechSampleRateHz).toBase64());
    QJsonArray input{
        QJsonObject{{QStringLiteral("type"), QStringLiteral("text")}, {QStringLiteral("text"), text}},
        QJsonObject{{QStringLiteral("type"), QStringLiteral("audio")}, {QStringLiteral("url"), audioUrl}},
    };
    if (m_cleanup && context.hasScreenshot()) {
        input.append(QJsonObject{
            {QStringLiteral("type"), QStringLiteral("image")},
            {QStringLiteral("url"), QStringLiteral("data:%1;base64,%2")
                                       .arg(context.screenshotMediaType,
                                            QString::fromLatin1(context.screenshotData.toBase64()))},
        });
    }
    const QString instructions = audioTranscriptionSystemPrompt(m_cleanup ? m_cleanup->style : QString(), context,
                                                                m_cleanup.has_value())
        + QStringLiteral("\n\nReply with one final message. For audio with no speech, return exactly "
                         "%1 as the entire final message instead of returning an empty reply.").arg(silenceMarker);
    m_uploading = true;
    m_turn->start(astraModel, QStringLiteral("low"), m_tier, instructions, input);
}

} // namespace speecher
