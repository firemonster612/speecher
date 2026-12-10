#pragma once

#include "providers/UploadSpeechTranscriber.h"

namespace speecher {

// The multipart upload for one attempt's audio. The caller owns the parts.
struct SpeechEndpointUpload {
    QNetworkRequest request;
    QHttpMultiPart *parts = nullptr;
};

// model goes in the OpenAI `model` field and prompt in `prompt`, each left
// out when empty, and spokenLanguage, a SpeechSettings::language, in
// `language`, left out for Automatic.
SpeechEndpointUpload speechEndpointUpload(const ServerSettings &server,
                                          const QString &model,
                                          const QByteArray &pcm16kMono,
                                          const QString &prompt,
                                          const QString &spokenLanguage);

// Transcription through the speech server among Your servers: an
// OpenAI-style POST {base}{path} (speechEndpointUpload). Each upload's
// prompt is the key terms, then in a recording the end of the text before
// it, which Whisper reads last. See UploadSpeechTranscriber.
class EndpointSpeechTranscriber final : public UploadSpeechTranscriber {
    Q_OBJECT

public:
    explicit EndpointSpeechTranscriber(QObject *parent = nullptr,
                                       int inactivityTimeoutMs = 60000,
                                       int deadlineMs = 300000);

    std::optional<ProviderFailure> prepare(const SpeechSettings &settings, const AccountSettings &accounts) override;

protected:
    void readSettings(const SpeechSettings &settings) override;
    SpeechUpload upload(const QByteArray &pcm, const QString &context) const override;
    std::optional<QString> transcript(const QByteArray &body) const override;

private:
    ServerSettings m_server;
    QString m_model;
    // The key terms, as each upload's prompt starts.
    QString m_vocabularyPrompt;
    QString m_spokenLanguage;
};

} // namespace speecher
