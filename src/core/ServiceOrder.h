#pragma once

// The Service Order: the services Speecher tries for one job, speech or
// refinement, first to last, and what each runs with. The first is the main
// service; the rest stand in when it is unavailable. ProviderChain.h turns an
// order into the chain a Dictation Session walks.

#include <QHash>
#include <QString>
#include <QStringList>

namespace speecher {

// What one service runs with in an order, or what a Writing Profile or a run
// asks of the service it puts first. An empty field leaves it to the
// service, or, in a profile's or a run's choice, to the order's entry for
// that service (mergedServiceChoice).
struct ServiceChoice {
    // A provider key ("claude", "openai", "local", "endpoint").
    QString service{};
    // The model it runs: a Local Model id, a Local Runner's or a server's
    // model name, a Gemini, OpenAI or Anthropic model. Claude Voice and ChatGPT
    // dictation have none to choose, and Gemini speech without one runs
    // Antigravity's own transcription.
    QString model{};
    // Speech, for every entry but the first, which listens for the Spoken
    // Language: the language this one listens for. Empty takes the rule
    // chainSpeechSettings() applies.
    QString language{};
    // Thinking for refinement on ChatGPT ("none" to "xhigh"), Claude ("low" to "max"),
    // Local Runners and OpenAI-compatible Servers ("none" to "high").
    QString effort{};
    // Astra speech ("standard" or "fast"), refinement on ChatGPT ("standard", "fast" or "ultrafast", see
    // effectiveOpenAiSpeed) and Claude ("standard" or "fast", which Claude Code ignores).
    QString speed{};

    bool operator==(const ServiceChoice &other) const = default;
};

struct ServiceOrder {
    // Provider keys, the main service first. Every service of the job may
    // be in it.
    QStringList order;
    // By provider key. A service keeps its choice while it is out of the
    // order, for when it comes back.
    QHash<QString, ServiceChoice> choices{};

    // The first service, or empty for an empty order.
    QString main() const { return order.value(0); }
    // The service's stored choice, or one naming only the service.
    ServiceChoice choice(const QString &service) const;
    // The service's stored choice, added when it has none.
    ServiceChoice &choice(const QString &service);
    // This order with service first and the others after it in their order:
    // how one service runs it once the walk reaches it.
    ServiceOrder withMain(const QString &service) const;

    bool operator==(const ServiceOrder &other) const = default;
};

// over's fields where it has them, base's otherwise: a profile's or a run's
// choice over the order's entry for the same service.
ServiceChoice mergedServiceChoice(const ServiceChoice &base, const ServiceChoice &over);

inline const QString kGeminiModel = QStringLiteral("gemini-helium");
// The Gemini model that cleans up.
QString geminiModel(const ServiceOrder &refinement);

ServiceOrder defaultSpeechServices();
ServiceOrder defaultRefinementServices();

} // namespace speecher
