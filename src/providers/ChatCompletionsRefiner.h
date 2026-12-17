#pragma once

#include "providers/StreamingRefinement.h"

#include <QSet>
#include <QStringList>

namespace speecher {

struct RefinementContext;

// Refinement through an OpenAI-compatible POST {base}/chat/completions, the
// API every self-hosted runner shares. Retries before any text is delivered
// when the server rejects a reasoning field.
class ChatCompletionsRefiner final : public QObject {
    Q_OBJECT

public:
    // Who the requests are shaped for.
    enum class Audience {
        // A server whose model can follow the full prompt.
        Server,
        // The small models a Local Runner serves: the compact prompt, sampled
        // at temperature 0 so a 1B model does not wander off the transcript.
        SmallLocalModel,
    };

    // label names the provider in failure messages.
    ChatCompletionsRefiner(const QString &label,
                           Audience audience,
                           QObject *parent = nullptr,
                           int requestTimeoutMs = 60000,
                           int absoluteDeadlineMs = 120000);

    void refine(const QString &rawTranscript,
                const QStringList &vocabulary,
                const QString &apiKey,
                const QString &endpointBase,
                const QString &model,
                const QString &effort,
                const QString &refinementStyle,
                const RefinementContext &context);
    void cancel();

signals:
    void delta(const QString &text);
    void completed(const QString &text);
    void failed(const speecher::ProviderFailure &failure);

private:
    void post();

    Audience m_audience;
    StreamingRefinement m_stream;
    std::function<StreamingRefinement::Request(bool withEffort, bool withTemplate)> m_buildRequest;
    QString m_serverModel;
    QString m_serverModelEffort;
    bool m_sentEffort = false;
    bool m_sentTemplate = false;
    bool m_streamedOutput = false;
    QSet<QString> m_rejectsEffort;
    QSet<QString> m_rejectsTemplate;
};

} // namespace speecher
