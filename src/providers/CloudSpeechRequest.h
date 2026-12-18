#pragma once

#include "core/CloudSpeechServices.h"
#include "providers/CustomEndpoints.h"
#include "providers/UploadSpeechTranscriber.h"

namespace speecher {

class OpenAiRefiner;

// What one upload to a cloud speech service carries besides the audio.
struct CloudSpeechInput {
    // The origin requests go to (cloudServiceAddress).
    QString address;
    QString key;
    // Empty sends none.
    QString model{};
    // A SpeechSettings::language.
    QString spokenLanguage{};
    // The spellings, within the service's limits (cloudVocabularyTerms).
    QStringList terms{};
    // In a recording, the end of the text heard before this audio.
    QString context{};
};

// A request to url carrying the key as the service takes it.
QNetworkRequest cloudRequest(const CloudSpeechService &service, const QUrl &url, const QString &key);

// The request for 16 kHz mono pcm, as the service's row describes it, with
// a refusal when it would be larger than the service takes (maxRequestBytes).
SpeechUpload cloudSpeechUpload(const CloudSpeechService &service, const CloudSpeechInput &input,
                               const QByteArray &pcm16kMono);

// The text at the row's textPath, empty where the last list on the way is
// empty (no words heard), or nothing when the answer has no transcript there.
std::optional<QString> cloudSpeechTranscript(const CloudSpeechService &service, const QByteArray &body);

// Test connection: one request that proves the key without spending audio
// (checkPath), or a quarter second of silence for a service with none;
// connected only on a 2xx. Where the service lists its models, they are its
// speech models. Blocking, a few seconds at most: run it through
// runProviderProbe.
EndpointCheck checkCloudSpeechService(const CloudSpeechService &service, const QString &address, const QString &key,
                                      int timeoutMs = 5000);

// Transcription through one cloud speech service: its key, address and
// model from the settings, its request from its row. See
// UploadSpeechTranscriber.
class CloudSpeechTranscriber final : public UploadSpeechTranscriber {
    Q_OBJECT

public:
    explicit CloudSpeechTranscriber(const CloudSpeechService &service, QObject *parent = nullptr,
                                    int inactivityTimeoutMs = 60000, int deadlineMs = 300000);

    std::optional<ProviderFailure> prepare(const SpeechSettings &settings, const AccountSettings &accounts) override;

    void startAttempt(quint64 id, const SpeechSettings &settings, const SpeechAttemptOptions &options) override;
    void cancelAttempt(quint64 id) override;

protected:
    void postAudio(const QByteArray &pcm, const QString &context) override;
    bool uploading() const override;
    void readSettings(const SpeechSettings &settings) override;
    SpeechUpload upload(const QByteArray &pcm, const QString &context) const override;
    std::optional<QString> transcript(const QByteArray &body) const override;

private:
    const CloudSpeechService &m_service;
    CloudSpeechInput m_input;
    ServiceChoice m_choice;
    std::optional<SpeechCleanup> m_cleanup;
    OpenAiRefiner *m_astra = nullptr;
    bool m_responding = false;
};

} // namespace speecher
