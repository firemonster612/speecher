#pragma once

#include "providers/AgyRefiner.h"
#include "providers/AntigravityApi.h"
#include "providers/AntigravityAuth.h"
#include "providers/StreamingRefinement.h"
#include "providers/TranscriptRefiner.h"
#include "providers/UploadSpeechTranscriber.h"

namespace speecher {

// A Google account and model, or a model available only through the CLI.
struct GeminiAccess {
    AntigravityLogin login;
    GeminiModelRequest model;
    QString cliModel;
};

// Gemini speech: Antigravity's own transcription or, where a model is chosen,
// that model hearing the recording, which can clean up in the same request.
// The model runs through a warm Antigravity CLI session where that can run it,
// else with the sign-in's token.
class GeminiSpeechTranscriber final : public UploadSpeechTranscriber {
    Q_OBJECT

public:
    explicit GeminiSpeechTranscriber(QObject *parent = nullptr);
    std::optional<PreparationJob> createPrepareJob(const SpeechSettings &settings, const AccountSettings &accounts) override;
    std::optional<ProviderFailure> prepare(const SpeechSettings &settings, const AccountSettings &accounts) override;
    bool renewsSignIn() const override { return true; }
    void startAttempt(quint64 id, const SpeechSettings &settings, const SpeechAttemptOptions &options) override;
    void cancelAttempt(quint64 id) override;

private:
    // What a chosen model is asked about a recording.
    struct Prompt {
        QString instructions;
        QString message;
        RefinementContext context;
    };

    void readSettings(const SpeechSettings &settings) override;
    SpeechUpload upload(const QByteArray &pcm, const QString &context) const override;
    std::optional<QString> transcript(const QByteArray &body) const override;
    void postAudio(const QByteArray &pcm, const QString &context) override;
    bool uploading() const override;
    qsizetype longestUploadBytes() const override;
    ProviderFailure classified(ProviderFailure failure) const override;

    // The model for a CLI session.
    QString cliModel() const { return m_access.cliModel.isEmpty() ? m_model : m_access.cliModel; }
    bool usesAntigravityCli() const;
    Prompt prompt() const;
    void postToCli(const QByteArray &pcm, const QString &context);
    void postWithToken(const QByteArray &pcm, const QString &context);

    AgyRefiner m_cli{true};
    // The CLI or the sign-in is at work on an upload.
    bool m_waiting = false;
    // Counts requests, so a sign-in for one since canceled sends nothing.
    quint64 m_request = 0;
    AccountSettings m_accounts;
    // Empty for Antigravity's own transcription.
    QString m_model;
    GeminiAccess m_access;
    QString m_language;
    QStringList m_vocabulary;
    std::optional<SpeechCleanup> m_cleanup;
};

// Gemini cleanup: through a warm Antigravity CLI session where that can run it,
// else with the sign-in's token.
class GeminiTranscriptRefiner final : public TranscriptRefiner {
    Q_OBJECT

public:
    explicit GeminiTranscriptRefiner(QObject *parent = nullptr);
    std::optional<PreparationJob> createRefreshJob(const RefinementSettings &settings, const AccountSettings &accounts) override;
    std::optional<ProviderFailure> prepare(const RefinementSettings &settings, const AccountSettings &accounts) override;
    void refine(const QString &rawTranscript, const QStringList &vocabulary, const RefinementContext &context,
                const RefinementSettings &settings, const AccountSettings &accounts) override;
    void cancel() override;

private:
    // The model for a CLI session.
    QString cliModel(const RefinementSettings &settings) const;

    AgyRefiner m_cli;
    // Counts requests, so a retry for one since canceled does nothing.
    quint64 m_request = 0;

    StreamingRefinement m_stream;
    GeminiAccess m_access;
};

} // namespace speecher
