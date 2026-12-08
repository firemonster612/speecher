#pragma once

#include "core/CloudSpeechServices.h"
#include "core/EndpointSettings.h"
#include "core/ProviderReadiness.h"

#include <QByteArray>
#include <QStringList>

namespace speecher {

// The answer to "Test connection".
struct EndpointCheck {
    bool ok = false;
    // One line a person can act on.
    QString message;
    // The server's models, for the model picker; empty when it lists none.
    QStringList models;
    // A cloud service's failed check: why, and the HTTP status it answered
    // with, 0 for none.
    CloudCheckFailure failure = CloudCheckFailure::None;
    int httpStatus = 0;
};

// Blocking, a few seconds at most; run them through runProviderProbe.
// The speech server's check reads its model listing beside the
// transcriptions path for an OpenAI-style path, else its origin; the
// refinement server's reads its listing. Either fails on no answer, a
// refused key or a 5xx. Any other answer is ok: connected with the models a
// 2xx lists, else ok with no models, a server to type a model for.
EndpointCheck checkSpeechEndpoint(const ServerSettings &server, int timeoutMs = 5000);
// One request that proves the key without spending audio (checkPath), or a
// quarter second of silence for a service with none; connected only on a
// 2xx. Where the service lists its models, they are its speech models.
EndpointCheck checkCloudSpeechService(const CloudSpeechService &service, const QString &address, const QString &key,
                                      int timeoutMs = 5000);
EndpointCheck checkRefinementEndpoint(const RefinementEndpoint &endpoint, int timeoutMs = 5000);

// Model ids from an OpenAI-style {"data":[{"id":..}]} or Ollama-style
// {"models":[{"name":..}]} listing.
QStringList modelIdsFromListing(const QByteArray &body);

} // namespace speecher
