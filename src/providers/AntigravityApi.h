#pragma once

#include "core/ProviderFailure.h"
#include "core/ProviderRatings.h"
#include "providers/StreamingRefinement.h"

#include <QJsonObject>
#include <QList>
#include <QNetworkRequest>
#include <QStringList>

#include <optional>

namespace speecher {

struct AntigravityLogin;
struct RefinementContext;

struct AntigravityProject {
    QString id{};
    std::optional<ProviderFailure> failure{};
};

// The text models an account has, by name, and Google's picks for speed; or
// why Google didn't list them.
struct GeminiCatalog {
    QList<RefinementModel> models{};
    QStringList flash{};
    std::optional<ProviderFailure> failure{};
};

// A model as a request asks for it.
struct GeminiModelRequest {
    QString id{};
    // How long it may think, or empty to leave that to the id. Left alone,
    // Helium thought for 5 to 37 seconds over one sentence.
    QString thinkingLevel{};
};

// Gemini through Antigravity's own services, as its CLI and CLI Proxy API
// call them: Cloud Code finds the account's project and models and cleans up
// text, and AI Code transcribes.
namespace AntigravityApi {

// raw as a bare project id, as CLI Proxy API reads one: empty for none or a
// placeholder a tool wrote in its place.
QString projectId(const QString &raw);

// Blocking, worker threads only.
AntigravityProject findProject(const AntigravityLogin &login);
QString accountEmail(const AntigravityLogin &login);
// Asks Google each time.
GeminiCatalog listModels(const AntigravityLogin &login);
// As listModels, asked once a run for each account.
GeminiCatalog catalog(const AntigravityLogin &login);

GeminiCatalog readCatalog(const QJsonObject &answer);
// What to ask for when model was chosen. Google names a model with its
// thinking level, which the choice may leave out for the quickest.
GeminiModelRequest modelRequest(const QString &model, const GeminiCatalog &catalog);
// The one of offered to run when model was chosen: its own id there, else the
// first. Empty when nothing is offered.
QString offeredModel(const QString &model, const QList<RefinementModel> &offered);

// Whether a cleanup sends the dictation's screenshot.
bool sendsScreenshot(const RefinementContext &context);
// Cleans up message, streamed.
StreamingRefinement::Request cleanupRequest(const AntigravityLogin &login, const GeminiModelRequest &model,
                                            const QString &instructions, const QString &message,
                                            const RefinementContext &context);
StreamingRefinement::Event cleanupEvent(const QByteArray &data);

// As cleanupRequest, of the recording in wav and in one answer, which
// cleanupEvent reads.
StreamingRefinement::Request recordingRequest(const AntigravityLogin &login, const GeminiModelRequest &model,
                                              const QString &instructions, const QString &message,
                                              const RefinementContext &context, const QByteArray &wav);
// Google takes 20 MB in a request. Seven minutes of WAV are 18 MB in Base64.
inline constexpr int longestRecordingSeconds = 7 * 60;

// Transcribes wav word for word, listening for language, unless it is empty,
// and for terms. The service picks the model.
StreamingRefinement::Request transcriptionRequest(const AntigravityLogin &login, const QByteArray &wav,
                                                  const QString &language, const QStringList &terms);
// A longer recording goes in several requests: 3.9 MB of WAV is taken and
// 4.8 MB refused.
inline constexpr int longestTranscriptionSeconds = 120;

// Google answers 401 for a sign-in it turns down. 403 and 404 are for what
// the account can't use.
ProviderFailure classified(ProviderFailure failure);

} // namespace AntigravityApi

} // namespace speecher
