#pragma once

#include <QJsonValue>
#include <QStringList>
#include <QUrl>

#include "providers/StreamingRefinement.h"

namespace speecher {

// api.openai.com bills the priority tier at a higher per-token rate.
bool isPublicOpenAiApi(const QUrl &endpoint);
QString openAiReasoningEffort(const QString &effort, const QString &model);

struct OpenAiAuth;
struct RefinementContext;
struct ServiceChoice;

class OpenAiRefiner : public QObject {
    Q_OBJECT

public:
    explicit OpenAiRefiner(QObject *parent = nullptr,
                           int requestTimeoutMs = 20000,
                           int absoluteDeadlineMs = 120000);

    void refine(const QString &rawTranscript,
                const QStringList &vocabulary,
                const QString &bearerToken,
                const QString &organization,
                const QString &project,
                const QString &endpointBase,
                const QString &accountId,
                const QString &model,
                const QString &effort,
                // "standard", "fast" or "ultrafast", as ServiceChoice::speed.
                const QString &speed,
                const QString &refinementStyle,
                const RefinementContext &context);
    void transcribe(const QByteArray &pcm,
                    const QString &language,
                    const QStringList &vocabulary,
                    const OpenAiAuth &auth,
                    const ServiceChoice &choice,
                    const QString &refinementStyle,
                    const RefinementContext &context,
                    bool cleanUp);
    void cancel();

signals:
    void delta(const QString &text);
    void completed(const QString &text);
    void failed(const speecher::ProviderFailure &failure);

private:
    void startResponses(const OpenAiAuth &auth,
                        const QString &model,
                        const QString &effort,
                        const QString &instructions,
                        const QJsonValue &content,
                        const QString &serviceTier,
                        StreamingRefinement::Input input = StreamingRefinement::Input::Text);

    StreamingRefinement m_stream;
};

} // namespace speecher
