#pragma once

#include "core/ProviderAttemptIssue.h"
#include "core/ProviderReadiness.h"
#include "dictation/TranscriptPipeline.h"

#include <QHash>
#include <QObject>
#include <QString>

#include <functional>
#include <optional>

namespace speecher {

class ProviderRegistry;
class RefinementChain;
class ScreenshotContext;
class ScreenshotContextProvider;
class TranscriptRefiner;

// A Dictation Session's refinement, from the Raw Transcript to the Refined
// one: whether it needs a service at all, the walk through the refinement
// services, the screenshot they may read and the preview of what they stream.
// It ends in exactly one of refined(), passedThrough() and editFailed(),
// unless it is cancelled first. The session keeps the states the person sees.
class DictationRefinement : public QObject {
    Q_OBJECT

public:
    DictationRefinement(ProviderRegistry *providers, QObject *parent);
    ~DictationRefinement() override;

    void setScreenshotProvider(ScreenshotContextProvider *provider);
    void setReachability(Reachability reachability);

    // A new Dictation Session, whose services wait for its Target.
    void begin();
    // The session's services, first to last; none refines nothing.
    void selectProviders(const QStringList &chain);
    const QStringList &providerIds() const;
    // The first service's, whose sign-in may renew alongside speech.
    TranscriptRefiner *refiner() const;
    // Takes a screenshot where the settings, the Target and a service in the
    // chain allow one, for cleanup too when speech cleans up as it goes.
    void captureScreenshot(const RefinementSettings &settings, const Target &target,
                           std::optional<SpeechCleanup> &cleanup);

    // Refines rawTranscript as plan says; target's selection, when it has
    // one, is what the words edit. activeStep returns the session step
    // accepting results, or zero while the session is not refining.
    void run(const QString &rawTranscript, const QString &heardLanguage, const DictationPlan &plan,
             const Target &target, bool cleanedUp, std::function<quint64()> activeStep);
    // The dictation as it goes out without a service, its replacements made.
    QString spokenText() const;

    // Nothing running reports back.
    void cancel();
    // Lets go of a service prestarted for a session that ends without it.
    void releaseRefiner();
    // Drops the session's words and screenshot.
    void forget();

signals:
    // A service's keys or sign-in load before it can start.
    void preparing();
    // The keys the walk read, in the session's settings.
    void secretsResolved(const speecher::AppSettings &settings);
    // providerId prepared and starts, unless a handler moves the session on
    // from refining.
    void starting(const QString &providerId);
    void ran(const QString &providerId);
    // What the service has streamed so far; empty as another takes over.
    void preview(const QString &text);
    // A service failed, and the next, if there is one, takes over.
    void providerFailed(const QString &providerId, speecher::ProviderAttemptIssue::Stage stage,
                        const speecher::ProviderFailure &failure);
    void refined(const QString &text);
    // The words go out as spoken: no service was needed, its answer was
    // unusable, or, with servicesFailed, none gave one.
    void passedThrough(const QString &text, bool servicesFailed);
    // A selection edit has no revision to show.
    void editFailed(const QString &message);

private:
    void startRefiner();
    void complete(const std::optional<QString> &text);
    void exhaust();
    void noteFailure(const QString &providerId, ProviderAttemptIssue::Stage stage, const ProviderFailure &failure,
                     bool canFallback);

    ProviderRegistry *m_providers;
    RefinementChain *m_chain;
    ScreenshotContext *m_screenshot;
    TranscriptPipelineResult m_pipeline;
    std::function<quint64()> m_activeStep;
    qsizetype m_rawLength = 0;
    QString m_lastFailure;
    QString m_stream;
    // The pipeline's bound values by placeholder, for the preview.
    QHash<QString, QString> m_previewReplacements;
};

} // namespace speecher
