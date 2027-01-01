#include "providers/GeminiProvider.h"

#include "core/VocabularyLimit.h"
#include "core/settings/SpokenLanguages.h"
#include "providers/PcmWav.h"
#include "providers/ProviderProbe.h"
#include "providers/SpeechAudio.h"
#include "providers/TranscriptRefinementPrompt.h"

#include <QDebug>
#include <QJsonDocument>
#include <QJsonObject>

#include <algorithm>
#include <memory>
#include <utility>

namespace speecher {
namespace {

const ProviderFailure noSession{ProviderFailureKind::Unavailable, QStringLiteral("Could not start Antigravity CLI.")};

// Signs in and, unless model is empty, finds it in the account, all into access.
// Without a Google login, finds what the CLI runs for it instead. Starts either
// in cli where that can run it.
PreparationJob accessJob(const AccountSettings &accounts, const QString &model, bool audio, GeminiAccess *access, AgyRefiner *cli)
{
    auto found = std::make_shared<GeminiAccess>();
    return {
        .run = [accounts, model, audio, found]() -> std::optional<ProviderFailure> {
            const AntigravityAuthResult result = AntigravityAuth::load(accounts);
            if (!result.failure) {
                found->login = result.login;
                if (!model.isEmpty()) found->model = AntigravityApi::modelRequest(model, AntigravityApi::catalog(result.login));
                return std::nullopt;
            }
            if (accounts.geminiSignIn != SignInMethod::Cli || !AntigravityAuth::read(accounts).failure) return result.failure;
            QList<RefinementModel> offered = AgyRefiner::knownModels();
            if (offered.isEmpty()) return result.failure;
            if (audio) offered.removeIf([](const RefinementModel &known) { return !known.audio; });
            found->cliModel = AntigravityApi::offeredModel(model, offered);
            if (!found->cliModel.isEmpty()) return std::nullopt;
            return ProviderFailure{ProviderFailureKind::Unavailable, QStringLiteral("Antigravity CLI doesn't take recordings.")};
        },
        .apply = [accounts, access, cli, found](const std::optional<ProviderFailure> &) {
            *access = *found;
            const QString id = found->cliModel.isEmpty() ? found->model.id : found->cliModel;
            if (id.isEmpty() || !cli->usesAntigravityCli(accounts, id)) {
                cli->cancel();
                return;
            }
            access->cliModel = id;
            cli->warm(id);
        },
    };
}

} // namespace

GeminiSpeechTranscriber::GeminiSpeechTranscriber(QObject *parent)
    : UploadSpeechTranscriber(QStringLiteral("Gemini"), parent, 60000, 60000)
{
    connect(&m_cli, &AgyRefiner::completed, this, [this](const QString &text) {
        m_waiting = false;
        acceptTranscript(text.trimmed() == kSilenceMarker ? QString() : text);
    });
    connect(&m_cli, &AgyRefiner::failed, this, [this](const ProviderFailure &failure) {
        m_waiting = false;
        rejectUpload(failure);
    });
}

bool GeminiSpeechTranscriber::usesAntigravityCli() const
{
    return !cliModel().isEmpty() && m_cli.usesAntigravityCli(m_accounts, cliModel());
}

std::optional<PreparationJob> GeminiSpeechTranscriber::createPrepareJob(const SpeechSettings &settings,
                                                                        const AccountSettings &accounts)
{
    m_accounts = accounts;
    m_model = settings.services.choice(providerKey(ProviderId::Gemini)).model;
    // The sign-in is read anew should the CLI fail.
    m_access = {};
    if (usesAntigravityCli()) {
        m_cli.warm(m_model);
        // Starting it can fail at once.
        if (usesAntigravityCli()) return std::nullopt;
    }
    return accessJob(accounts, m_model, true, &m_access, &m_cli);
}

std::optional<ProviderFailure> GeminiSpeechTranscriber::prepare(const SpeechSettings &settings, const AccountSettings &accounts)
{
    const std::optional<PreparationJob> job = createPrepareJob(settings, accounts);
    if (!job) return std::nullopt;
    const std::optional<ProviderFailure> failure = job->run();
    job->apply(failure);
    return failure;
}

void GeminiSpeechTranscriber::startAttempt(quint64 id, const SpeechSettings &settings, const SpeechAttemptOptions &options)
{
    m_cleanup = options.cleanup;
    UploadSpeechTranscriber::startAttempt(id, settings, options);
}

void GeminiSpeechTranscriber::cancelAttempt(quint64 id)
{
    if (id == attemptId()) {
        ++m_request;
        // A session still without a recording waits for the next attempt.
        if (std::exchange(m_waiting, false)) m_cli.cancel();
    }
    UploadSpeechTranscriber::cancelAttempt(id);
}

bool GeminiSpeechTranscriber::uploading() const
{
    return m_waiting || UploadSpeechTranscriber::uploading();
}

void GeminiSpeechTranscriber::readSettings(const SpeechSettings &settings)
{
    m_language = requestedSpokenLanguage(settings.language);
    m_vocabulary = VocabularyLimit::limited(settings.vocabulary);
}

void GeminiSpeechTranscriber::postAudio(const QByteArray &pcm, const QString &context)
{
    // The service makes up a sentence for the zeros a muted microphone sends.
    // For a quiet room it answers that it heard nothing.
    if (std::ranges::all_of(pcm, [](char byte) { return byte == 0; })) {
        acceptTranscript({});
        return;
    }
    if (usesAntigravityCli()) postToCli(pcm, context);
    else postWithToken(pcm, context);
}

void GeminiSpeechTranscriber::postToCli(const QByteArray &pcm, const QString &context)
{
    m_waiting = true;
    const Prompt asked = prompt();
    qInfo().noquote() << "antigravity cli speech request model=" + cliModel();
    m_cli.refine(cliModel(), asked.instructions, asked.message, asked.context,
                 [=, this] { postWithToken(pcm, context); }, wavFromPcm16Mono(pcm, kSpeechSampleRateHz));
}

void GeminiSpeechTranscriber::postWithToken(const QByteArray &pcm, const QString &context)
{
    m_waiting = m_access.login.accessToken.isEmpty();
    if (!m_waiting) {
        qInfo().noquote() << "gemini speech request model=" + (m_model.isEmpty() ? QStringLiteral("transcription") : m_access.model.id);
        UploadSpeechTranscriber::postAudio(pcm, context);
        return;
    }
    // Preparation left the sign-in alone, as the CLI was to answer.
    const PreparationJob job = accessJob(m_accounts, m_model, true, &m_access, &m_cli);
    runProviderProbe<std::optional<ProviderFailure>>(
        this, this, job.run, [=, this, request = m_request](const std::optional<ProviderFailure> &failure) {
            if (request != m_request) return;
            job.apply(failure);
            if (!failure && usesAntigravityCli()) {
                postToCli(pcm, context);
            } else if (!m_access.login.accessToken.isEmpty()) {
                postWithToken(pcm, context);
            } else {
                m_waiting = false;
                rejectUpload(failure.value_or(noSession));
            }
        });
}

GeminiSpeechTranscriber::Prompt GeminiSpeechTranscriber::prompt() const
{
    RefinementContext context = m_cleanup ? m_cleanup->context : RefinementContext{};
    if (m_cleanup && m_cleanup->addScreenshotContext && !context.target.secure && !context.editSelection
        && !context.target.hasSelection()) {
        m_cleanup->addScreenshotContext(context);
    }
    return {audioTranscriptionSystemPrompt(m_cleanup ? m_cleanup->style : QString(), context, m_cleanup.has_value())
                + QStringLiteral("\n\nFor audio with no speech, return exactly %1 instead of an empty reply.").arg(kSilenceMarker),
            audioTranscriptionUserMessage(m_language, m_cleanup ? m_cleanup->vocabulary : m_vocabulary, context),
            context};
}

SpeechUpload GeminiSpeechTranscriber::upload(const QByteArray &pcm, const QString &) const
{
    const QByteArray wav = wavFromPcm16Mono(pcm, kSpeechSampleRateHz);
    if (m_model.isEmpty()) {
        const auto request = AntigravityApi::transcriptionRequest(m_access.login, wav, m_language, m_vocabulary);
        return {request.headers, nullptr, request.body};
    }
    const Prompt asked = prompt();
    const auto request = AntigravityApi::recordingRequest(m_access.login, m_access.model, asked.instructions,
                                                          asked.message, asked.context, wav);
    return {request.headers, nullptr, request.body};
}

std::optional<QString> GeminiSpeechTranscriber::transcript(const QByteArray &body) const
{
    if (!m_model.isEmpty()) {
        const StreamingRefinement::Event answer = AntigravityApi::cleanupEvent(body);
        if (answer.kind != StreamingRefinement::Event::Complete) return std::nullopt;
        return answer.text.trimmed() == kSilenceMarker ? QString() : answer.text;
    }
    // An answer leaves the text out when it heard no words.
    const QJsonDocument answer = QJsonDocument::fromJson(body);
    return answer.isObject() ? std::optional(answer.object().value(QStringLiteral("text")).toString()) : std::nullopt;
}

qsizetype GeminiSpeechTranscriber::longestUploadBytes() const
{
    return qsizetype(m_model.isEmpty() ? AntigravityApi::longestTranscriptionSeconds : AntigravityApi::longestRecordingSeconds)
        * kSpeechBytesPerSecond;
}

ProviderFailure GeminiSpeechTranscriber::classified(ProviderFailure failure) const
{
    return AntigravityApi::classified(std::move(failure));
}

GeminiTranscriptRefiner::GeminiTranscriptRefiner(QObject *parent)
    : TranscriptRefiner(parent)
    , m_stream(QStringLiteral("Gemini"),
               [](const QByteArray &, const QByteArray &data) { return AntigravityApi::cleanupEvent(data); },
               serverErrorMessage, 30000, 120000, this)
{
    connect(&m_stream, &StreamingRefinement::delta, this, &TranscriptRefiner::delta);
    connect(&m_stream, &StreamingRefinement::completed, this, &TranscriptRefiner::completed);
    connect(&m_stream, &StreamingRefinement::failed, this, [this](const ProviderFailure &failure) {
        emit failed(AntigravityApi::classified(failure));
    });
    connect(&m_cli, &AgyRefiner::delta, this, &TranscriptRefiner::delta);
    connect(&m_cli, &AgyRefiner::completed, this, &TranscriptRefiner::completed);
    connect(&m_cli, &AgyRefiner::failed, this, &TranscriptRefiner::failed);
}

QString GeminiTranscriptRefiner::cliModel(const RefinementSettings &settings) const
{
    return m_access.cliModel.isEmpty() ? geminiModel(settings.services) : m_access.cliModel;
}

std::optional<PreparationJob> GeminiTranscriptRefiner::createRefreshJob(const RefinementSettings &settings,
                                                                         const AccountSettings &accounts)
{
    const QString model = geminiModel(settings.services);
    m_access = {};
    if (m_cli.usesAntigravityCli(accounts, model)) {
        m_cli.warm(model);
        // Starting it can fail at once.
        if (m_cli.usesAntigravityCli(accounts, model)) return std::nullopt;
    }
    return accessJob(accounts, model, false, &m_access, &m_cli);
}

std::optional<ProviderFailure> GeminiTranscriptRefiner::prepare(const RefinementSettings &settings,
                                                               const AccountSettings &accounts)
{
    if (m_cli.usesAntigravityCli(accounts, cliModel(settings)) || !m_access.login.accessToken.isEmpty()) {
        return std::nullopt;
    }
    if (!m_access.cliModel.isEmpty()) return noSession;
    return ProviderFailure{ProviderFailureKind::Authentication, QStringLiteral("Not signed in to Gemini.")};
}

void GeminiTranscriptRefiner::refine(const QString &rawTranscript, const QStringList &vocabulary,
                                     const RefinementContext &context, const RefinementSettings &settings,
                                     const AccountSettings &accounts)
{
    if (!context.learningFrames.isEmpty()) {
        emit failed({ProviderFailureKind::Unavailable, QStringLiteral("Gemini doesn't support screen learning.")});
        return;
    }
    const quint64 request = ++m_request;
    const QString instructions = refinementSystemPrompt(settings.style, context);
    const QString message = transcriptRefinementUserMessage(rawTranscript, vocabulary, context);
    const QString model = cliModel(settings);
    if (m_cli.usesAntigravityCli(accounts, model)) {
        qInfo().noquote() << "antigravity cli refinement request model=" + model;
        m_cli.refine(model, instructions, message, context, [=, this] {
            const PreparationJob job = accessJob(accounts, geminiModel(settings.services), false, &m_access, &m_cli);
            runProviderProbe<std::optional<ProviderFailure>>(
                this, this, job.run, [=, this](const std::optional<ProviderFailure> &failure) {
                    if (request != m_request) return;
                    job.apply(failure);
                    if (failure) emit failed(*failure);
                    else refine(rawTranscript, vocabulary, context, settings, accounts);
                });
        });
        return;
    }
    if (const auto failure = prepare(settings, accounts)) {
        emit failed(*failure);
        return;
    }
    qInfo().noquote() << "gemini refinement request model=" + m_access.model.id
                      << "thinking=" + m_access.model.thinkingLevel;
    const auto asked = AntigravityApi::cleanupRequest(m_access.login, m_access.model, instructions, message, context);
    m_stream.start([asked](bool) { return asked; }, {});
}

void GeminiTranscriptRefiner::cancel()
{
    ++m_request;
    m_cli.cancel();
    m_stream.cancel();
}

} // namespace speecher
