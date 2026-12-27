#pragma once

#include "providers/TranscriptRefiner.h"
#include "providers/UploadSpeechTranscriber.h"

namespace speecher {

class GeminiTurn;

class GeminiSpeechTranscriber final : public UploadSpeechTranscriber {
public:
    explicit GeminiSpeechTranscriber(QObject *parent);
    std::optional<PreparationJob> createPrepareJob(const SpeechSettings &settings, const AccountSettings &accounts) override;
    std::optional<ProviderFailure> prepare(const SpeechSettings &settings, const AccountSettings &accounts) override;
    void startAttempt(quint64 id, const SpeechSettings &settings, const SpeechAttemptOptions &options) override;
    void cancelAttempt(quint64 id) override;

private:
    void readSettings(const SpeechSettings &settings) override;
    SpeechUpload upload(const QByteArray &, const QString &) const override { return {}; }
    std::optional<QString> transcript(const QByteArray &) const override { return std::nullopt; }
    void postAudio(const QByteArray &pcm, const QString &) override;
    bool uploading() const override;

    GeminiTurn *m_turn;
    AccountSettings m_accounts;
    QString m_model;
    QString m_language;
    QStringList m_vocabulary;
    std::optional<SpeechCleanup> m_cleanup;
};

class GeminiTranscriptRefiner final : public TranscriptRefiner {
public:
    explicit GeminiTranscriptRefiner(QObject *parent);
    std::optional<PreparationJob> createRefreshJob(const RefinementSettings &settings, const AccountSettings &accounts) override;
    std::optional<ProviderFailure> prepare(const RefinementSettings &, const AccountSettings &accounts) override;
    void refine(const QString &rawTranscript, const QStringList &vocabulary, const RefinementContext &context,
                const RefinementSettings &settings, const AccountSettings &accounts) override;
    void cancel() override;

private:
    GeminiTurn *m_turn;
};

} // namespace speecher
