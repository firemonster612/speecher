#pragma once

#include "core/DictationRecord.h"
#include "core/history/HistoryEntry.h"
#include "core/ProviderReadiness.h"
#include "dictation/DictationPorts.h"
#include "dictation/DictationSpeech.h"
#include "dictation/DictationTypes.h"
#include "dictation/EditReview.h"
#include "dictation/PopupPresentation.h"
#include "dictation/SelectionEditPresentation.h"
#include "dictation/SessionDelivery.h"
#include "dictation/SessionReceipt.h"

#include <QElapsedTimer>
#include <QTimer>

#include <optional>

namespace speecher {

class DictationRefinement;
class ProviderRegistry;
class SessionRecording;
class SessionSound;
class SessionTarget;
class SettingsStore;
class TranscriptState;

class DictationSession : public QObject {
    Q_OBJECT

public:
    DictationSession(SettingsStore *settings,
                     AudioInput *audio,
                     MediaController *mediaController,
                     TextDeliveryAdapter *delivery,
                     ProviderRegistry *providers,
                     QObject *parent = nullptr);
    DictationSession(SettingsStore *settings,
                     AudioInput *audio,
                     MediaController *mediaController,
                     TargetProvider *targetProvider,
                     TextDeliveryAdapter *delivery,
                     ProviderRegistry *providers,
                     QObject *parent = nullptr);
    ~DictationSession() override;

    DictationState state() const;
    // state()'s name, as IPC and the command line carry it.
    QString stateName() const;
    QString lastMessage() const;
    QString lastTranscript() const;
    // How long this session has listened so far, pauses left out.
    int listeningMs() const;
    // A selection edit is under review, a follow-up to it dictated or not.
    bool reviewUp() const;
    SessionResponse response(bool ok = true, const QString &message = {}) const;
    void toggleWith(const RunOverrides &overrides);
    void startListeningWith(const RunOverrides &overrides);
    void setScreenshotContextProvider(ScreenshotContextProvider *provider);
    // Where the platform can muffle other apps' audio; none leaves it alone.
    void setAudioMuffler(AudioMuffler *muffler);
    bool canMuffleAudio() const;
    // Whether the system says it can reach the internet. Only an outcome's
    // wording uses it: every provider in a chain is still tried.
    void setReachability(Reachability reachability);
    // Where a dictation's audio is written as it is heard, and stays while
    // its words haven't come out or What Speecher Keeps is Text and audio;
    // empty keeps none.
    void setHistoryAudioFolder(const QString &folder);
    // The session's safety copy, for History to follow.
    SessionRecording *recording() const { return m_recording; }
    // The keys that keep and replace while a selection edit is reviewed, as
    // the review names them. The controller sets them whenever it takes or
    // lets go of keys; a review on screen is shown again with the new ones.
    void setReviewKeys(const ReviewKeys &keys);

public slots:
    // While an edit is reviewed, toggle() and startListening() dictate a
    // follow-up instruction, which edits the revision under review;
    // cancelled or failed, it leaves the review as it was.
    void toggle();
    void startListening();
    void stopListening();
    // Shutdown teardown: cancels everything in flight and resumes paused
    // media without ever delivering text — quitting mid-dictation must not
    // paste into whatever window has focus. A delivery already under way
    // finishes, and its result is dropped. What was said is saved.
    void cancelForShutdown();
    // Throws the session away from Starting through Refining: nothing is
    // pasted or copied, and the popup says "Canceled" for a moment, with Undo
    // where something was said; its recording goes when that moment is over.
    // While a selection edit is reviewed it keeps the original, silently.
    // Dismisses an error; does nothing while idle or delivering, when the text
    // is already out.
    void cancel();
    // Transcribes and delivers the recording of a session that failed, or was
    // cancelled while its Undo shows, with the settings as they are now.
    void transcribeAgain();
    // Ends a review by putting the edit in place of the selection, or on the
    // clipboard when the selection is no longer the one it was made from.
    void replaceSelection();
    // Pause turns the microphone off and lets the speech provider finish the
    // words already spoken; they stay in the transcript. The session shows
    // Paused once the microphone has stopped. Resume listens on in a fresh
    // speech attempt. Stop while paused delivers what was said.
    void pause();
    void resume();
    // The pause button: pauses, or resumes while paused. Pressed again while
    // a pause's microphone still stops, it listens on.
    void togglePause();
    void popupPresented(quint64 generation);
    // How long startup waits for the popup to paint before proceeding without
    // it. Tests raise it so a slow runner cannot fire it under an assertion.
    static void setPopupPaintFallbackMs(int ms);
    // How long the microphone may send silence before the popup says so. Tests
    // lower it.
    static void setNotHearingMs(int ms);

signals:
    void stateChanged(DictationState state);
    void statusChanged(const QString &status);
    void previewChanged(const QString &transcript);
    void pasted(const speecher::Target &target, const QString &text, const QString &profile);
    void transcriptDelivered(const QString &text);
    // A finished Dictation Session, delivered or not, with what History may
    // keep of it: the least of What Speecher Keeps (as the session started
    // and as it is now), the app's choice and a password field's Stats; its
    // audio with Text and audio. Never for a cancelled session.
    // intoPasswordField says the Target was one, whose words Paste Again
    // never offers. Emitted while History keeps Nothing too, with nothing
    // in it to keep.
    void dictationFinished(const speecher::HistoryEntry &entry, bool intoPasswordField);
    void previewDisplayChanged(const QString &preview);
    void audioLevelChanged(float level);
    void popupShowRequested(quint64 generation);
    void popupHideRequested();
    // Last words of the refinement stream so far, for the popup preview while
    // Refining; the speech preview keeps flowing through previewDisplayChanged.
    void popupRefinementPreviewChanged(const QString &preview);
    // Something to know while the dictation goes on, over the popup: a backup
    // took over, or it is only being recorded.
    void popupNoticeRequested(const QString &notice);
    // The microphone sends only silence, as a muted one does, or no longer.
    void popupNotHearingChanged(bool notHearing);
    // A provider's sign-in renews before the dictation can go on.
    void popupOAuthRefreshRequested();
    // A delivery's receipt, which kind of outcome it reports, and the fix it
    // offers when a fallback provider stood in for one that needs attention
    // (an expired sign-in); ErrorFix::None otherwise.
    void popupMessageRequested(const QString &message,
                               PopupOutcome outcome,
                               const speecher::PopupErrorAction &fix = {});
    void popupErrorRequested(const QString &message, const speecher::PopupErrorAction &fix);
    // A selection edit to show against the selection, again with each
    // change, a follow-up starting or ending among them.
    void popupSelectionEditReviewRequested(const speecher::SelectionEditReview &review);
    // What a session learned about a provider's sign-in: present when it
    // prepared, missing or turned down when it failed for that.
    void providerSignInObserved(const QString &providerId, bool signedIn);
    // The session holds the microphone from a start's request, before it
    // prepares, or a resume, until the microphone has stopped, post-roll and
    // all; not while paused. A warm microphone's pre-roll, from just before
    // the request, was heard by others before the session held it.
    void microphoneChanged(bool held);
    // The session listens from its first Listening until it stops listening,
    // through pauses; a start that never listened does not.
    void listeningChanged(bool listening);

private:
    // Returns the step it took: a caller that runs code which can reach a
    // handler, this announcement's included, compares it with m_step after.
    quint64 setState(DictationState state, const QString &message = {}, const PopupErrorAction &fix = {});
    using Stage = ProviderAttemptIssue::Stage;
    // The rest of the start, once the Target is known.
    void continueStartup(const Target &target);
    void planSession();
    bool selectProviders();
    void speechChainExhausted(const SpeechFailure &switchFailure);
    void noteProviderIssue(ProviderRole role, const QString &providerId, Stage stage, const ProviderFailure &failure);
    void noteSignIn(const QString &providerId, bool signedIn);
    void failStartup(const QString &message, const PopupErrorAction &fix);
    void failSession(const QString &message, const PopupErrorAction &fix = {});
    // Ends in Error with the recording saved, offering to try again.
    void saveRecording(const QString &title, const QString &problem);
    void beginRefinement();
    void enterRefining();
    void finishRefinement(const QString &refined);
    void reviseSelectionEdit(const QString &revised);
    void replaceWithRevision();
    void startFollowUp();
    void returnToReview();
    void enterReview();
    // Ends the review, delivering the revision or, when the selection moved,
    // leaving it on the clipboard.
    void deliverRevision(bool selectionUnchanged);
    void endSpeechAfterFailure(const SpeechFailure &failure);
    void listenForSilence();
    void microphoneStarted();
    void microphonePaused();
    void microphoneStopped();
    void microphoneFailed(const QString &message);
    void updateMicrophoneHeld();
    void updateListening();
    // note follows the receipt, such as why an edit went to the clipboard.
    // spokenWords is what Insights records for a reviewed edit, whose
    // instructions are the words spoken; otherwise the text's own.
    void deliverFinal(const QString &text, const QString &note = {}, std::optional<int> spokenWords = {});
    // The receipt and the popup's outcome, once the delivery deliverFinal
    // asked for says what became of the words.
    void finishDelivery(const DeliveryResult &result, const SessionDelivery::Words &words, const HistoryEntry &entry);
    void discard();
    // Discards the session and takes the popup down with nothing to say.
    void endSilently();
    void dismissError();
    void forgetSession();

    SettingsStore *m_settings = nullptr;
    // The live UI settings, which apply the moment a save changes them,
    // mid-session too. Kept here so previews and streamed refinement never
    // read a whole snapshot per word.
    UiSettings m_ui;
    ProviderRegistry *m_providers = nullptr;
    TranscriptState *m_transcript = nullptr;
    // The session's speech, through the registry's transcribers.
    DictationSpeech *m_speech = nullptr;
    DictationRefinement *m_refinement = nullptr;
    SessionSound *m_sound = nullptr;
    SessionTarget *m_targets = nullptr;
    SessionRecording *m_recording = nullptr;
    SessionDelivery *m_delivery = nullptr;
    // The popup shows how the session ended: the receipt of a delivery, still
    // Delivering, or that it was cancelled. The next session takes it over.
    QTimer m_receiptTimer{this};
    DictationState m_state = DictationState::Idle;
    QString m_lastMessage;
    QString m_lastTranscript;
    EditReview m_review;
    // Bumped by every setState(), even to the same state. Code that just ran
    // something synchronous, such as an emit or a call into a provider, and
    // answers that come later compare it to see whether the session moved on:
    // every stop, cancel and failure goes through setState().
    quint64 m_step = 0;
    // The settings the session runs with: the saved ones until the Target is
    // known, then its plan's, as the chains read their keys into them.
    std::optional<AppSettings> m_sessionSettings;
    // What the session changes for itself, from the command line.
    RunOverrides m_overrides;
    // What it runs with, once the Target is known.
    DictationPlan m_plan;
    Target m_target;
    // By the microphone's level, or by the service.
    bool m_heardSpeech = false;
    QTimer m_notHearing{this};
    QTimer m_microphoneRestart{this};
    // How often it was started again since the microphone was lost.
    int m_microphoneRestarts = 0;
    // And has yet to have it back.
    bool m_microphoneLost = false;
    // From Listening to Stopping: the audio a Dictation Session transcribed.
    QElapsedTimer m_listeningClock;
    int m_listeningMs = 0;
    bool m_transcriptIncludesCleanedSpeech = false;
    SessionReceipt m_receipt;
    // Follows the receipt of the delivery under way.
    QString m_deliveryNote;
    // What the system last said about the internet.
    Reachability m_reachability = Reachability::Unknown;
    bool m_microphoneHeld = false;
    bool m_listening = false;
};

} // namespace speecher
