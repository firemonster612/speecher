#include "dictation/DictationSession.h"

#include "core/ProviderTable.h"
#include "core/SettingsStore.h"
#include "core/TranscriptState.h"
#include "core/WordPreview.h"
#include "core/history/HistoryAudioWriter.h"
#include "core/history/HistoryPolicy.h"
#include "core/ProviderReadiness.h"
#include "core/settings/SpokenLanguages.h"
#include "providers/ProviderRegistry.h"
#include "providers/RefinementChain.h"

#include <QDebug>
#include <QTimer>

#include <algorithm>
#include <utility>

namespace speecher {
namespace {
// A failure while finishing says what went wrong; a service that never took
// the audio in time took too long to start; any other dropped the stream.
QString partMissingWarning(const SpeechFailure &failure)
{
    const QString missing = QStringLiteral("Part of the dictation may be missing. ");
    if (failure.phase == SpeechPhase::Finalize) {
        return missing + failure.message;
    }
    if (failure.phase == SpeechPhase::Connect && failure.kind == ProviderFailureKind::Timeout) {
        return missing + QStringLiteral("A speech service took too long to start.");
    }
    return missing + QStringLiteral("The connection dropped.");
}
}

DictationSession::DictationSession(SettingsStore *settings,
                                   AudioInput *audio,
                                   MediaController *mediaController,
                                   TextDeliveryAdapter *delivery,
                                   ProviderRegistry *providers,
                                   QObject *parent)
    : DictationSession(settings, audio, mediaController, nullptr, delivery, providers, parent)
{
}

DictationSession::DictationSession(SettingsStore *settings,
                                   AudioInput *audio,
                                   MediaController *mediaController,
                                   TargetProvider *targetProvider,
                                   TextDeliveryAdapter *delivery,
                                   ProviderRegistry *providers,
                                   QObject *parent)
    : QObject(parent)
    , m_settings(settings)
    , m_audio(audio)
    , m_mediaController(mediaController)
    , m_targetProvider(targetProvider)
    , m_delivery(delivery)
    , m_providers(providers)
    , m_transcript(new TranscriptState(this))
    , m_speech(new DictationSpeech(providers, m_transcript, this))
    , m_refinementChain(new RefinementChain(
          [this](const QString &providerId) {
              return selectTranscriptRefiner(providerId) ? m_refiner.data() : nullptr;
          },
          this))
    , m_completionTimer(new QTimer(this))
{
    Q_ASSERT_X(m_settings, "DictationSession", "a session reads and records through the settings store");
    m_ui = m_settings->dictationSnapshot().ui;
    connect(m_settings, &SettingsStore::snapshotApplied, this, [this] {
        m_ui = m_settings->dictationSnapshot().ui;
    });
    m_completionTimer->setSingleShot(true);
    m_completionTimer->setTimerType(Qt::PreciseTimer);
    connect(m_completionTimer, &QTimer::timeout, this, [this] {
        if (m_state != DictationState::Delivering) {
            return;
        }
        emit popupHideRequested();
        setState(DictationState::Idle);
    });
    connect(m_refinementChain, &RefinementChain::passedOver, this, &DictationSession::passOverRefiner);
    connect(m_refinementChain, &RefinementChain::preparing, this, &DictationSession::enterRefining);
    connect(m_refinementChain, &RefinementChain::secretsResolved, this,
            [this](const AppSettings &settings) { m_sessionSettings = settings; });
    connect(m_refinementChain, &RefinementChain::ready, this, &DictationSession::startRefiner);
    connect(m_refinementChain, &RefinementChain::exhausted, this, &DictationSession::deliverWithoutRefinement);
    connect(m_speech, &DictationSpeech::renewingSignIn, this, &DictationSession::popupOAuthRefreshRequested);
    connect(m_speech, &DictationSpeech::passedOver, this,
            [this](const QString &providerId, Stage stage, const ProviderFailure &failure) {
                noteProviderIssue(ProviderRole::Speech, providerId, stage, failure);
            });
    connect(m_speech, &DictationSpeech::signInObserved, this, [this](const QString &providerId, bool signedIn) {
        // The preview starts over with the provider that takes the dictation.
        if (signedIn) {
            emit previewDisplayChanged({});
        }
        noteSignIn(providerId, signedIn);
    });
    connect(m_speech, &DictationSpeech::ran, this,
            [this](const QString &providerId) { noteRan(ProviderRole::Speech, providerId); });
    connect(m_speech, &DictationSpeech::secretsResolved, this, [this](const AppSettings &settings) {
        if (m_sessionSettings) {
            m_sessionSettings = settings;
        }
    });
    connect(m_speech, &DictationSpeech::wordsMayBeMissing, this,
            [this](const SpeechFailure &failure) { m_speechWarning = partMissingWarning(failure); });
    connect(m_speech, &DictationSpeech::heldPastTheBudget, this, [this] {
        if (m_speechWarning.isEmpty()) {
            m_speechWarning = QStringLiteral("Part of the dictation may be missing. "
                                             "Too much was said while earlier words were still transcribed.");
        }
        if (m_state == DictationState::Listening) {
            stopListening();
        }
    });
    connect(m_speech, &DictationSpeech::readyToListen, this, &DictationSession::startMicrophone);
    connect(m_speech, &DictationSpeech::ended, this, [this] { beginRefinement(m_generation); });
    connect(m_speech, &DictationSpeech::failed, this, &DictationSession::endSpeechAfterFailure);
    connect(m_speech, &DictationSpeech::exhausted, this, &DictationSession::speechChainExhausted);
    connect(m_transcript, &TranscriptState::changed, this, [this](const QString &text) {
        m_transcriptIncludesCleanedSpeech =
            !text.isEmpty() && (m_transcriptIncludesCleanedSpeech || m_speech->cleanedUp());
        const int words = m_ui.previewWords;
        emit previewDisplayChanged(m_ui.transcriptionPreviewEnabled ? WordPreview::lastWords(text, words) : QString());
        qInfo() << "transcript changed length=" << text.size() << "previewWords=" << words;
        emit previewChanged(text);
    });
    connect(m_audio, &AudioInput::levelChanged, this, [this](float level) {
        emit audioLevelChanged(level);
        if (m_state == DictationState::Listening && level >= 0.02f) {
            m_heardSpeech = true;
        }
    });
    connect(m_audio, &AudioInput::audioChunk, this, [this](const QByteArray &pcm) {
        const bool acceptsAudio = m_state == DictationState::Starting
            || m_state == DictationState::Listening
            || m_state == DictationState::Stopping;
        if (!m_sessionSettings || !acceptsAudio) {
            return;
        }
        m_speech->hear(pcm);
        if (m_historyAudio) {
            m_historyAudio->write(pcm);
        }
    });
    // Audio no delivery took goes: a cancel, a failure, an empty result.
    connect(this, &DictationSession::stateChanged, this, [this](DictationState state) {
        if (state == DictationState::Idle || state == DictationState::Error) {
            discardHistoryAudio();
        }
    });
    connect(m_audio, &AudioInput::started, this, &DictationSession::microphoneStarted);
    connect(m_audio, &AudioInput::stopped, this, &DictationSession::microphoneStopped);
    connect(m_audio, &AudioInput::failed, this, &DictationSession::microphoneFailed);
    connect(m_delivery, &TextDeliveryAdapter::delivered, this, &DictationSession::finishDelivery);
}

void DictationSession::setScreenshotContextProvider(ScreenshotContextProvider *provider)
{
    if (m_screenshotProvider == provider) {
        return;
    }
    if (m_screenshotProvider) {
        m_screenshotProvider->cancel();
        disconnect(m_screenshotProvider, nullptr, this, nullptr);
    }
    m_screenshotProvider = provider;
    if (!m_screenshotProvider) {
        clearScreenshotContext();
        return;
    }
    connect(m_screenshotProvider,
            &ScreenshotContextProvider::captured,
            this,
            [this](const QByteArray &data, const QString &mediaType) {
                if (!m_sessionSettings
                    || m_screenshotCaptureGeneration != m_generation
                    || !m_sessionSettings->refinement.includeScreenshotContext) {
                    return;
                }
                m_screenshotData = data;
                m_screenshotMediaType = mediaType;
                qInfo() << "screenshot context captured bytes=" << data.size();
            });
    connect(m_screenshotProvider,
            &ScreenshotContextProvider::failed,
            this,
            [this](const QString &message) {
                if (m_screenshotCaptureGeneration == m_generation) {
                    qInfo().noquote() << "screenshot context omitted reason=" + message;
                }
            });
}

void DictationSession::setAudioMuffler(AudioMuffler *muffler)
{
    m_audioMuffler = muffler;
}

DictationSession::~DictationSession()
{
    m_speech->cancel();
    if (m_refiner) {
        m_refiner->cancel();
    }
    clearScreenshotContext();
}

DictationState DictationSession::state() const
{
    return m_state;
}

QString DictationSession::stateName() const
{
    return dictationStateName(m_state);
}

bool DictationSession::reviewUp() const
{
    return m_review.isUp();
}

QString DictationSession::lastTranscript() const
{
    return m_lastTranscript.isEmpty() ? m_transcript->text() : m_lastTranscript;
}

int DictationSession::listeningMs() const
{
    return m_listeningMs + (m_state == DictationState::Listening ? int(m_listeningClock.elapsed()) : 0);
}

QString DictationSession::lastMessage() const
{
    return m_lastMessage;
}

SessionResponse DictationSession::response(bool ok, const QString &message) const
{
    return {ok, stateName(), message.isEmpty() ? m_lastMessage : message};
}

void DictationSession::toggle()
{
    toggleSession({});
}

void DictationSession::toggleWith(const RunOverrides &overrides)
{
    toggleSession(overrides);
}

void DictationSession::toggleSession(const RunOverrides &overrides)
{
    qInfo().noquote() << "toggle requested state=" + stateName();
    if (m_state == DictationState::Idle || m_state == DictationState::Error
        || m_state == DictationState::Delivering) {
        startSession(overrides);
    } else if (m_state == DictationState::Starting
               || m_state == DictationState::Listening
               || m_state == DictationState::Paused
               || m_state == DictationState::Refining) {
        stopListening();
    } else if (m_state == DictationState::Reviewing) {
        startSession(overrides);
    }
}

void DictationSession::startListening()
{
    startSession({});
}

void DictationSession::startListeningWith(const RunOverrides &overrides)
{
    startSession(overrides);
}

void DictationSession::startSession(const RunOverrides &overrides)
{
    // A start while an edit is reviewed, from a toggle or a push-to-talk
    // press, is a follow-up to it, on the edit's own settings: overrides do
    // not apply.
    if (m_state == DictationState::Reviewing && !m_review.followingUp()) {
        startFollowUp();
        return;
    }
    const bool followUp = m_state == DictationState::Reviewing && m_review.followingUp();
    // A delivery that has answered only shows its receipt, which gives way to
    // the next dictation; one still on its way holds the shortcut. The start
    // goes straight on, never through Idle, where a pending update restart
    // would go ahead.
    const bool showingReceipt = m_state == DictationState::Delivering && m_completionTimer->isActive();
    if (m_state != DictationState::Idle && m_state != DictationState::Error && !followUp && !showingReceipt) {
        return;
    }
    m_completionTimer->stop();

    // A follow-up keeps the settings the edit was made with, and its plan.
    const AppSettings settings = followUp ? m_review.revision().settings : m_settings->dictationSnapshot();

    ++m_generation;
    m_speech->begin();
    const quint64 generation = m_generation;
    m_sessionSettings = settings;
    m_overrides = overrides;
    m_heardSpeech = false;
    m_target = {};
    // The chains wait for the target, whose Writing Profile may lead them.
    m_refinementChain->begin({});
    m_usedRawTranscript = false;
    m_providerHistory = {};
    m_listeningMs = 0;
    const quint64 step = setState(DictationState::Starting);
    if (step != m_step) {
        return;
    }
    qInfo().noquote() << "startListening credentialsPath=" + settings.accounts.claudeCredentialsPath
                      << "voiceBase=" + settings.speech.claudeEndpointBase;
    m_speechWarning.clear();
    m_lastTranscript.clear();
    m_transcript->clear();
    m_transcriptPipeline = {};
    emit previewDisplayChanged({});
    // The transcript announced itself cleared, and the preview went blank:
    // a handler of either may have stopped or cancelled the start.
    if (step != m_step) {
        return;
    }
    emit popupShowRequested(generation);
    QTimer::singleShot(s_popupPaintFallbackMs, this, [this, generation] {
        continueStartupAfterPopup(generation);
    });
}

int DictationSession::s_popupPaintFallbackMs = 50;

void DictationSession::setPopupPaintFallbackMs(int ms)
{
    s_popupPaintFallbackMs = ms;
}

void DictationSession::popupPresented(quint64 generation)
{
    continueStartupAfterPopup(generation);
}

void DictationSession::continueStartupAfterPopup(quint64 generation)
{
    if (generation != m_generation
        || generation == m_continuedStartupGeneration
        || m_state != DictationState::Starting
        || !m_sessionSettings) {
        return;
    }
    m_continuedStartupGeneration = generation;
    clearScreenshotContext();
    // A follow-up edits the same selection, so the Target is the review's:
    // capturing again would also replace the control the provider tracks.
    if (m_review.followingUp() || !m_targetProvider) {
        continueStartupWithTarget(generation, m_review.followingUp() ? m_review.revision().target : Target{});
        return;
    }
    // The answer can come later, from the compositor: a stop, a cancel or a
    // failure meanwhile ends this start, and the answer with it. A handler
    // run inside capture() does the same.
    const quint64 step = m_step;
    m_targetProvider->capture(this, [this, generation, step](const Target &target) {
        if (generation == m_generation && step == m_step) {
            continueStartupWithTarget(generation, target);
        }
    });
}

void DictationSession::continueStartupWithTarget(quint64 generation, const Target &target)
{
    m_target = target;
    // The target settles the Writing Profile, and with it the services the
    // session runs and the terms the speech request may carry. A follow-up
    // runs as the edit it follows did.
    if (m_review.followingUp()) {
        m_plan = m_review.revision().plan;
    } else {
        m_plan = planDictation(*m_sessionSettings, m_target, m_overrides, m_providers->offersSpeech());
        m_sessionSettings = m_plan.settings;
    }
    m_target.category = m_plan.app.category;
    openHistoryAudio();
    // Lengths only: the text itself stays out of the log.
    qInfo().noquote() << (m_review.followingUp() ? "target kept for follow-up app=" : "target captured app=")
                             + m_target.applicationId
                      << "role=" + m_target.role
                      << "accessible=" << m_target.accessible << "editable=" << m_target.editable
                      << "selectionLength=" << m_target.selectedText.size()
                      << "selectionEdit=" << m_target.hasSelection();
    if (!selectProviders()) {
        return;
    }
    const AppSettings settings = *m_sessionSettings;
    const RefinementSettings &effectiveRefinement = settings.refinement;
    auto cleanup = m_review.followingUp() ? std::nullopt : TranscriptPipeline::speechCleanup(m_plan, m_target);
    // Once, for whichever refiner in the chain reads it.
    const QStringList &refiners = m_refinementChain->providerIds();
    const bool chainReadsScreenshots = std::any_of(refiners.cbegin(), refiners.cend(), [this](const QString &id) {
        return m_providers->refinementProviderReadsScreenshots(id);
    });
    if (settings.refinement.includeScreenshotContext
        && effectiveRefinement.style != QStringLiteral("none")
        && m_screenshotProvider
        && chainReadsScreenshots
        && !m_target.secure
        && !m_target.hasSelection()
        && !m_review.followingUp()) {
        m_screenshotCaptureGeneration = generation;
        m_screenshotProvider->capture();
        if (cleanup) {
            cleanup->addScreenshotContext =
                [session = QPointer<DictationSession>(this), generation](RefinementContext &context) {
                    if (session && session->m_generation == generation
                        && session->m_screenshotCaptureGeneration == generation) {
                        context.screenshotData = session->m_screenshotData;
                        context.screenshotMediaType = session->m_screenshotMediaType;
                    }
                };
        }
    }
    if (settings.ui.pauseMediaDuringTranscription) {
        m_mediaController->pausePlaying();
    }

    // Walks the speech chain on from the provider it is on, never back: the
    // first provider that prepares takes the next attempt.
    const bool refines = !serviceChain(settings.refinement).isEmpty();
    m_speech->start(*m_sessionSettings, refines ? m_refiner.data() : nullptr, std::move(cleanup));
}

// The chains as the plan leads them. A fallback that is missing or can't
// listen for the Spoken Language is passed over later; the primary stops the
// dictation, as it always has.
bool DictationSession::selectProviders()
{
    const AppSettings &settings = *m_sessionSettings;
    const QString speech = settings.speech.services.main();
    const QStringList refiners = serviceChain(settings.refinement);
    qInfo().noquote() << "startListening speechProvider=" + speech
                      << "refinementProvider=" + (refiners.isEmpty() ? kNoRefinementProvider : refiners.first());
    if (!m_speech->selectProviders(settings.speech)) {
        failStartup(QStringLiteral("Unknown speech provider: %1").arg(speech), modelsPageFix());
        return false;
    }
    if (const QString problem = spokenLanguageProblem(settings.speech, m_providers->speechProviderLabel(speech));
        !problem.isEmpty()) {
        failStartup(problem, modelsPageFix());
        return false;
    }
    if (!refiners.isEmpty()) {
        selectTranscriptRefiner(refiners.first());
    }
    m_refinementChain->begin(refiners);
    return true;
}

// No provider is left to take the dictation: the start fails, or what was
// heard is refined as when the only provider fails.
void DictationSession::speechChainExhausted(const SpeechFailure &switchFailure)
{
    if (m_state != DictationState::Starting) {
        endSpeechAfterFailure(switchFailure);
        return;
    }
    const ProviderAttemptIssue only = m_providerHistory.issues.value(0);
    const QString message = m_speech->failureText(only.message, m_providerHistory.issues);
    if (!m_speech->triedFallbacks(m_providerHistory.issues)) {
        // Without internet, no setting would help.
        failStartup(message, only.offline ? PopupErrorAction{} : modelsPageFix());
        return;
    }
    failStartup(message, modelsPageFix());
}

void DictationSession::noteProviderIssue(ProviderRole role,
                                         const QString &providerId,
                                         Stage stage,
                                         const ProviderFailure &failure)
{
    qWarning().noquote() << "provider unavailable role=" << int(role) << "provider=" + providerId
                         << "stage=" << int(stage) << "message=" + failure.message;
    // Only a failure to connect, or a pass over, while the system says it is
    // offline, for a provider that needs the internet, lets the outcome say
    // "No internet".
    const bool offline =
        (failure.kind == ProviderFailureKind::Network || failure.kind == ProviderFailureKind::Timeout)
        && offlineFor(role, providerId);
    // Once the microphone is open, a speech provider has been sent audio.
    const bool wordsLost = role == ProviderRole::Speech && stage == Stage::Connect
        && m_state != DictationState::Starting;
    m_providerHistory.issues.append({role, providerId, stage, failure.kind, failure.message, offline, wordsLost});
    // Only a sign-in the service turned down is evidence: an unavailable
    // provider may have a keyring it can't read, not a missing sign-in.
    if (failure.kind == ProviderFailureKind::Authentication) {
        noteSignIn(providerId, false);
    }
}

bool DictationSession::offlineFor(ProviderRole role, const QString &providerId) const
{
    return m_sessionSettings && m_reachability == Reachability::Offline
        && needsInternet(role, providerId, *m_sessionSettings);
}

void DictationSession::noteSignIn(const QString &providerId, bool signedIn)
{
    const bool chatGpt =
        providerId == providerKey(ProviderId::Codex) || providerId == providerKey(ProviderId::AstraPlan);
    if (chatGpt && m_sessionSettings
        && !sameChatGptSignIn(m_sessionSettings->accounts, m_settings->dictationSnapshot().accounts)) {
        return;
    }
    if (providerSignsIn(providerId)) {
        emit providerSignInObserved(providerId, signedIn);
    }
}

void DictationSession::noteRan(ProviderRole role, const QString &providerId)
{
    QStringList &ran = role == ProviderRole::Speech ? m_providerHistory.speechRan : m_providerHistory.refinementRan;
    if (!ran.contains(providerId)) {
        ran.append(providerId);
    }
}

ProviderLabels DictationSession::providerLabels() const
{
    return m_providers->labels();
}

void DictationSession::setReviewKeys(const ReviewKeys &keys)
{
    if (m_review.setKeys(keys) && m_review.isUp()) {
        emitReview();
    }
}

void DictationSession::setReachability(Reachability reachability)
{
    m_reachability = reachability;
    m_speech->setReachability(reachability);
    m_refinementChain->setReachability(reachability);
}

void DictationSession::stopListening()
{
    // Stopping a follow-up before it was heard, or while it is refined,
    // leaves the review as it was, as cancelling it does.
    if (m_review.followingUp() && (m_state == DictationState::Starting || m_state == DictationState::Refining)) {
        cancel();
        return;
    }
    if (m_state == DictationState::Error) {
        ++m_generation;
        emit popupHideRequested();
        setState(DictationState::Idle);
        return;
    }
    if (m_state == DictationState::Refining) {
        // First: cancelling can make a refiner emit at once.
        m_refinementGeneration = 0;
        m_refinementChain->cancel();
        if (m_refiner) {
            m_refiner->cancel();
        }
        if (m_transcriptPipeline.editsSelection) {
            forgetSession();
            emit popupHideRequested();
            setState(DictationState::Idle);
        } else {
            m_lastMessage = QStringLiteral("Refinement cancelled");
            m_usedRawTranscript = true;
            deliverFinal(m_transcriptPipeline.deliveryFallback);
        }
        return;
    }
    if (m_state == DictationState::Paused) {
        // The microphone is already off; deliver once the paused attempt's
        // words, and any heard after a resume, are in.
        m_speech->stop();
        const quint64 step = setState(DictationState::Stopping, m_lastMessage);
        restoreOtherAudio();
        if (step == m_step) {
            m_speech->proceed();
        }
        return;
    }
    if (m_state == DictationState::Starting) {
        discard();
        emit popupHideRequested();
        setState(DictationState::Idle);
        return;
    }
    if (m_state != DictationState::Listening) {
        return;
    }
    m_speech->stop();
    const quint64 generation = m_generation;
    setState(DictationState::Stopping, m_lastMessage);
    // A handler of Stopping that cancelled has stopped this microphone, and
    // the one it is on now may be a replacement session's.
    if (generation != m_generation) {
        return;
    }
    qInfo() << "stopListening transcriptLength=" << m_transcript->text().size();
    // Stopping still takes the post-roll that arrives while the microphone
    // stops; the speech proceeds once it has stopped.
    stopMicrophone(Microphone::Stopping);
}

// The quit path. stopListening() finalizes — its Refining branch delivers the
// fallback transcript — so quitting must not go through it. No receipt either:
// the popup goes away with the process.
void DictationSession::cancelForShutdown()
{
    if (m_state == DictationState::Idle) {
        return;
    }
    m_review.end();
    discard();
    emit popupHideRequested();
    setState(DictationState::Idle);
}

void DictationSession::cancel()
{
    if (m_state == DictationState::Idle || m_state == DictationState::Delivering) {
        return;
    }
    if (m_state == DictationState::Error) {
        stopListening();
        return;
    }
    if (m_state == DictationState::Reviewing) {
        // Keep original: the selection was never touched, so there is
        // nothing to report.
        qInfo() << "selection edit kept the original";
        m_review.end();
        discard();
        emit popupHideRequested();
        setState(DictationState::Idle);
        return;
    }
    if (m_review.followingUp()) {
        qInfo().noquote() << "follow-up cancelled state=" + stateName();
        discard();
        returnToReview();
        return;
    }
    qInfo().noquote() << "cancel requested state=" + stateName();
    discard();
    // A handler of Idle may start another session, which the receipt of
    // this one must not cover.
    if (const quint64 step = setState(DictationState::Idle); step == m_step) {
        emit popupMessageRequested(cancelledOutcomeText(), PopupOutcome::Cancelled);
        const quint64 generation = m_generation;
        // The live setting: discard() has already dropped the session snapshot.
        QTimer::singleShot(m_settings->dictationSnapshot().output.completionStatusDurationMs, Qt::PreciseTimer, this,
                           [this, generation] {
                               if (generation == m_generation && m_state == DictationState::Idle) {
                                   emit popupHideRequested();
                               }
                           });
    }
}

// Bumps the generation and the attempt so every pending completion (startup
// preparation, speech, refinement, screenshot) is stale, stops the microphone
// at once, cancels the providers, and delivers nothing.
void DictationSession::discard()
{
    ++m_generation;
    abortMicrophone();
    m_speech->cancel();
    m_refinementChain->cancel();
    if (m_refiner) {
        m_refiner->cancel();
    }
    m_refinementGeneration = 0;
    m_completionTimer->stop();
    forgetSession();
    restoreOtherAudio();
}

// Drops what the session ran with: its settings, Target, screenshot and
// transcript pipeline.
void DictationSession::forgetSession()
{
    clearScreenshotContext();
    m_sessionSettings.reset();
    m_target = {};
    m_transcriptPipeline = {};
}

// Media the session paused stays paused: the person is still mid-dictation.
void DictationSession::pause()
{
    if (m_state != DictationState::Listening || m_microphone == Microphone::Pausing) {
        return;
    }
    qInfo() << "pause requested transcriptLength=" << m_transcript->text().size();
    // The post-roll arrives while the microphone stops and belongs to this
    // attempt; the session shows Paused once it has stopped.
    stopMicrophone(Microphone::Pausing);
}

void DictationSession::togglePause()
{
    if (m_state == DictationState::Paused) {
        resume();
    } else if (m_microphone == Microphone::Pausing) {
        // Pressed again before the pause took: listening goes on, in the
        // attempt that never paused.
        startMicrophone();
    } else {
        pause();
    }
}

void DictationSession::resume()
{
    if (m_state != DictationState::Paused || !m_sessionSettings) {
        return;
    }
    qInfo() << "resume requested";
    // Listening, with the next attempt open, before the microphone starts:
    // its first samples arrive while it starts.
    m_speech->resume();
    const quint64 step = setState(DictationState::Listening);
    if (step != m_step) {
        return;
    }
    m_speech->proceed();
    if (step != m_step) {
        return;
    }
    // What a warm microphone kept rolling during the pause stays out.
    m_audio->clearPreRoll();
    startMicrophone();
}

// For the first attempt, and after a pause; the session listens once the
// microphone has started.
void DictationSession::startMicrophone()
{
    m_microphone = Microphone::Starting;
    updateMicrophoneHeld();
    m_audio->start();
}

// stopping is Pausing or Stopping: what the session does once the microphone
// has stopped. A stop that comes while a pause's microphone stops ends as a
// stop instead.
void DictationSession::stopMicrophone(Microphone stopping)
{
    const Microphone was = std::exchange(m_microphone, stopping);
    if (was == Microphone::Off) {
        microphoneStopped();
    } else if (was == Microphone::Starting || was == Microphone::On) {
        m_audio->stop();
    }
}

// Nothing more from it reaches the session.
void DictationSession::abortMicrophone()
{
    if (std::exchange(m_microphone, Microphone::Off) != Microphone::Off) {
        m_audio->abort();
    }
    updateMicrophoneHeld();
}

void DictationSession::microphoneStarted()
{
    if (m_microphone != Microphone::Starting) {
        return;
    }
    m_microphone = Microphone::On;
    // A resume's microphone: the session listens already.
    if (m_state != DictationState::Starting) {
        return;
    }
    qInfo() << "audio capture started";
    m_speech->listen();
    // Only once the microphone listens: moving other apps' audio can keep the
    // sound server busy for seconds, as moving Bluetooth output does, and a
    // microphone still opening would wait for it.
    if (m_sessionSettings && m_sessionSettings->ui.muffleAudioDuringTranscription && m_audioMuffler) {
        m_audioMuffler->muffle();
    }
    setState(DictationState::Listening);
}

void DictationSession::microphoneStopped()
{
    const Microphone was = std::exchange(m_microphone, Microphone::Off);
    updateMicrophoneHeld();
    if (was == Microphone::Pausing && m_state == DictationState::Listening) {
        m_speech->pause();
        const quint64 step = setState(DictationState::Paused);
        emit audioLevelChanged(0.0f);
        if (step == m_step) {
            m_speech->proceed();
        }
    } else if (was == Microphone::Stopping && m_state == DictationState::Stopping) {
        // Only after the post-roll, so it does not pick paused media up from
        // the speakers.
        restoreOtherAudio();
        m_speech->proceed();
    }
}

void DictationSession::microphoneFailed(const QString &message)
{
    const Microphone was = std::exchange(m_microphone, Microphone::Off);
    if (was == Microphone::Off) {
        return;
    }
    if (m_state == DictationState::Starting) {
        qWarning().noquote() << "audio start failed message=" + message;
        // A provider that failed while the microphone started may have handed
        // over to one still preparing.
        m_speech->cancel();
        failSession(message);
        return;
    }
    if (was == Microphone::Starting) {
        qWarning().noquote() << "audio restart after pause failed message=" + message;
        // The speech lets go of an attempt the resume opened that heard
        // nothing, and delivers what the pause kept.
        stopListening();
        return;
    }
    qWarning().noquote() << "audio capture failed transcriptEmpty=" << m_transcript->isEmpty()
                         << "heardSpeech=" << m_heardSpeech << "message=" + message;
    // Speech heard may have no text yet: a provider that answers once the
    // input ends, as an endpoint does, still holds it.
    if (!m_transcript->isEmpty() || m_heardSpeech) {
        m_lastMessage = message;
        m_usedRawTranscript = true;
        stopListening();
        return;
    }
    m_speech->cancel();
    failSession(message);
}

void DictationSession::updateMicrophoneHeld()
{
    const bool held = m_microphone != Microphone::Off || m_state == DictationState::Starting
        || m_state == DictationState::Listening;
    if (std::exchange(m_microphoneHeld, held) != held) {
        emit microphoneChanged(held);
    }
}

// Listening and Paused come only after the first Listening.
void DictationSession::updateListening()
{
    const bool listening = m_state == DictationState::Listening || m_state == DictationState::Paused;
    if (std::exchange(m_listening, listening) != listening) {
        emit listeningChanged(listening);
    }
}

quint64 DictationSession::setState(DictationState state, const QString &message, const PopupErrorAction &fix)
{
    const quint64 step = ++m_step;
    // A follow-up that fails, before or after it was heard, leaves the
    // review as it was rather than ending in an error.
    if (state == DictationState::Error && m_review.followingUp()) {
        qWarning().noquote() << "follow-up failed message=" + message;
        returnToReview();
        return step;
    }
    if (state == DictationState::Listening) {
        m_listeningClock.start();
    } else if (m_state == DictationState::Listening) {
        m_listeningMs += int(m_listeningClock.elapsed());
    }
    m_state = state;
    m_lastMessage = message;
    const QString label = dictationStateLabel(state, message);
    if (state == DictationState::Error && !message.isEmpty()) {
        emit popupErrorRequested(message, fix);
    }
    qInfo().noquote() << "state changed state=" + stateName()
                      << "messagePresent=" + QString::number(!message.isEmpty());
    emit stateChanged(state);
    // A handler that moved the session on has announced its own state.
    if (step != m_step) {
        return step;
    }
    emit statusChanged(label);
    updateMicrophoneHeld();
    updateListening();
    return step;
}

void DictationSession::failStartup(const QString &message, const PopupErrorAction &fix)
{
    qWarning().noquote() << "speech unavailable message=" + message;
    const quint64 step = m_step;
    emit previewDisplayChanged({});
    if (step != m_step) {
        return;
    }
    failSession(message, fix);
}

// Ends the session in Error; a follow-up goes back to its review instead
// (setState). Paused media plays again.
void DictationSession::failSession(const QString &message, const PopupErrorAction &fix)
{
    abortMicrophone();
    if (m_refiner && m_state != DictationState::Refining) {
        m_refiner->cancel();
    }
    clearScreenshotContext();
    m_sessionSettings.reset();
    restoreOtherAudio();
    setState(DictationState::Error, message, fix);
}

void DictationSession::beginRefinement(quint64 generation)
{
    if (generation != m_generation || m_state != DictationState::Stopping) {
        qInfo() << "beginRefinement skipped stale generation";
        return;
    }
    if (m_transcript->isEmpty()) {
        qWarning() << "beginRefinement no transcript captured";
        failSession(m_heardSpeech
                        ? QStringLiteral("No transcript was returned. Try again or check the speech connection.")
                        : QStringLiteral("No speech was detected. Check the selected microphone and input level, then try again."));
        return;
    }

    if (!m_sessionSettings) {
        failSession(QStringLiteral("Dictation session options are unavailable"));
        return;
    }
    const AppSettings &settings = *m_sessionSettings;
    Target target = m_target;
    if (m_review.followingUp()) {
        // A follow-up edits the revision under review, not the selection.
        target.selectedText = m_review.revision().edit;
    }
    // The plan with the keys the chains have read since.
    DictationPlan plan = m_plan;
    plan.settings = settings;
    m_transcriptPipeline = TranscriptPipeline::prepare(m_transcript->text(), plan, target,
                                                       m_transcript->heardLanguage(), m_speech->cleanedUp());
    TranscriptPipelineResult &pipeline = m_transcriptPipeline;
    const RefinementSettings &refinement = pipeline.refinementSettings;
    const bool disabled = serviceChain(settings.refinement).isEmpty() || refinement.style == QStringLiteral("none");
    const bool bindingsOnly = !pipeline.editsSelection && pipeline.bindingResult.canSkipRefinement;
    if (disabled || m_speech->cleanedUp() || bindingsOnly) {
        // A prestarted refiner never receives a prompt on these paths.
        if (m_refiner) m_refiner->cancel();
        if (pipeline.editsSelection) {
            failSelectionEdit(QStringLiteral("Selection editing requires refinement to be enabled"));
            return;
        }
        // Apply local replacements even when speech already cleaned up the text.
        deliverFinal(pipeline.deliveryFallback);
        return;
    }

    m_refinementChain->prepare(settings, refinement, pipeline.refinementContext);
}

void DictationSession::startRefiner()
{
    const RefinementSettings refinement = m_refinementChain->currentSettings();
    // A handler of the sign-in or of Refining may have stopped or cancelled
    // the session, and with it dropped the settings the refiner runs with.
    const quint64 step = m_step;
    noteSignIn(refinement.services.main(), true);
    if (step != m_step || !enterRefining()) {
        return;
    }
    m_refinementStream.clear();
    m_previewReplacements = BindingProcessor::replacementsByPlaceholder(m_transcriptPipeline.bindingResult.placeholders);
    TranscriptPipelineResult &pipeline = m_transcriptPipeline;
    TranscriptPipeline::includeScreenshotContext(pipeline,
                                                 m_providers->refinementProviderReadsScreenshots(refinement.services.main()),
                                                 m_screenshotData,
                                                 m_screenshotMediaType);
    qInfo() << "refinement started provider=" << refinement.services.main()
            << "rawLength=" << m_transcript->text().size()
            << "placeholderLength=" << pipeline.refinementInput.size()
            << "selectionEdit=" << pipeline.editsSelection
            << "selectedLength=" << pipeline.refinementContext.target.selectedText.size()
            << "writingProfile=" << pipeline.refinementContext.writingProfile
            << "screenshotIncluded=" << pipeline.refinementContext.hasScreenshot()
            << "bindingCount=" << pipeline.bindingResult.placeholders.size()
            << "noBindCount=" << pipeline.noBindPhrases.size()
            << "vocabularyCount=" << pipeline.refinementVocabulary.size();
    noteRan(ProviderRole::Refinement, refinement.services.main());
    m_refiner->refine(pipeline.refinementInput,
                      pipeline.refinementVocabulary,
                      pipeline.refinementContext,
                      refinement,
                      m_sessionSettings->accounts);
}

bool DictationSession::enterRefining()
{
    if (m_state == DictationState::Refining) {
        return true;
    }
    // Before the state is announced: a handler that ends the session leaves
    // no refinement of its generation behind.
    m_refinementGeneration = m_generation;
    const quint64 step = setState(DictationState::Refining, m_lastMessage);
    return step == m_step;
}

// A refiner that fails to answer for want of a service makes way for the
// next; one that answers unusably or fails otherwise ends refinement as
// before.
void DictationSession::handleRefinementFailure(const ProviderFailure &failure)
{
    if (permitsProviderFallback(failure.kind)) {
        const quint64 step = m_step;
        passOverRefiner(m_refinementChain->currentId(), Stage::Connect, failure);
        // Its sign-in and the emptied preview are announced first.
        if (step != m_step) {
            return;
        }
        m_refinementChain->prepareNext(*m_sessionSettings, m_transcriptPipeline.refinementSettings);
        return;
    }
    qWarning().noquote() << "refinement failed message=" + failure.message;
    m_lastMessage = failure.message;
    deliverWithoutRefinement();
}

void DictationSession::passOverRefiner(const QString &providerId, Stage stage, const ProviderFailure &failure)
{
    qWarning().noquote() << "refinement failed message=" + failure.message;
    m_lastMessage = failure.message;
    noteProviderIssue(ProviderRole::Refinement, providerId, stage, failure);
    retireRefiner();
}

// Nothing it sends from now on counts, and the next refiner starts from an
// empty preview. The revision moves on first: cancelling can make a refiner
// emit at once.
void DictationSession::retireRefiner()
{
    ++m_refinementRevision;
    disconnectTranscriptRefiner();
    if (m_refiner) {
        m_refiner->cancel();
    }
    m_refinementStream.clear();
    emit popupRefinementPreviewChanged({});
}

// No refiner gave a result: a selection edit fails with the last reason, a
// dictation is pasted as spoken.
void DictationSession::deliverWithoutRefinement()
{
    if (m_transcriptPipeline.editsSelection) {
        failSelectionEdit(m_lastMessage);
        return;
    }
    m_usedRawTranscript = true;
    deliverFinal(m_transcriptPipeline.deliveryFallback);
}

void DictationSession::failSelectionEdit(const QString &message)
{
    m_refinementGeneration = 0;
    m_target = {};
    m_transcriptPipeline = {};
    failSession(message);
}

// The edit waits for the person to read it against the selection; Replace
// or Keep original ends the review.
void DictationSession::reviewSelectionEdit(const QString &revised)
{
    reviseSelectionEdit(revised);
    m_refinementGeneration = 0;
    enterReview();
}

// The edit becomes the revision, after the one a follow-up was dictated for.
void DictationSession::reviseSelectionEdit(const QString &revised)
{
    const QString spoken = m_transcript->text();
    m_review.revise({revised, {spoken}, m_target, *m_sessionSettings, m_plan, m_transcriptPipeline, m_speechWarning,
                     m_providerHistory, countWords(spoken), m_listeningMs});
}

// The review stays up, dimmed, while the follow-up is dictated as a session
// of its own.
void DictationSession::startFollowUp()
{
    qInfo() << "follow-up requested";
    m_review.startFollowUp();
    const quint64 step = m_step;
    emitReview();
    if (step != m_step) {
        return;
    }
    startSession({});
}

void DictationSession::returnToReview()
{
    m_review.endFollowUp();
    m_refinementGeneration = 0;
    const EditReview::Revision &revision = m_review.revision();
    m_target = revision.target;
    m_sessionSettings = revision.settings;
    m_plan = revision.plan;
    m_transcriptPipeline = revision.pipeline;
    // Nothing the follow-up met belongs in the receipt of the revision kept.
    m_usedRawTranscript = false;
    m_speechWarning = revision.speechWarning;
    m_providerHistory = revision.providerHistory;
    enterReview();
}

void DictationSession::enterReview()
{
    // The controller takes the review's keys as the state changes; when that
    // changes their names, setReviewKeys has already shown the review.
    const ReviewKeys keys = m_review.keys();
    if (const quint64 step = setState(DictationState::Reviewing); step != m_step) {
        return;
    }
    if (m_review.keys() == keys) {
        emitReview();
    }
}

void DictationSession::emitReview()
{
    emit popupSelectionEditReviewRequested(m_review.presentation());
}

void DictationSession::replaceSelection()
{
    if (m_state != DictationState::Reviewing || !m_sessionSettings) {
        return;
    }
    replaceWithRevision();
}

// Ends the review and delivers the revision, with the totals of every
// instruction spoken for it.
void DictationSession::replaceWithRevision()
{
    // The person may have clicked or typed in the Target while reading. The
    // edit replaces only the selection it was made from; any other goes
    // untouched and the edit waits on the clipboard. Read while the review is
    // still up: until the answer, a cancel or a follow-up acts on the review
    // as it stands, and the answer then counts for nothing. Of two Replaces,
    // the first answer delivers and so moves the session on past the other.
    const quint64 step = m_step;
    checkSelectionUnchanged(step, [this, step](bool unchanged) {
        if (step == m_step) {
            deliverRevision(unchanged);
        }
    });
}

void DictationSession::deliverRevision(bool selectionUnchanged)
{
    const EditReview::Revision review = m_review.revision();
    m_review.end();
    m_listeningMs = review.listeningMs;
    m_providerHistory = review.providerHistory;
    if (!selectionUnchanged) {
        // Only the clipboard: Insert or Press would land on the new selection.
        // Set on the App's choice, which outranks the Pasting page's steps.
        m_plan.app.pasting.steps = DeliverySteps{.insert = false, .press = false, .keep = true};
        deliverFinal(review.edit, selectionChangedNote(), review.spokenWords);
        return;
    }
    deliverFinal(review.edit, {}, review.spokenWords);
}

// The control the edit was made in must still be the focused one, holding the
// same selection. Without a way to read the Target, the selection is taken as
// it was.
void DictationSession::checkSelectionUnchanged(quint64 step, std::function<void(bool)> done)
{
    if (!m_targetProvider) {
        done(true);
        return;
    }
    // Checked first: capturing again replaces the control the provider tracks
    // with whichever is focused now, which a session moved on must not.
    m_targetProvider->focusMatch(m_target, this, [this, step, done](TargetProvider::FocusMatch focus) {
        if (focus != TargetProvider::FocusMatch::Same || step != m_step) {
            done(false);
            return;
        }
        m_targetProvider->capture(this, [this, done](const Target &now) {
            done(now.selectedText == m_target.selectedText && now.selectionStart == m_target.selectionStart
                 && now.selectionEnd == m_target.selectionEnd);
        });
    });
}

void DictationSession::deliverFinal(const QString &text, const QString &note, std::optional<int> spokenWords)
{
    if (!m_sessionSettings) {
        failSession(QStringLiteral("Dictation session options are unavailable"));
        return;
    }
    const AppSettings settings = *m_sessionSettings;
    const QString appName = !m_target.applicationName.isEmpty() ? m_target.applicationName
        : !m_target.processName.isEmpty()                      ? m_target.processName
                                                               : QStringLiteral("Unknown app");
    const QString profile = m_transcriptPipeline.refinementContext.writingProfile;
    const QString profileName = isBuiltInWritingProfile(profile)
        ? QString()
        : writingProfileLabel(profile, settings.refinement.writingProfiles);
    // A selection edit delivers the revised selection; what was dictated is
    // the instruction.
    const int words =
        spokenWords.value_or(countWords(m_transcriptPipeline.editsSelection ? m_transcript->text() : text));
    m_refinementGeneration = 0;
    m_lastTranscript = text;
    // A handler of Delivering or of the vocabulary's change, such as a quit,
    // may move the session on; it then delivers nothing.
    const quint64 step = setState(DictationState::Delivering);
    if (step != m_step) {
        return;
    }
    qInfo() << "deliverFinal length=" << text.size();
    m_settings->recordVocabularyUsage(text);
    if (step != m_step) {
        return;
    }
    m_awaitedDelivery = AwaitedDelivery{step, text, note, words, appName, m_target.applicationId.trimmed(), profile, profileName,
                                        settings.output.completionStatusDurationMs};
    ++m_unansweredDeliveries;
    m_delivery->deliver(settings.output, makeDeliveryContent(text, settings.output.format), m_target,
                        m_plan.app.pasting);
}

void DictationSession::finishDelivery(const DeliveryResult &result)
{
    // Answers come in order: one for an earlier delivery, which a shutdown
    // left behind, is never this one's.
    if (--m_unansweredDeliveries > 0) {
        return;
    }
    const AwaitedDelivery delivery = std::exchange(m_awaitedDelivery, {});
    if (delivery.step != m_step) {
        qInfo() << "delivery result ignored after the session moved on";
        return;
    }
    const HistoryKeep keep = historyKeepNow();
    if (result.ok && result.receipt != DeliveryReceipt::Copied && result.receipt != DeliveryReceipt::None
        && !m_target.secure && !m_target.hasSelection() && m_sessionSettings->screenLearning.enabled
        && m_sessionSettings->correctionLearningEnabled) {
        emit pasted(m_target, delivery.text, delivery.profile);
    }
    const bool intoPasswordField = m_target.secure;
    const std::optional<QString> raw =
        m_transcriptIncludesCleanedSpeech ? std::nullopt : std::optional{m_transcript->text()};
    const auto record = [&](HistoryOutcome outcome) {
        recordHistory(delivery, keep, outcome, raw, intoPasswordField);
    };
    clearScreenshotContext();
    m_sessionSettings.reset();
    m_target = {};
    if (result.ok) {
        emit transcriptDelivered(delivery.text);
        record(result.receipt == DeliveryReceipt::Copied ? HistoryOutcome::Copied : HistoryOutcome::Delivered);
        // A role without fallbacks ends as it always has, its failures unnamed.
        ProviderHistory history = m_providerHistory;
        history.issues.removeIf([this](const ProviderAttemptIssue &issue) {
            const QStringList &chain = issue.role == ProviderRole::Speech ? m_speech->providerIds()
                                                                          : m_refinementChain->providerIds();
            return chain.size() < 2;
        });
        DictationOutcome outcome = dictationOutcome(result.message,
                                                          result.receipt == DeliveryReceipt::Copied,
                                                          history,
                                                          m_usedRawTranscript,
                                                          m_speechWarning,
                                                          providerLabels());
        if (!delivery.note.isEmpty()) {
            outcome.message += popupMessageSeparator() + delivery.note;
        }
        m_lastMessage = outcome.message;
        emit popupMessageRequested(outcome.message, outcome.outcome, outcome.fix);
        emit statusChanged(outcome.message);
        // One that offers a fix stays up long enough to read and use it.
        const int durationMs = outcome.fix.fix == ErrorFix::None
            ? delivery.completionStatusDurationMs
            : std::max(popupErrorDismissMs(outcome.message), delivery.completionStatusDurationMs);
        m_completionTimer->start(durationMs);
    } else {
        qWarning().noquote() << "text delivery failed message=" + result.message;
        // Words that never arrived are what a person most wants to find again.
        record(HistoryOutcome::Undelivered);
        setState(DictationState::Error,
                 m_speechWarning.isEmpty() ? result.message : result.message + popupMessageSeparator() + m_speechWarning);
    }
}

HistoryKeep DictationSession::historyKeepNow() const
{
    if (!m_sessionSettings) {
        return HistoryKeep::Nothing;
    }
    // The live setting too: lowering it mid-session applies to this one.
    return std::min(historyKeep(m_sessionSettings->history, m_plan.app, m_target),
                    m_settings->dictationSnapshot().history.keeps);
}

void DictationSession::setHistoryAudioFolder(const QString &folder)
{
    m_historyAudioFolder = folder;
}

void DictationSession::openHistoryAudio()
{
    discardHistoryAudio();
    if (!m_historyAudioFolder.isEmpty() && historyKeepNow() == HistoryKeep::Audio) {
        m_historyAudio = new HistoryAudioWriter(m_historyAudioFolder, this);
    }
}

void DictationSession::discardHistoryAudio()
{
    if (m_historyAudio) {
        std::exchange(m_historyAudio, nullptr)->discard();
    }
}

void DictationSession::recordHistory(const AwaitedDelivery &delivery, HistoryKeep keep, HistoryOutcome outcome,
                                     const std::optional<QString> &raw, bool intoPasswordField)
{
    HistoryEntry entry;
    if (keep == HistoryKeep::Audio && m_historyAudio) {
        entry.audioPath = std::exchange(m_historyAudio, nullptr)->finish();
    }
    discardHistoryAudio();
    entry.outcome = outcome;
    entry.kept = keep;
    if (keep == HistoryKeep::Nothing) {
        emit dictationFinished(entry, intoPasswordField);
        return;
    }
    entry.kind = m_transcriptPipeline.editsSelection ? HistoryKind::Edit : HistoryKind::Dictation;
    entry.stats = {QDateTime::currentDateTime(), m_listeningMs, delivery.words, delivery.appName,
                   delivery.profile, delivery.profileName};
    entry.stats.speechProviders = m_providerHistory.speechRan;
    entry.stats.refinementProviders = m_providerHistory.refinementRan;
    entry.stats.applicationId = delivery.applicationId;
    if (keep >= HistoryKeep::Text) {
        // A selection edit's raw text is the instruction spoken.
        entry.text = delivery.text;
        entry.rawText = raw;
    }
    // Text and audio, but the encoder wrote nothing: the entry keeps text.
    if (keep == HistoryKeep::Audio && entry.audioPath.isEmpty()) {
        entry.kept = HistoryKeep::Text;
    }
    emit dictationFinished(entry, intoPasswordField);
}

void DictationSession::restoreOtherAudio()
{
    m_mediaController->resumePaused();
    if (m_audioMuffler) {
        m_audioMuffler->unmuffle();
    }
}

void DictationSession::clearScreenshotContext()
{
    if (m_screenshotProvider) {
        m_screenshotProvider->cancel();
    }
    m_screenshotData.clear();
    m_screenshotMediaType.clear();
    m_screenshotCaptureGeneration = 0;
}

// The failure ends the speech: what was heard is refined, or the session
// fails when nothing was.
void DictationSession::endSpeechAfterFailure(const SpeechFailure &failure)
{
    qWarning().noquote() << "speech transcriber failed transcriptEmpty=" << m_transcript->isEmpty()
                         << "message=" + failure.message;
    const bool hearing = m_state == DictationState::Listening || m_state == DictationState::Paused;
    if (!m_transcript->isEmpty() && (hearing || m_state == DictationState::Stopping)) {
        m_speechWarning = partMissingWarning(failure);
        // Refinement may still replace it.
        m_usedRawTranscript = true;
        if (hearing) {
            m_speech->cancel();
            abortMicrophone();
            const quint64 step = setState(DictationState::Stopping, failure.message);
            restoreOtherAudio();
            if (step == m_step) {
                beginRefinement(m_generation);
            }
            return;
        }
        // No provider takes a post-roll still arriving, or the one a stop
        // whose Stopping announcement brought the failure is about to ask
        // for; the media it would have waited for plays now.
        if (m_microphone != Microphone::Off) {
            abortMicrophone();
            restoreOtherAudio();
        }
        m_lastMessage = failure.message;
        beginRefinement(m_generation);
        return;
    }

    m_speech->cancel();
    // With fallbacks, every provider tried says why it could not take over.
    const QString message = m_speech->failureText(failure.message, m_providerHistory.issues);
    const PopupErrorAction fix = m_speech->triedFallbacks(m_providerHistory.issues)
        ? modelsPageFix()
        : PopupErrorAction{};
    failSession(message, fix);
}

bool DictationSession::selectTranscriptRefiner(const QString &providerId)
{
    TranscriptRefiner *provider = m_providers->refinementProvider(providerId);
    if (!provider) {
        return false;
    }
    // Always afresh, under a revision of its own: a refiner retired earlier
    // was disconnected.
    connectTranscriptRefiner(provider);
    return true;
}

void DictationSession::disconnectTranscriptRefiner()
{
    for (const QMetaObject::Connection &connection : m_refinerConnections) {
        QObject::disconnect(connection);
    }
    m_refinerConnections.clear();
}

void DictationSession::connectTranscriptRefiner(TranscriptRefiner *refiner)
{
    disconnectTranscriptRefiner();
    m_refiner = refiner;
    const quint64 revision = ++m_refinementRevision;
    const auto current = [this, revision] {
        return m_state == DictationState::Refining && m_refinementGeneration == m_generation
            && m_refinementRevision == revision;
    };
    m_refinerConnections << connect(m_refiner, &TranscriptRefiner::delta, this, [this, current](const QString &text) {
        if (!current()) {
            return;
        }
        // Selection edits stream the complete revised document, not the
        // dictated words; previewing it would flash the whole document
        // through the popup a few words at a time.
        if (m_transcriptPipeline.editsSelection) {
            return;
        }
        m_refinementStream += text;
        if (!m_ui.refinementPreviewEnabled) {
            emit popupRefinementPreviewChanged({});
            return;
        }
        // The stream carries the SPEECHER_BINDING_n placeholders; the preview
        // shows their bound values instead.
        const QString preview =
            BindingProcessor::restorePlaceholdersForPreview(m_refinementStream, m_previewReplacements);
        emit popupRefinementPreviewChanged(WordPreview::lastWords(preview, m_ui.previewWords));
    });
    m_refinerConnections << connect(m_refiner, &TranscriptRefiner::completed, this, [this, current](const QString &text) {
        if (!current()) {
            return;
        }
        const std::optional<QString> refined = TranscriptPipeline::restoreRefinedResult(
            m_transcriptPipeline,
            text);
        if (refined) {
            m_lastMessage.clear();
            m_usedRawTranscript = false;
        }
        if (refined && m_transcriptPipeline.editsSelection && m_ui.selectionEditReviewEnabled) {
            reviewSelectionEdit(*refined);
        } else if (refined && m_review.followingUp()) {
            // The review was turned off during a follow-up: the follow-up's
            // edit ends the review as Replace would, every instruction counted.
            // Reviewing first, so a stop or cancel while Replace reads the
            // Target acts on the review as it does during a manual Replace.
            reviseSelectionEdit(*refined);
            m_refinementGeneration = 0;
            if (const quint64 step = setState(DictationState::Reviewing); step != m_step) {
                return;
            }
            replaceWithRevision();
        } else if (refined) {
            deliverFinal(*refined);
        } else if (m_transcriptPipeline.editsSelection) {
            failSelectionEdit(QStringLiteral("The refinement model returned an unusable selection edit"));
        } else {
            // An unusable answer is not a missing service: no other refiner,
            // and the outcome is the plain receipt, as it always was.
            qWarning() << "refinement result could not be restored, delivering fallback";
            deliverFinal(m_transcriptPipeline.deliveryFallback);
        }
    });
    m_refinerConnections << connect(m_refiner, &TranscriptRefiner::failed, this, [this, current](const ProviderFailure &failure) {
        if (!current()) {
            return;
        }
        handleRefinementFailure(failure);
    });
}

} // namespace speecher
