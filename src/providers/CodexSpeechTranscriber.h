#pragma once

#include "providers/AudioPieces.h"
#include "providers/SpeechTranscriber.h"

#include <QNetworkAccessManager>
#include <QPointer>

class QNetworkReply;

namespace speecher {

class CodexDictationClient;

class CodexSpeechTranscriber final : public SpeechTranscriber {
    Q_OBJECT

public:
    explicit CodexSpeechTranscriber(QObject *parent = nullptr);

    bool requiresRefresh(const SpeechSettings &settings, const AccountSettings &accounts) const override;
    std::optional<PreparationJob> createPrepareJob(const SpeechSettings &settings,
                                                     const AccountSettings &accounts) override;
    std::optional<ProviderFailure> prepare(const SpeechSettings &settings, const AccountSettings &accounts) override;
    bool renewsSignIn() const override { return true; }
    bool streamsFinalText(const SpeechSettings &) const override { return true; }
    qsizetype answeredBytes() const override;
    void startAttempt(quint64 attemptId, const SpeechSettings &settings, const SpeechAttemptOptions &) override;
    void sendAudio(quint64 attemptId, const QByteArray &pcm) override;
    void finishInput(quint64 attemptId) override;
    void cancelAttempt(quint64 attemptId) override;
    void endUtterance(quint64 attemptId) override;

private:
    void startFinalRetranscribe(quint64 attemptId);

    CodexDictationClient *m_client = nullptr;
    quint64 m_attemptId = 0;
    QString m_accessToken;
    bool m_finalRetranscribe = false;
    bool m_inputFinished = false;
    QByteArray m_bufferedPcm;
    qsizetype m_streamedFinalChars = 0;
    // Where the current utterance ends, unless the input ends one first.
    AudioPieces m_pieces;
    QNetworkAccessManager m_network;
    QPointer<QNetworkReply> m_retranscribeReply;
};

} // namespace speecher
