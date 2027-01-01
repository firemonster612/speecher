#pragma once

#include <QJsonValue>
#include <QStringList>

#include "providers/StreamingRefinement.h"

namespace speecher {

QString openAiReasoningEffort(const QString &effort, const QString &model);

struct RefinementContext;
struct ServiceChoice;

// Transcribes with Astra over OpenAI's Responses API, cleaning up in the same
// request when asked.
class OpenAiRefiner : public QObject {
    Q_OBJECT

public:
    explicit OpenAiRefiner(QObject *parent = nullptr,
                           int requestTimeoutMs = 20000,
                           int absoluteDeadlineMs = 120000);

    void transcribe(const QByteArray &pcm,
                    const QString &language,
                    const QStringList &vocabulary,
                    const QString &apiKey,
                    const QString &endpointBase,
                    const ServiceChoice &choice,
                    const QString &refinementStyle,
                    const RefinementContext &context,
                    bool cleanUp);
    void cancel();

signals:
    void completed(const QString &text);
    void failed(const speecher::ProviderFailure &failure);

private:
    StreamingRefinement m_stream;
};

} // namespace speecher
