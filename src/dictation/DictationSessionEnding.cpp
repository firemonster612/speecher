#include "dictation/DictationSession.h"

// How a Dictation Session ends short of its words: cancelled, failed or shut
// down, and what its delivery answered; and transcribing its recording again.

#include "core/ProviderAttemptIssue.h"
#include "core/SettingsStore.h"
#include "core/TranscriptState.h"
#include "dictation/DictationRefinement.h"
#include "dictation/SessionDelivery.h"
#include "dictation/SessionRecording.h"
#include "dictation/SessionSound.h"
#include "dictation/SessionTarget.h"
#include "dictation/TranscriptPipeline.h"
#include "providers/ProviderRegistry.h"

#include <QDebug>

#include <algorithm>

namespace speecher {
namespace {

// How long a cancel can be undone, at the least.
constexpr int kUndoMs = 6000;

} // namespace

// The quit path. stopListening() finalizes — its Refining branch delivers the
// fallback transcript — so quitting must not go through it. No receipt either:
// the popup goes away with the process.
void DictationSession::cancelForShutdown()
{
    if (m_state == DictationState::Idle) {
        m_recording->drop();
        return;
    }
    // An edit under review has its words; it is the edit nobody answered.
    if (m_heardSpeech && !m_review.isUp() && !m_recording->isSaved()) {
        m_recording->save(listeningMs());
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
        dismissError();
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
    const bool canUndo = m_heardSpeech && m_recording->isOnlyCopy();
    discard();
    if (canUndo) {
        m_recording->close();
    } else {
        m_recording->drop();
    }
    // A handler of Idle may start another session, which the receipt of
    // this one must not cover.
    if (const quint64 step = setState(DictationState::Idle); step == m_step) {
        // The live setting: discard() has already dropped the session snapshot.
        // Started first, so a session a handler of the message starts stops it.
        const int shownMs = m_settings->dictationSnapshot().output.completionStatusDurationMs;
        m_receiptTimer.start(canUndo ? std::max(kUndoMs, shownMs) : shownMs);
        emit popupMessageRequested(cancelledOutcomeText(), PopupOutcome::Cancelled,
                                   {canUndo ? ErrorFix::Undo : ErrorFix::None});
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
    m_recording->drop();
    emit popupHideRequested();
    setState(DictationState::Idle);
}

void DictationSession::dismissError()
{
    m_recording->drop();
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
// (setState). Paused media plays again. What was said is saved, to try again.
void DictationSession::failSession(const QString &message, const PopupErrorAction &fix)
{
    m_sound->abortMicrophone();
    if (m_state != DictationState::Refining) {
        m_refinement->releaseRefiner();
    }
    m_refinement->forget();
    m_sessionSettings.reset();
    m_sound->restoreOthers();
    if (m_review.followingUp() || !m_recording->exists() || m_recording->audio().isEmpty()) {
        if (!m_review.followingUp()) {
            m_recording->drop();
        }
        setState(DictationState::Error, message, fix);
        return;
    }
    // With its words heard, what failed is the edit they asked for.
    saveRecording(m_transcript->isEmpty() ? QStringLiteral("Saved, not transcribed yet")
                                          : QStringLiteral("Saved, edit not made"),
                  message);
}

void DictationSession::saveRecording(const QString &title, const QString &problem)
{
    const int audioMs = listeningMs();
    m_recording->save(audioMs, problem);
    const QList<ProviderAttemptIssue> issues = m_receipt.speechIssues();
    const auto needsSetUp = [&issues](const QString &service) {
        return std::any_of(issues.cbegin(), issues.cend(), [&service](const ProviderAttemptIssue &issue) {
            return issue.providerId == service
                && (issue.kind == ProviderFailureKind::Authentication
                    || issue.kind == ProviderFailureKind::Unavailable);
        });
    };
    // Trying again can't mend a sign-in or a service that isn't set up; the
    // dictation waits in History.
    const bool safe = m_recording->isSafe();
    const QStringList &services = m_speech->providerIds();
    const bool setUpFirst = safe && std::all_of(services.cbegin(), services.cend(), needsSetUp);
    PopupErrorAction fix = setUpFirst ? modelsPageFix() : PopupErrorAction{ErrorFix::TryAgain};
    fix.saved = safe;
    setState(DictationState::Error, safe ? savedDictationText(title, problem, audioMs) : problem, fix);
}

void DictationSession::transcribeAgain()
{
    const bool cancelled = m_state == DictationState::Idle && m_receiptTimer.isActive();
    if ((m_state != DictationState::Error && !cancelled) || !m_recording->exists()) {
        return;
    }
    qInfo() << "transcribing the recording again audioMs=" << m_listeningMs;
    m_receiptTimer.stop();
    m_speech->begin();
    m_refinement->begin();
    m_receipt = {};
    m_sessionSettings = m_settings->dictationSnapshot();
    m_target = m_recording->target();
    planSession();
    m_lastTranscript.clear();
    const quint64 step = setState(DictationState::Stopping);
    m_transcript->clear();
    if (step != m_step || !selectProviders()) {
        return;
    }
    m_speech->transcribe(*m_sessionSettings, m_recording->audio(), TranscriptPipeline::speechCleanup(m_plan, m_target));
}

void DictationSession::finishDelivery(const DeliveryResult &result, const SessionDelivery::Words &words,
                                      const HistoryEntry &entry)
{
    forgetSession();
    if (!result.ok) {
        qWarning().noquote() << "text delivery failed message=" + result.message;
        // Words that never arrived are what a person most wants to find again.
        emit dictationFinished(entry, words.target.secure);
        if (entry.kept >= HistoryKeep::Text && !words.wordsMissing && !m_recording->wordsRefused()) {
            m_recording->take(entry.kept == HistoryKeep::Audio);
        }
        const QString problem = m_receipt.failureText(result.message);
        if (m_recording->exists()) {
            saveRecording(QStringLiteral("Saved, not delivered"), problem);
        } else {
            setState(DictationState::Error, problem);
        }
        return;
    }
    emit transcriptDelivered(words.text);
    emit dictationFinished(entry, words.target.secure);
    DictationOutcome outcome =
        m_receipt.outcome(result, m_speech->providerIds(), m_refinement->providerIds(), m_providers->labels());
    if (m_recording->exists()) {
        m_recording->save(m_listeningMs, QStringLiteral("Only part of it was transcribed."));
        if (m_recording->isSafe()) {
            outcome.message += popupMessageSeparator() + QStringLiteral("The whole recording is in History.");
        }
    }
    if (!m_deliveryNote.isEmpty()) {
        outcome.message += popupMessageSeparator() + m_deliveryNote;
    }
    if (m_recording->isOnlyCopy()) {
        // A receipt would go, and what has the missing words with it.
        setState(DictationState::Error, outcome.message, {ErrorFix::TryAgain});
        return;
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
