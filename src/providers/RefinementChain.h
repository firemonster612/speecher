#pragma once

#include "core/ProviderAttemptIssue.h"
#include "core/ProviderReadiness.h"
#include "providers/TranscriptRefiner.h"

#include <QPointer>
#include <QStringList>

#include <functional>
#include <optional>

namespace speecher {

class PreparationRunner;
class ProviderRegistry;
struct TranscriptPipelineResult;

// A session's refiners, primary first, and the one it is on. It walks forward
// only: preparing finds the first refiner from the current one on that
// prepares, passing over one that needs the internet while the system says it
// is offline, is unknown, or fails to prepare. Its keys come from the keyring,
// and an expired sign-in renews, off this thread; the refiner's prepare() on
// this one never renews.
class RefinementChain : public QObject {
    Q_OBJECT

public:
    // Dictation renews the registry's primary alongside speech. Files and
    // History each need their own refiner for every attempt.
    enum class Refiners { Shared, Fresh };
    RefinementChain(ProviderRegistry &providers, Refiners refiners, QObject *parent);

    // Preparation only, for a caller that runs its own refiner.
    using Acquire = std::function<TranscriptRefiner *(const QString &providerId)>;

    explicit RefinementChain(Acquire acquire, QObject *parent = nullptr);

    // Starts over at the first of chain (serviceChain); an empty chain
    // refines nothing. Cancels a preparation still running.
    void begin(const QStringList &chain);
    TranscriptRefiner *refiner() const;
    const QStringList &providerIds() const;
    // The refiner the session is on.
    QString currentId() const;
    // refinement as the current refiner runs it: first in its order, with
    // the keys the walk has read.
    RefinementSettings currentSettings() const;

    // What the system says about the internet. Only refiners that need it are
    // passed over while offline.
    void setReachability(Reachability reachability);

    // Prepares the current refiner, or the first after it that prepares, to
    // refine with refinement under settings: ends in ready() or exhausted(),
    // at once or later.
    void prepare(const AppSettings &settings, const RefinementSettings &refinement, const RefinementContext &context);
    // Runs through completion or exhaustion. The session keeps pipeline alive
    // and may update its screenshot in ready() before each attempt. When
    // supplied, activeStep returns the session step accepting results, or
    // zero while the session is no longer refining.
    void run(const AppSettings &settings, const TranscriptPipelineResult &pipeline,
             std::function<quint64()> activeStep = {});
    // File teardown stops preparation before closing the input and releases
    // the refiner afterwards. cancel() does both together.
    void cancelPreparation();
    void releaseRefiner();
    // Nothing running reports back.
    void cancel();

signals:
    // A terminal failure ends the walk without trying another service.
    void attemptFailed(const QString &providerId, speecher::ProviderAttemptIssue::Stage stage,
                       const speecher::ProviderFailure &failure, bool canFallback);
    void delta(const QString &text);
    // An unusable response has no restored text and never triggers fallback.
    void completed(const std::optional<QString> &text);
    // The walk waits for keys or a sign-in off this thread.
    void preparing();
    // The keys the walk read, in the settings it was given. The session
    // keeps them; the walk goes on with them.
    void secretsResolved(const speecher::AppSettings &settings);
    // currentId() prepared and may refine.
    void ready();
    // No refiner is left to refine.
    void exhausted();

private:
    using Stage = ProviderAttemptIssue::Stage;
    bool acquire(const QString &providerId);
    void walk();
    void prepareCurrent();
    void attemptFailure(const ProviderFailure &failure, Stage stage = Stage::Prepare);
    void finishPreparation(const std::optional<ProviderFailure> &failure);
    void useResolvedSecrets(const std::optional<ProviderFailure> &failure, const AppSettings &settings);

    Acquire m_acquire;
    std::optional<Refiners> m_refiners;
    const TranscriptPipelineResult *m_pipeline = nullptr;
    std::function<quint64()> m_activeStep;
    quint64 m_revision = 0;
    PreparationRunner *m_runner;
    QStringList m_providerIds;
    int m_index = 0;
    Reachability m_reachability = Reachability::Unknown;
    // What the walk under way prepares with.
    AppSettings m_settings;
    RefinementSettings m_refinement;
    RefinementContext m_context;
    QPointer<TranscriptRefiner> m_refiner;
    // Moves on as a walk is cancelled or another starts. A handler of any
    // signal may do either, so the walk checks it after each one it emits and
    // goes no further once it moved.
    quint64 m_walkGeneration = 0;
};

} // namespace speecher
