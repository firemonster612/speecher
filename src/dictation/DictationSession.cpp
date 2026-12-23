#include "dictation/DictationSession.h"

#include "core/ProviderTable.h"
#include "core/SettingsStore.h"
#include "core/TranscriptState.h"
#include "core/WordPreview.h"
#include "core/settings/SpokenLanguages.h"
#include "dictation/DictationRefinement.h"
#include "dictation/SessionDelivery.h"
#include "dictation/SessionSound.h"
#include "dictation/SessionTarget.h"
#include "dictation/TranscriptPipeline.h"
#include "providers/ProviderRegistry.h"

#include <QDebug>

#include <algorithm>
#include <utility>

namespace speecher {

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
    , m_providers(providers)
    , m_transcript(new TranscriptState(this))
    , m_speech(new DictationSpeech(providers, m_transcript, this))
    , m_refinement(new DictationRefinement(providers, this))
    , m_sound(new SessionSound(audio, mediaController, this))
    , m_targets(new SessionTarget(targetProvider, this))
    , m_delivery(new SessionDelivery(settings, delivery, this))
{
    Q_ASSERT_X(m_settings, "DictationSession", "a session reads and records through the settings store");
    m_ui = m_settings->dictationSnapshot().ui;
    connect(m_settings, &SettingsStore::snapshotApplied, this, [this] {
        m_ui = m_settings->dictationSnapshot().ui;
    });
    m_receiptTimer.setSingleShot(true);
    m_receiptTimer.setTimerType(Qt::PreciseTimer);
    connect(&m_receiptTimer, &QTimer::timeout, this, [this] {
        emit popupHideRequested();
        if (m_state == DictationState::Delivering) {
            setState(DictationState::Idle);
        }
    });
    connect(m_targets, &SessionTarget::popupShowRequested, this, &DictationSession::popupShowRequested);
    connect(m_targets, &SessionTarget::found, this, &DictationSession::continueStartup);
    connect(&m_review, &EditReview::shown, this, &DictationSession::popupSelectionEditReviewRequested);
    connect(m_refinement, &DictationRefinement::preparing, this, &DictationSession::enterRefining);
    connect(m_refinement, &DictationRefinement::secretsResolved, this,
            [this](const AppSettings &settings) { m_sessionSettings = settings; });
    connect(m_refinement, &DictationRefinement::starting, this, [this](const QString &providerId) {
        const quint64 step = m_step;
        noteSignIn(providerId, true);
        if (step == m_step) {
            enterRefining();
        }
    });
    connect(m_refinement, &DictationRefinement::ran, this,
            [this](const QString &providerId) { m_receipt.noteRan(ProviderRole::Refinement, providerId); });
    connect(m_refinement, &DictationRefinement::preview, this, [this](const QString &text) {
        emit popupRefinementPreviewChanged(
            m_ui.refinementPreviewEnabled ? WordPreview::lastWords(text, m_ui.previewWords) : QString());
    });
    connect(m_refinement, &DictationRefinement::providerFailed, this,
            [this](const QString &providerId, Stage stage, const ProviderFailure &failure) {
                m_lastMessage = failure.message;
                noteProviderIssue(ProviderRole::Refinement, providerId, stage, failure);
            });
    connect(m_refinement, &DictationRefinement::refined, this, &DictationSession::finishRefinement);
    connect(m_refinement, &DictationRefinement::passedThrough, this,
            [this](const QString &text, bool servicesFailed) {
                if (servicesFailed) {
                    m_receipt.setUsedRawTranscript(true);
                }
                deliverFinal(text);
            });
    connect(m_refinement, &DictationRefinement::editFailed, this, [this](const QString &message) {
        m_target = {};
        failSession(message);
    });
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
            [this](const QString &providerId) { m_receipt.noteRan(ProviderRole::Speech, providerId); });
    connect(m_speech, &DictationSpeech::secretsResolved, this, [this](const AppSettings &settings) {
        if (m_sessionSettings) {
            m_sessionSettings = settings;
        }
    });
    connect(m_speech, &DictationSpeech::wordsMayBeMissing, this,
            [this](const SpeechFailure &failure) { m_receipt.noteWordsMissing(failure); });
    connect(m_speech, &DictationSpeech::heldPastTheBudget, this, [this] {
        m_receipt.noteAudioDropped();
        if (m_state == DictationState::Listening) {
            stopListening();
        }
    });
    connect(m_speech, &DictationSpeech::readyToListen, m_sound, &SessionSound::startMicrophone);
    connect(m_speech, &DictationSpeech::ended, this, &DictationSession::beginRefinement);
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
    connect(m_sound, &SessionSound::levelChanged, this, [this](float level) {
        emit audioLevelChanged(level);
        if (m_state == DictationState::Listening && level >= 0.02f) {
            m_heardSpeech = true;
        }
    });
    connect(m_sound, &SessionSound::heard, this, [this](const QByteArray &pcm) {
        const bool acceptsAudio = m_state == DictationState::Starting
            || m_state == DictationState::Listening
            || m_state == DictationState::Stopping;
        if (!m_sessionSettings || !acceptsAudio) {
            return;
        }
        m_speech->hear(pcm);
        m_delivery->hear(pcm);
    });
    connect(m_sound, &SessionSound::microphoneOpenChanged, this, &DictationSession::updateMicrophoneHeld);
    connect(m_sound, &SessionSound::microphoneStarted, this, &DictationSession::microphoneStarted);
    connect(m_sound, &SessionSound::microphonePaused, this, &DictationSession::microphonePaused);
    connect(m_sound, &SessionSound::microphoneStopped, this, &DictationSession::microphoneStopped);
    connect(m_sound, &SessionSound::microphoneFailed, this, &DictationSession::microphoneFailed);
    connect(m_delivery, &SessionDelivery::pasted, this, &DictationSession::pasted);
    connect(m_delivery, &SessionDelivery::answered, this, &DictationSession::finishDelivery);
}

void DictationSession::setScreenshotContextProvider(ScreenshotContextProvider *provider)
{
    m_refinement->setScreenshotProvider(provider);
}

void DictationSession::setAudioMuffler(AudioMuffler *muffler)
{
    m_sound->setMuffler(muffler);
}

bool DictationSession::canMuffleAudio() const
{
    return m_sound->canMuffle();
}

void DictationSession::setCamera(AudioInput *camera)
{
    m_sound->setCamera(camera);
}

bool DictationSession::silent() const
{
    // A follow-up that came to nothing leaves its own input behind.
    return m_state == DictationState::Reviewing ? m_plan.silent : m_sound->usesCamera();
}

void DictationSession::setHistoryAudioFolder(const QString &folder)
{
    m_delivery->setHistoryAudioFolder(folder);
}

DictationSession::~DictationSession()
{
    m_speech->cancel();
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

void DictationSession::toggleWith(const RunOverrides &overrides)
{
    qInfo().noquote() << "toggle requested state=" + stateName();
    if (m_state == DictationState::Idle || m_state == DictationState::Error
        || m_state == DictationState::Delivering || m_state == DictationState::Reviewing) {
        startListeningWith(overrides);
    } else if (m_state == DictationState::Starting
               || m_state == DictationState::Listening
               || m_state == DictationState::Paused
               || m_state == DictationState::Refining) {
        stopListening();
    }
}

// A delivery that has answered only shows its receipt, which gives way to the
// next dictation; one still on its way holds the shortcut. The start goes
// straight on, never through Idle, where a pending update restart would go
// ahead.
bool DictationSession::acceptsStart() const
{
    return m_state == DictationState::Idle || m_state == DictationState::Error || m_state == DictationState::Reviewing
        || (m_state == DictationState::Delivering && m_receiptTimer.isActive());
}

void DictationSession::startListeningWith(const RunOverrides &overrides)
{
    if (!acceptsStart()) {
        return;
    }
    // A start while an edit is reviewed, from a toggle or a push-to-talk
    // press, is a follow-up to it, on the edit's own settings: of the
    // overrides, only silent applies.
    if (m_state == DictationState::Reviewing && !m_review.followingUp()) {
        startFollowUp(overrides.silent);
        return;
    }
    const bool followUp = m_state == DictationState::Reviewing;
    m_receiptTimer.stop();

    // A follow-up keeps the settings the edit was made with, and its plan.
    const AppSettings settings = followUp ? m_review.revision().settings : m_settings->dictationSnapshot();

    m_sound->useCamera(overrides.silent && m_sound->hasCamera());
    m_speech->begin(m_sound->input().bytesPerSecond());
    m_sessionSettings = settings;
    m_overrides = overrides;
    m_heardSpeech = false;
    m_target = {};
    // The chains wait for the target, whose Writing Profile may lead them.
    m_refinement->begin();
    m_receipt = {};
    m_listeningMs = 0;
    const quint64 step = setState(DictationState::Starting);
    if (step != m_step) {
        return;
    }
    qInfo().noquote() << "startListening credentialsPath=" + settings.accounts.claudeCredentialsPath
                      << "voiceBase=" + settings.speech.claudeEndpointBase;
    m_lastTranscript.clear();
    m_transcript->clear();
    emit previewDisplayChanged({});
    // The transcript announced itself cleared, and the preview went blank:
    // a handler of either may have stopped or cancelled the start.
    if (step != m_step) {
        return;
    }
    // A follow-up edits the same selection, so the Target is the review's:
    // capturing again would also replace the control the provider tracks.
    m_targets->find(m_review.followingUp() ? std::optional(m_review.revision().target) : std::nullopt);
}

void DictationSession::setPopupPaintFallbackMs(int ms)
{
    SessionTarget::setPopupPaintFallbackMs(ms);
}

void DictationSession::popupPresented(quint64 generation)
{
    m_targets->popupPresented(generation);
}

void DictationSession::continueStartup(const Target &target)
{
    m_target = target;
    // The target settles the Writing Profile, and with it the services the
    // session runs and the terms the speech request may carry. A follow-up
    // runs as the edit it follows did.
    if (m_review.followingUp()) {
        m_plan = planFollowUp(m_review.revision().plan, m_settings->dictationSnapshot(), m_target, m_overrides, m_providers->offersSpeech());
        if (m_plan.silent != m_review.revision().plan.silent) {
            m_sessionSettings->speech = m_plan.settings.speech;
        }
    } else {
        m_plan = planDictation(*m_sessionSettings, m_target, m_overrides, m_providers->offersSpeech());
        m_plan.settings.speech.local = dictationsOwn(m_plan.settings.speech.local);
        m_sessionSettings = m_plan.settings;
    }
    m_target.category = m_plan.app.category;
    m_delivery->keepAudio(m_plan, m_target);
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
    auto cleanup = m_review.followingUp() ? std::nullopt : TranscriptPipeline::speechCleanup(m_plan, m_target);
    m_refinement->captureScreenshot(settings.refinement, m_target, cleanup);
    if (settings.ui.pauseMediaDuringTranscription) {
        m_sound->pauseMedia();
    }

    // Walks the speech chain on from the provider it is on, never back: the
    // first provider that prepares takes the next attempt.
    const bool refines = !serviceChain(settings.refinement).isEmpty();
    m_speech->start(settings, refines ? m_refinement->refiner() : nullptr, std::move(cleanup));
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
    m_refinement->selectProviders(refiners);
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
    const QList<ProviderAttemptIssue> &issues = m_receipt.providers().issues;
    const ProviderAttemptIssue only = issues.value(0);
    // Without internet, no setting would help.
    const bool fixable = m_speech->triedFallbacks(issues) || !only.offline;
    failStartup(m_speech->failureText(only.message, issues), fixable ? modelsPageFix() : PopupErrorAction{});
}

void DictationSession::noteProviderIssue(ProviderRole role,
                                         const QString &providerId,
                                         Stage stage,
                                         const ProviderFailure &failure)
{
    const bool offline =
        m_sessionSettings && failedOffline(role, providerId, failure.kind, *m_sessionSettings, m_reachability);
    // Once the microphone is open, a speech provider has been sent audio.
    const bool wordsLost = role == ProviderRole::Speech && stage == Stage::Connect
        && m_state != DictationState::Starting;
    m_receipt.noteIssue({role, providerId, stage, failure.kind, failure.message, offline, wordsLost});
    // Only a sign-in the service turned down is evidence: an unavailable
    // provider may have a keyring it can't read, not a missing sign-in.
    if (failure.kind == ProviderFailureKind::Authentication) {
        noteSignIn(providerId, false);
    }
}

void DictationSession::noteSignIn(const QString &providerId, bool signedIn)
{
    if (!providerSignsIn(providerId)
        || (m_sessionSettings
            && !signInDescribes(providerId, m_sessionSettings->accounts, m_settings->dictationSnapshot().accounts))) {
        return;
    }
    emit providerSignInObserved(providerId, signedIn);
}

void DictationSession::setReviewKeys(const ReviewKeys &keys)
{
    m_review.setKeys(keys);
}

void DictationSession::setReachability(Reachability reachability)
{
    m_reachability = reachability;
    m_speech->setReachability(reachability);
    m_refinement->setReachability(reachability);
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
        emit popupHideRequested();
        setState(DictationState::Idle);
        return;
    }
    if (m_state == DictationState::Refining) {
        // First: cancelling can make a refiner emit at once.
        m_refinement->cancel();
        if (m_target.hasSelection()) {
            endSilently();
        } else {
            m_receipt.setUsedRawTranscript(true);
            deliverFinal(m_refinement->spokenText());
        }
        return;
    }
    if (m_state == DictationState::Paused) {
        // The microphone is already off; deliver once the paused attempt's
        // words, and any heard after a resume, are in.
        m_speech->stop();
        const quint64 step = setState(DictationState::Stopping, m_lastMessage);
        m_sound->restoreOthers();
        if (step == m_step) {
            m_speech->proceed();
        }
        return;
    }
    if (m_state == DictationState::Starting) {
        endSilently();
        return;
    }
    if (m_state != DictationState::Listening) {
        return;
    }
    m_speech->stop();
    const quint64 step = setState(DictationState::Stopping, m_lastMessage);
    // A handler of Stopping that moved the session on has stopped this
    // microphone, and the one it is on now may be a replacement session's.
    if (step != m_step) {
        return;
    }
    qInfo() << "stopListening transcriptLength=" << m_transcript->text().size();
    // Stopping still takes the post-roll that arrives while the microphone
    // stops; the speech proceeds once it has stopped.
    m_sound->stopMicrophone();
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
    endSilently();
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
        endSilently();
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
        // The live setting: discard() has already dropped the session snapshot.
        // Started first, so a session a handler of the message starts stops it.
        m_receiptTimer.start(m_settings->dictationSnapshot().output.completionStatusDurationMs);
        emit popupMessageRequested(cancelledOutcomeText(), PopupOutcome::Cancelled);
    }
}

// Every completion still to come (the Target, speech, refinement, screenshot,
// a delivery's answer) goes nowhere, the microphone stops at once and nothing
// is delivered.
void DictationSession::discard()
{
    m_targets->cancel();
    m_sound->abortMicrophone();
    m_speech->cancel();
    m_refinement->cancel();
    m_delivery->drop();
    m_receiptTimer.stop();
    forgetSession();
    m_sound->restoreOthers();
}

void DictationSession::endSilently()
{
    discard();
    emit popupHideRequested();
    setState(DictationState::Idle);
}

// Drops what the session ran with: its settings, Target, words and screenshot.
void DictationSession::forgetSession()
{
    m_refinement->forget();
    m_sessionSettings.reset();
    m_target = {};
}

// Media the session paused stays paused: the person is still mid-dictation.
void DictationSession::pause()
{
    if (m_state != DictationState::Listening || m_sound->microphonePausing()) {
        return;
    }
    qInfo() << "pause requested transcriptLength=" << m_transcript->text().size();
    // The post-roll arrives while the microphone stops and belongs to this
    // attempt; the session shows Paused once it has stopped.
    m_sound->pauseMicrophone();
}

void DictationSession::togglePause()
{
    if (m_state == DictationState::Paused) {
        resume();
    } else if (m_sound->microphonePausing()) {
        // Pressed again before the pause took: listening goes on, in the
        // attempt that never paused.
        m_sound->startMicrophone();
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
    m_sound->resumeMicrophone();
}

void DictationSession::microphoneStarted()
{
    // A resume's microphone: the session listens already.
    if (m_state != DictationState::Starting) {
        return;
    }
    qInfo() << "audio capture started";
    m_speech->listen();
    // Only once the microphone listens: moving other apps' audio can keep the
    // sound server busy for seconds, as moving Bluetooth output does, and a
    // microphone still opening would wait for it.
    if (m_sessionSettings && m_sessionSettings->ui.muffleAudioDuringTranscription) {
        m_sound->muffleOthers();
    }
    setState(DictationState::Listening);
}

void DictationSession::microphonePaused()
{
    if (m_state != DictationState::Listening) {
        return;
    }
    m_speech->pause();
    const quint64 step = setState(DictationState::Paused);
    emit audioLevelChanged(0.0f);
    if (step == m_step) {
        m_speech->proceed();
    }
}

void DictationSession::microphoneStopped()
{
    if (m_state != DictationState::Stopping) {
        return;
    }
    // Only after the post-roll, so it does not pick paused media up from the
    // speakers.
    m_sound->restoreOthers();
    m_speech->proceed();
}

void DictationSession::microphoneFailed(const QString &message, bool starting)
{
    if (m_state == DictationState::Starting) {
        qWarning().noquote() << "audio start failed message=" + message;
    } else if (starting) {
        qWarning().noquote() << "audio restart after pause failed message=" + message;
        m_lastMessage = message;
        // The speech lets go of an attempt the resume opened that heard
        // nothing, and delivers what the pause kept.
        stopListening();
        return;
    } else {
        qWarning().noquote() << "audio capture failed transcriptEmpty=" << m_transcript->isEmpty()
                             << "heardSpeech=" << m_heardSpeech << "message=" + message;
        // Speech heard may have no text yet: a provider that answers once the
        // input ends, as an endpoint does, still holds it.
        if (!m_transcript->isEmpty() || m_heardSpeech) {
            m_lastMessage = message;
            m_receipt.setUsedRawTranscript(true);
            stopListening();
            return;
        }
    }
    // A provider that failed while the microphone started may have handed over
    // to one still preparing.
    m_speech->cancel();
    failSession(message);
}

void DictationSession::updateMicrophoneHeld()
{
    const bool held = !silent()
        && (m_sound->microphoneOpen() || m_state == DictationState::Starting || m_state == DictationState::Listening);
    if (std::exchange(m_microphoneHeld, held) != held) {
        emit microphoneChanged(held);
    }
}

// Listening and Paused come only after the first Listening.
void DictationSession::updateListening()
{
    const bool listening = !silent() && (m_state == DictationState::Listening || m_state == DictationState::Paused);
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
    // Audio no delivery took goes: a cancel, a failure, an empty result.
    if (state == DictationState::Idle || state == DictationState::Error) {
        m_delivery->discardAudio();
    }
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
    if (step == m_step) {
        failSession(message, fix);
    }
}

// Ends the session in Error; a follow-up goes back to its review instead
// (setState). Paused media plays again.
void DictationSession::failSession(const QString &message, const PopupErrorAction &fix)
{
    m_sound->abortMicrophone();
    if (m_state != DictationState::Refining) {
        m_refinement->releaseRefiner();
    }
    m_refinement->forget();
    m_sessionSettings.reset();
    m_sound->restoreOthers();
    setState(DictationState::Error, message, fix);
}

void DictationSession::beginRefinement()
{
    if (m_state != DictationState::Stopping) {
        qInfo().noquote() << "beginRefinement skipped state=" + stateName();
        return;
    }
    if (m_transcript->isEmpty()) {
        qWarning() << "beginRefinement no transcript captured";
        failSession(silent() && !m_lastMessage.isEmpty() ? m_lastMessage
                    : silent() ? QStringLiteral("No words were read. Face the camera with your mouth in view, then try again.")
                    : m_heardSpeech ? QStringLiteral("No transcript was returned. Try again or check the speech connection.")
                        : QStringLiteral("No speech was detected. Check the selected microphone and input level, then try again."));
        return;
    }

    if (!m_sessionSettings) {
        failSession(QStringLiteral("Dictation session options are unavailable"));
        return;
    }
    Target target = m_target;
    if (m_review.followingUp()) {
        // A follow-up edits the revision under review, not the selection.
        target.selectedText = m_review.revision().edit;
    }
    // The plan with the keys the chains have read since.
    DictationPlan plan = m_plan;
    plan.settings = *m_sessionSettings;
    m_refinement->run(m_transcript->text(), m_transcript->heardLanguage(), plan, target, m_speech->cleanedUp(),
                      [this] { return m_state == DictationState::Refining ? m_step : 0; });
}

void DictationSession::enterRefining()
{
    if (m_state != DictationState::Refining) {
        setState(DictationState::Refining, m_lastMessage);
    }
}

void DictationSession::finishRefinement(const QString &refined)
{
    m_receipt.setUsedRawTranscript(false);
    if (m_target.hasSelection() && m_ui.selectionEditReviewEnabled) {
        reviseSelectionEdit(refined);
        enterReview();
    } else if (m_review.followingUp()) {
        // The review was turned off during a follow-up: the follow-up's
        // edit ends the review as Replace would, every instruction counted.
        // Reviewing first, so a stop or cancel while Replace reads the
        // Target acts on the review as it does during a manual Replace.
        reviseSelectionEdit(refined);
        if (const quint64 step = setState(DictationState::Reviewing); step == m_step) {
            replaceWithRevision();
        }
    } else {
        deliverFinal(refined);
    }
}

// The edit becomes the revision, after the one a follow-up was dictated for.
// It waits for the person to read it against the selection; Replace or Keep
// original ends the review.
void DictationSession::reviseSelectionEdit(const QString &revised)
{
    const QString spoken = m_transcript->text();
    m_review.revise({revised, {spoken}, m_target, *m_sessionSettings, m_plan, m_overrides, m_receipt, countWords(spoken),
                     m_listeningMs});
}

// The review stays up, dimmed, while the follow-up is dictated as a session
// of its own.
void DictationSession::startFollowUp(bool silent)
{
    qInfo() << "follow-up requested";
    const quint64 step = m_step;
    RunOverrides overrides = m_review.revision().overrides;
    overrides.silent = silent;
    m_review.startFollowUp();
    if (step == m_step) {
        startListeningWith(overrides);
    }
}

void DictationSession::returnToReview()
{
    m_review.endFollowUp();
    const EditReview::Revision &revision = m_review.revision();
    m_target = revision.target;
    m_sessionSettings = revision.settings;
    m_plan = revision.plan;
    // Nothing the follow-up met belongs in the receipt of the revision kept.
    m_receipt = revision.receipt;
    enterReview();
}

void DictationSession::enterReview()
{
    // The controller takes the review's keys as the state changes, which
    // shows the review where that changes their names.
    if (const quint64 step = setState(DictationState::Reviewing); step == m_step) {
        m_review.show();
    }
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
    const auto current = [this, step] { return step == m_step; };
    m_targets->checkSelectionUnchanged(m_target, current, [this, current](bool unchanged) {
        if (current()) {
            deliverRevision(unchanged);
        }
    });
}

void DictationSession::deliverRevision(bool selectionUnchanged)
{
    const EditReview::Revision review = m_review.revision();
    m_review.end();
    m_listeningMs = review.listeningMs;
    m_receipt = review.receipt;
    if (!selectionUnchanged) {
        // Only the clipboard: Insert or Press would land on the new selection.
        // Set on the App's choice, which outranks the Pasting page's steps.
        m_plan.app.pasting.steps = DeliverySteps{.insert = false, .press = false, .keep = true};
    }
    deliverFinal(review.edit, selectionUnchanged ? QString() : selectionChangedNote(), review.spokenWords);
}

void DictationSession::deliverFinal(const QString &text, const QString &note, std::optional<int> spokenWords)
{
    if (!m_sessionSettings) {
        failSession(QStringLiteral("Dictation session options are unavailable"));
        return;
    }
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
    // A selection edit delivers the revised selection; what was dictated is
    // the instruction.
    const int count = spokenWords.value_or(countWords(m_target.hasSelection() ? m_transcript->text() : text));
    m_deliveryNote = note;
    m_plan.settings = *m_sessionSettings;
    m_delivery->deliver({text, count, m_listeningMs,
                         m_transcriptIncludesCleanedSpeech ? std::nullopt : std::optional(m_transcript->text()),
                         m_receipt.providers(), m_target, m_plan});
}

void DictationSession::finishDelivery(const DeliveryResult &result, const SessionDelivery::Words &words,
                                      const HistoryEntry &entry)
{
    forgetSession();
    if (!result.ok) {
        qWarning().noquote() << "text delivery failed message=" + result.message;
        // Words that never arrived are what a person most wants to find again.
        emit dictationFinished(entry, words.target.secure);
        setState(DictationState::Error, m_receipt.failureText(result.message));
        return;
    }
    emit transcriptDelivered(words.text);
    emit dictationFinished(entry, words.target.secure);
    DictationOutcome outcome =
        m_receipt.outcome(result, m_speech->providerIds(), m_refinement->providerIds(), m_providers->labels());
    if (!m_deliveryNote.isEmpty()) {
        outcome.message += popupMessageSeparator() + m_deliveryNote;
    }
    m_lastMessage = outcome.message;
    emit popupMessageRequested(outcome.message, outcome.outcome, outcome.fix);
    emit statusChanged(outcome.message);
    // One that offers a fix stays up long enough to read and use it.
    const int shownMs = words.plan.settings.output.completionStatusDurationMs;
    m_receiptTimer.start(outcome.fix.fix == ErrorFix::None ? shownMs
                                                           : std::max(popupErrorDismissMs(outcome.message), shownMs));
}

// The failure ends the speech: what was heard is refined, or the session
// fails when nothing was.
void DictationSession::endSpeechAfterFailure(const SpeechFailure &failure)
{
    qWarning().noquote() << "speech transcriber failed transcriptEmpty=" << m_transcript->isEmpty()
                         << "message=" + failure.message;
    const bool hearing = m_state == DictationState::Listening || m_state == DictationState::Paused;
    if (!m_transcript->isEmpty() && (hearing || m_state == DictationState::Stopping)) {
        m_receipt.noteWordsMissing(failure);
        // Refinement may still replace it.
        m_receipt.setUsedRawTranscript(true);
        if (hearing) {
            m_speech->cancel();
            m_sound->abortMicrophone();
            const quint64 step = setState(DictationState::Stopping, failure.message);
            m_sound->restoreOthers();
            if (step == m_step) {
                beginRefinement();
            }
            return;
        }
        // No provider takes a post-roll still arriving, or the one a stop
        // whose Stopping announcement brought the failure is about to ask
        // for; the media it would have waited for plays now.
        if (m_sound->microphoneOpen()) {
            m_sound->abortMicrophone();
            m_sound->restoreOthers();
        }
        m_lastMessage = failure.message;
        beginRefinement();
        return;
    }

    m_speech->cancel();
    // With fallbacks, every provider tried says why it could not take over.
    const QList<ProviderAttemptIssue> &issues = m_receipt.providers().issues;
    failSession(m_speech->failureText(failure.message, issues),
                m_speech->triedFallbacks(issues) ? modelsPageFix() : PopupErrorAction{});
}

} // namespace speecher
