#pragma once

#include "providers/UploadSpeechTranscriber.h"

#include <QPromise>

namespace speecher {

class ChatGptRoute;

class AstraPlanTranscriber final : public UploadSpeechTranscriber {
    Q_OBJECT

public:
    explicit AstraPlanTranscriber(QObject *parent = nullptr);

    std::optional<PreparationJob> createPrepareJob(const SpeechSettings &, const AccountSettings &) override;
    std::optional<ProviderFailure> prepare(const SpeechSettings &settings, const AccountSettings &accounts) override;
    void startAttempt(quint64 id, const SpeechSettings &settings, const SpeechAttemptOptions &options) override;
    void cancelAttempt(quint64 id) override;

protected:
    void readSettings(const SpeechSettings &settings) override;
    SpeechUpload upload(const QByteArray &, const QString &) const override { return {}; }
    std::optional<QString> transcript(const QByteArray &) const override { return std::nullopt; }
    void postAudio(const QByteArray &pcm, const QString &context) override;
    bool uploading() const override;

private:
    void finishPreparation(std::optional<ProviderFailure> failure);

    ChatGptRoute *m_turn;
    // The settings the last preparation was for, whose ChatGPT sign-in runs the attempt.
    AccountSettings m_accounts;
    bool m_attemptActive = false;
    bool m_uploading = false;
    QString m_tier;
    QString m_language;
    QStringList m_vocabulary;
    std::optional<SpeechCleanup> m_cleanup;
    std::optional<QPromise<std::optional<ProviderFailure>>> m_preparation;
    std::optional<ProviderFailure> m_prepareFailure;
};

} // namespace speecher
