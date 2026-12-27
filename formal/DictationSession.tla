------------------------------ MODULE DictationSession ------------------------------
(***************************************************************************)
(* DictationSession's state machine (src/dictation/DictationSession.cpp    *)
(* and DictationSessionEnding.cpp)                                         *)
(* and the owners it keeps its parts in: SessionTarget (waiting for the    *)
(* popup, finding the Target, checking the selection), SessionSound (the   *)
(* microphone sub-state and the AudioInput under it, the audio muffler and *)
(* paused media), DictationRefinement, SessionDelivery (the delivery it    *)
(* hands to TextDelivery), SessionRecording (the safety copy of what was   *)
(* said) and EditReview with follow-up dictation.                          *)
(*                                                                         *)
(* The session is one record, s. Each C++ method is an operator from       *)
(* record to record, so a handler reads as the code does: what it calls,   *)
(* in order. Each step is one entry point: a user command (toggle,         *)
(* stopListening, togglePause, cancel, cancelForShutdown, transcribeAgain, *)
(* replaceSelection) or one callback (popup painted or its fallback timer, *)
(* target captured, AudioInput, DictationSpeech, RefinementChain, the      *)
(* delivery's answer, the receipt timer, Replace's selection check).       *)
(*                                                                         *)
(* Left out: handlers of the session's own signals that re-enter it (the   *)
(* m_step checks after an emit). Each entry point runs to completion.      *)
(*                                                                         *)
(* Collaborators are abstract:                                             *)
(*  - AudioInput keeps the contract in DictationPorts.h: start() replaces  *)
(*    any capture silently, stop() while starting drops the start and      *)
(*    stopped() follows, abort() says nothing more.                        *)
(*  - DictationSpeech moves through its phases; cancel() silences it.      *)
(*    It asks for the microphone as it starts and finds providers beside   *)
(*    it; words come and are taken back as attempts fail. With no provider *)
(*    left it goes on while the person talks, and ended() and exhausted()  *)
(*    after stop() and proceed() end it.                                   *)
(*  - RefinementChain: begin() and cancel() silence it, and a refiner's    *)
(*    answer counts only while the session's activeStep is non-zero.       *)
(*  - The disk takes what SessionRecording writes and History its entry.   *)
(*    Where one doesn't, the recording is not isSafe(): the popup and an   *)
(*    update's restart go by that, tests/test_dictation_session_saved.cpp. *)
(*  - The provider choices (target has a selection, providers selectable,  *)
(*    refinement skipped, review turned on, outcomes) are free.            *)
(*    Sign-in observations update account status outside the session. A   *)
(*    failed Antigravity check follows the same provider walk as any      *)
(*    other preparation failure.                                         *)
(***************************************************************************)
EXTENDS Naturals, FiniteSets

CONSTANTS MaxGen, MaxRevision

States == {"Idle", "Starting", "Listening", "Paused", "Stopping", "Refining",
           "Reviewing", "Delivering", "Error"}
Mics == {"Off", "Starting", "On", "Pausing", "Stopping"}
Devices == {"off", "starting", "on", "stopping"}
SpeechPhases == {"Idle", "Starting", "Listening", "Paused", "Stopping", "Finishing"}
ChainPhases == {"Idle", "Walking", "Refining"}

VARIABLE s

\* Fields, by the member they stand for (DictationSession's unless named):
\*   state m_state; micHeld m_microphoneHeld;
\*   mic SessionSound::m_microphone, over dev the AudioInput;
\*   muffled its AudioMuffler; mediaPaused its MediaController;
\*   gen SessionTarget::m_generation; popupWait its m_popupWait is active;
\*   popups the popup-painted answers still to come, by generation;
\*   captures TargetProvider::capture answers still to come, by generation;
\*   replaces Replace's selection checks still to come;
\*   settings m_sessionSettings set;
\*   speech DictationSpeech's phase; words the transcript is not empty;
\*   chain DictationRefinement's RefinementChain; chainGen the generation it
\*   was run for;
\*   targetSel m_target has a selection, which a refinement then edits;
\*   reviewUp / followingUp EditReview; revision counts its revisions;
\*   unanswered SessionDelivery::m_unanswered; awaiting its m_awaited is set;
\*   timer m_receiptTimer is active;
\*   heard m_heardSpeech; restart m_microphoneRestart is active;
\*   rec SessionRecording::exists(), recSel its Target has a selection.
\* History, read only by the properties:
\*   run the generation the session started with (startSession);
\*   reviewRun the run whose edit is under review;
\*   awaitRun the run whose words the awaited delivery carries;
\*   cancelled runs a cancel, discard or shutdown threw away;
\*   emitted runs reported delivered (transcriptDelivered);
\*   recRun the run recorded;
\*   kept runs History has, their recording saved or their words;
\*   badDeref an empty m_sessionSettings was dereferenced.

Init ==
    s = [state |-> "Idle", mic |-> "Off", micHeld |-> FALSE, muffled |-> FALSE,
         mediaPaused |-> FALSE, dev |-> "off", gen |-> 0, popupWait |-> FALSE,
         settings |-> FALSE, speech |-> "Idle", words |-> FALSE,
         chain |-> "Idle", chainGen |-> 0, targetSel |-> FALSE,
         reviewUp |-> FALSE, followingUp |-> FALSE,
         revision |-> 0, unanswered |-> 0, awaiting |-> FALSE, timer |-> FALSE,
         popups |-> {}, captures |-> {}, replaces |-> {},
         run |-> 0, reviewRun |-> 0, awaitRun |-> 0, cancelled |-> {},
         emitted |-> {}, badDeref |-> FALSE,
         restart |-> FALSE, heard |-> FALSE, rec |-> FALSE, recSel |-> FALSE, recRun |-> 0, kept |-> {}]

Gens == 0..MaxGen + 1

TypeOK ==
    /\ s.state \in States
    /\ s.mic \in Mics
    /\ s.dev \in Devices
    /\ s.speech \in SpeechPhases
    /\ s.chain \in ChainPhases
    /\ s.gen \in Gens /\ s.chainGen \in Gens
    /\ s.popups \subseteq Gens
    /\ s.captures \subseteq Gens
    /\ s.replaces \subseteq [n : {1, 2}, fresh : BOOLEAN]
    /\ s.unanswered \in 0..3
    /\ s.cancelled \subseteq Gens /\ s.emitted \subseteq Gens /\ s.kept \subseteq Gens
    /\ s.restart \in BOOLEAN /\ s.heard \in BOOLEAN /\ s.rec \in BOOLEAN /\ s.recRun \in Gens

-----------------------------------------------------------------------------
(* Small pieces                                                            *)

\* Every setState() bumps m_step: what waits on the old step is stale.
Tick(t) ==
    [t EXCEPT !.replaces = {[x EXCEPT !.fresh = FALSE] : x \in t.replaces}]

Held(t) == t.mic # "Off" \/ t.state \in {"Starting", "Listening"}

UpdateMicrophoneHeld(t) == [t EXCEPT !.micHeld = Held(t)]

\* setState without the follow-up's way back to its review.
SetStatePlain(t, st) == UpdateMicrophoneHeld([Tick(t) EXCEPT !.state = st])

EnterReview(t) == SetStatePlain(t, "Reviewing")

\* The revision under review comes back: its Target and settings.
ReturnToReview(t) ==
    EnterReview([t EXCEPT !.followingUp = FALSE, !.settings = TRUE, !.targetSel = TRUE])

\* A follow-up that fails goes back to its review rather than to Error.
SetState(t, st) ==
    IF st = "Error" /\ t.followingUp
    THEN ReturnToReview(Tick(t))
    ELSE SetStatePlain(t, st)

RestoreOtherAudio(t) == [t EXCEPT !.muffled = FALSE, !.mediaPaused = FALSE]

StartMicrophone(t) == UpdateMicrophoneHeld([t EXCEPT !.mic = "Starting", !.dev = "starting"])

AbortMicrophone(t) ==
    UpdateMicrophoneHeld([t EXCEPT !.dev = IF t.mic # "Off" THEN "off" ELSE t.dev,
                                   !.mic = "Off"])

SpeechCancel(t) == [t EXCEPT !.speech = "Idle"]
SpeechStop(t) ==
    [t EXCEPT !.speech = IF t.speech \in {"Listening", "Paused"} THEN "Stopping" ELSE t.speech]
SpeechProceed(t) ==
    [t EXCEPT !.speech = IF t.speech = "Stopping" THEN "Finishing" ELSE t.speech]

ReleaseRefiner(t) ==
    [t EXCEPT !.chain = IF t.chain = "Refining" THEN "Idle" ELSE t.chain]

ForgetSession(t) == [t EXCEPT !.settings = FALSE, !.targetSel = FALSE]

\* Every completion still to come goes stale; nothing is delivered.
Discard(t) ==
    LET d == ForgetSession(
               [SpeechCancel(AbortMicrophone([t EXCEPT !.gen = t.gen + 1, !.popupWait = FALSE]))
                EXCEPT !.chain = "Idle", !.awaiting = FALSE, !.timer = FALSE])
    IN RestoreOtherAudio(d)

\* SessionRecording. Dropping one that was saved only lets go of it.
Saved(t) == t.rec /\ t.recRun \in t.kept
SaveRecording(t) == [t EXCEPT !.kept = IF t.rec THEN t.kept \cup {t.recRun} ELSE t.kept]
DropRecording(t) == [t EXCEPT !.rec = FALSE]

EndSilently(t) == SetState(DropRecording(Discard(t)), "Idle")

\* The activeStep given to DictationRefinement::run: a refiner's answer counts
\* only while this is true.
ActiveStep(t) == t.state = "Refining"

-----------------------------------------------------------------------------
(* Failing, delivering, reviewing                                          *)

FailSession(t) ==
    LET a == AbortMicrophone(t)
        b == IF a.state # "Refining" THEN ReleaseRefiner(a) ELSE a
        c == RestoreOtherAudio([b EXCEPT !.settings = FALSE])
    IN SetState(IF c.followingUp THEN c
                \* No audio comes before Listening, and what came may be speech
                \* too quiet for its level to say so.
                ELSE IF c.heard \/ c.state # "Starting" THEN SaveRecording(c)
                ELSE DropRecording(c), "Error")

FailSelectionEdit(t) ==
    FailSession([t EXCEPT !.targetSel = FALSE])

\* content is the run whose words go out.
DeliverFinal(t, content) ==
    IF ~t.settings
    THEN FailSession(t)
    ELSE LET d == SetState(t, "Delivering")
         IN [d EXCEPT !.awaiting = TRUE, !.awaitRun = content,
                      !.unanswered = d.unanswered + 1]

\* reviseSelectionEdit reads *m_sessionSettings.
Revise(t) ==
    [t EXCEPT !.revision = t.revision + 1, !.reviewUp = TRUE, !.followingUp = FALSE,
              !.reviewRun = t.run, !.badDeref = t.badDeref \/ ~t.settings]

\* SessionTarget::checkSelectionUnchanged asks the Target; its answer comes
\* later.
ReplaceWithRevision(t) ==
    [t EXCEPT !.replaces =
        t.replaces \cup {[n |-> IF \E x \in t.replaces : x.n = 1 THEN 2 ELSE 1,
                          fresh |-> TRUE]}]

DeliverRevision(t) ==
    DeliverFinal([t EXCEPT !.reviewUp = FALSE, !.followingUp = FALSE], t.reviewRun)

FinishRefinement(t, refined, reviewOn) ==
    IF refined /\ t.targetSel /\ reviewOn
    THEN EnterReview(Revise(t))
    ELSE IF refined /\ t.followingUp
    THEN ReplaceWithRevision(SetState(Revise(t), "Reviewing"))
    ELSE IF refined
    THEN DeliverFinal(t, t.run)
    ELSE IF t.targetSel
    THEN FailSelectionEdit(t)
    ELSE DeliverFinal(t, t.run)

EnterRefining(t) ==
    IF t.state = "Refining" THEN t
    ELSE SetState(t, "Refining")

\* skip: refinement is off, speech already cleaned up, or bindings alone do.
BeginRefinement(t, skip) ==
    IF t.state # "Stopping" THEN t
    ELSE IF ~t.words \/ ~t.settings
    THEN FailSession(IF t.heard \/ t.followingUp THEN t ELSE DropRecording(t))
    ELSE IF skip
    THEN IF t.targetSel THEN FailSelectionEdit(ReleaseRefiner(t))
         ELSE DeliverFinal(ReleaseRefiner(t), t.run)
    ELSE [t EXCEPT !.chain = "Walking", !.chainGen = t.gen]

-----------------------------------------------------------------------------
(* The microphone                                                          *)

MicrophoneStopped(t) ==
    LET was == t.mic
        a == UpdateMicrophoneHeld([t EXCEPT !.mic = "Off"])
    IN IF was = "Pausing" /\ a.state = "Listening"
       THEN SetState([a EXCEPT !.speech = IF a.speech = "Listening" THEN "Paused"
                                          ELSE a.speech], "Paused")
       ELSE IF was = "Stopping" /\ a.state = "Stopping"
       THEN SpeechProceed(RestoreOtherAudio(a))
       ELSE a

StopMicrophone(t, stopping) ==
    LET was == t.mic
        a == [t EXCEPT !.mic = stopping]
    IN IF was = "Off" THEN MicrophoneStopped(a)
       ELSE IF was \in {"Starting", "On"} THEN [a EXCEPT !.dev = "stopping"]
       ELSE a

MicrophoneStarted(t) ==
    IF t.mic # "Starting" THEN t
    ELSE LET a == [t EXCEPT !.mic = "On"]
         IN IF a.state # "Starting" THEN a
            ELSE SetState([a EXCEPT !.speech = IF a.speech = "Starting" THEN "Listening"
                                               ELSE a.speech,
                                    !.muffled = a.muffled \/ a.settings], "Listening")

-----------------------------------------------------------------------------
(* stopListening, cancel                                                   *)

CancelFollowUp(t) ==
    LET d == Discard([t EXCEPT !.cancelled = t.cancelled \cup {t.run}])
    IN ReturnToReview(d)

\* The popup says it was cancelled until the receipt timer, and what was said
\* can be had back until then.
CancelDictation(t) ==
    LET d == Discard([t EXCEPT !.cancelled = t.cancelled \cup {t.run}])
        canUndo == t.heard /\ t.rec /\ ~Saved(t)
    IN [SetState(IF canUndo THEN d ELSE DropRecording(d), "Idle") EXCEPT !.timer = TRUE]

StopListening(t) ==
    IF t.followingUp /\ t.state \in {"Starting", "Refining"}
    THEN CancelFollowUp(t)
    ELSE IF t.state = "Error"
    THEN SetState(DropRecording(t), "Idle")
    ELSE IF t.state = "Refining"
    THEN LET a == [t EXCEPT !.chain = "Idle"]
         IN IF a.targetSel
            THEN CancelDictation(a)
            ELSE DeliverFinal(a, a.run)
    ELSE IF t.state = "Paused"
    THEN SpeechProceed(RestoreOtherAudio(SetState(SpeechStop(t), "Stopping")))
    ELSE IF t.state = "Starting"
    THEN EndSilently([t EXCEPT !.cancelled = t.cancelled \cup {t.run}])
    ELSE IF t.state # "Listening"
    THEN t
    ELSE StopMicrophone(SetState(SpeechStop(t), "Stopping"), "Stopping")

Cancel(t) ==
    IF t.state \in {"Idle", "Delivering"} THEN t
    ELSE IF t.state = "Error" THEN StopListening(t)
    ELSE IF t.state = "Reviewing"
    THEN EndSilently([t EXCEPT !.reviewUp = FALSE, !.followingUp = FALSE,
                               !.cancelled = t.cancelled \cup {t.run, t.reviewRun, t.recRun}])
    ELSE IF t.followingUp
    THEN CancelFollowUp(t)
    ELSE CancelDictation(t)

CancelForShutdown(t) ==
    IF t.state = "Idle" THEN DropRecording(t)
    ELSE LET k == IF t.heard /\ ~t.reviewUp THEN SaveRecording(t) ELSE t IN EndSilently(
            [k EXCEPT !.reviewUp = FALSE, !.followingUp = FALSE,
                      !.cancelled = t.cancelled \cup {t.run}
                                    \cup (IF t.reviewUp THEN {t.reviewRun, t.recRun} ELSE {})
                                    \cup (IF t.state = "Delivering" THEN {t.awaitRun} ELSE {})])

-----------------------------------------------------------------------------
(* Speech failures                                                         *)

EndSpeechAfterFailure(t, skip) ==
    LET hearing == t.state \in {"Listening", "Paused"}
    IN IF t.words /\ (hearing \/ t.state = "Stopping")
       THEN IF hearing
            THEN LET a == RestoreOtherAudio(
                            SetState(AbortMicrophone(SpeechCancel(t)), "Stopping"))
                 IN BeginRefinement(a, skip)
            ELSE LET a == IF t.mic # "Off" THEN RestoreOtherAudio(AbortMicrophone(t)) ELSE t
                 IN BeginRefinement(a, skip)
       ELSE FailSession(SpeechCancel(t))

\* While the person may still talk, a recorded dictation goes on without a
\* provider.
SpeechChainExhausted(t, skip) ==
    LET a == [t EXCEPT !.speech = "Idle"]
    IN IF t.state \in {"Starting", "Listening", "Paused"} /\ t.rec /\ ~t.followingUp THEN t
       ELSE IF t.state # "Starting" THEN EndSpeechAfterFailure(a, skip)
       ELSE FailSession(a)

\* again: restarts are left for a microphone lost while listening, or gone as a
\* pause ends.
MicrophoneFailed(t, again) ==
    LET was == t.mic
        a == [t EXCEPT !.mic = "Off"]
    IN IF was = "Off" THEN t
       ELSE IF a.state = "Starting" THEN FailSession(SpeechCancel(a))
       ELSE IF again THEN [a EXCEPT !.restart = TRUE]
       ELSE IF a.heard THEN StopListening(a)
       ELSE FailSession(SpeechCancel(a))

-----------------------------------------------------------------------------
(* Starting                                                                *)

\* providersOk: selectProviders found the speech provider and the Spoken
\* Language; otherwise the start fails.
\* continueStartup reads *m_sessionSettings.
ContinueStartup(t, sel, providersOk) ==
    LET a == [t EXCEPT !.targetSel = sel, !.badDeref = t.badDeref \/ ~t.settings]
    IN IF ~providersOk THEN FailSession(a)
       ELSE StartMicrophone([a EXCEPT !.mediaPaused = TRUE, !.speech = "Starting"])

\* SessionRecording::begin, once the Target is known; a password field gets no
\* recording.
BeginRecording(t, sel, secure) ==
    [t EXCEPT !.rec = ~secure, !.recSel = sel, !.recRun = t.run]

\* SessionTarget::look.
Look(t, providersOk) ==
    LET a == [t EXCEPT !.popupWait = FALSE]
    IN IF a.followingUp
       \* A follow-up edits the review's selection: no new capture.
       THEN ContinueStartup(a, TRUE, providersOk)
       ELSE [a EXCEPT !.captures = a.captures \cup {a.gen}]

\* SessionTarget::popupPresented.
PopupPresented(t, g, providersOk) ==
    IF g # t.gen \/ ~t.popupWait THEN t ELSE Look(t, providersOk)

StartSessionBody(t) ==
    LET followUp == t.state = "Reviewing" /\ t.followingUp
        showingReceipt == t.state = "Delivering" /\ t.timer
    IN IF t.state \notin {"Idle", "Error"} /\ ~followUp /\ ~showingReceipt
       THEN t
       ELSE LET g == t.gen + 1
                a == [t EXCEPT !.timer = FALSE, !.gen = g, !.speech = "Idle",
                               !.settings = TRUE, !.targetSel = FALSE, !.chain = "Idle",
                               !.words = FALSE, !.run = g, !.heard = FALSE,
                               !.rec = t.rec /\ followUp]
                b == SetState(a, "Starting")
            IN [b EXCEPT !.popups = b.popups \cup {g}, !.popupWait = TRUE]

\* While an edit is reviewed, a start dictates a follow-up to it.
StartSession(t) ==
    IF t.state = "Reviewing" /\ ~t.followingUp
    THEN StartSessionBody([t EXCEPT !.followingUp = TRUE])
    ELSE StartSessionBody(t)

Toggle(t) ==
    IF t.state \in {"Idle", "Error", "Delivering", "Reviewing"} THEN StartSession(t)
    ELSE IF t.state \in {"Starting", "Listening", "Paused", "Refining"} THEN StopListening(t)
    ELSE t

Pause(t) ==
    IF t.state # "Listening" \/ t.mic = "Pausing" THEN t
    ELSE StopMicrophone(t, "Pausing")

Resume(t) ==
    IF t.state # "Paused" \/ ~t.settings THEN t
    ELSE StartMicrophone(SetState([t EXCEPT !.speech = IF t.speech = "Paused" THEN "Listening"
                                                        ELSE t.speech], "Listening"))

TogglePause(t) ==
    IF t.state = "Paused" THEN Resume(t)
    ELSE IF t.mic = "Pausing" THEN StartMicrophone(t)
    ELSE Pause(t)

ReplaceSelection(t) ==
    IF t.state # "Reviewing" \/ ~t.settings THEN t
    ELSE ReplaceWithRevision(t)

\* The recording goes through the speech providers again, its microphone long
\* off, as a session that has just stopped.
TranscribeAgain(t, providersOk) ==
    IF ~(t.state = "Error" \/ (t.state = "Idle" /\ t.timer)) \/ ~t.rec THEN t
    ELSE LET a == [t EXCEPT !.timer = FALSE, !.settings = TRUE, !.targetSel = t.recSel,
                            !.words = FALSE, !.chain = "Idle", !.run = t.recRun,
                            !.cancelled = t.cancelled \ {t.recRun}]
             b == SetState(a, "Stopping")
         IN IF providersOk THEN [b EXCEPT !.speech = "Finishing"] ELSE FailSession(b)

\* keepsText: History has the words of a delivery that failed; otherwise the
\* recording is saved. missing: some of what was said isn't in the words.
FinishDelivery(t, ok, keepsText, missing) ==
    IF t.unanswered > 1
    THEN [t EXCEPT !.unanswered = t.unanswered - 1]
    ELSE LET a == [t EXCEPT !.unanswered = 0, !.awaiting = FALSE]
         IN IF ~t.awaiting
            THEN a
            ELSE LET b == ForgetSession(a)
                 IN IF ok /\ missing
                    THEN [SaveRecording(b) EXCEPT !.emitted = b.emitted \cup {t.awaitRun}, !.timer = TRUE]
                    ELSE IF ok
                    THEN [b EXCEPT !.emitted = b.emitted \cup {t.awaitRun}, !.timer = TRUE,
                                         !.rec = FALSE, !.kept = b.kept \ {b.recRun}]
                    ELSE LET k == SaveRecording(b)
                         IN SetState(IF keepsText /\ ~missing THEN DropRecording(k) ELSE k, "Error")

-----------------------------------------------------------------------------
(* Steps                                                                   *)

UserStep ==
    \/ s' = Toggle(s)
    \/ s' = StopListening(s)
    \/ s' = TogglePause(s)
    \/ s' = Cancel(s)
    \/ s' = CancelForShutdown(s)
    \/ \E providersOk \in BOOLEAN : s' = TranscribeAgain(s, providersOk)
    \/ /\ Cardinality(s.replaces) < 2
       /\ s' = ReplaceSelection(s)

PopupPaints(g) ==
    \E providersOk \in BOOLEAN :
        s' = PopupPresented([s EXCEPT !.popups = s.popups \ {g}], g, providersOk)

PopupWaitEnds ==
    /\ s.popupWait
    /\ \E providersOk \in BOOLEAN : s' = Look(s, providersOk)

CaptureAnswers(g) ==
    \E sel, secure, providersOk \in BOOLEAN :
        LET a == [s EXCEPT !.captures = s.captures \ {g}]
        IN s' = IF g = a.gen THEN ContinueStartup(BeginRecording(a, sel, secure), sel, providersOk) ELSE a

ReplaceAnswers(x) ==
    LET a == [s EXCEPT !.replaces = s.replaces \ {x}]
    IN s' = IF x.fresh THEN DeliverRevision(a) ELSE a

\* Matching Gemini or Astra models can skip a separate cleanup pass.
\* A selection needs that pass. Disabled cleanup also skips it, in which
\* case BeginRefinement fails the selection edit.
SpeechStep ==
    \E skip \in BOOLEAN :
        \/ /\ s.speech # "Idle"
           /\ s' = [s EXCEPT !.words = ~s.words, !.heard = TRUE]
        \* The stop tries every provider once more, so none ends it before then.
        \/ /\ s.speech \notin {"Idle", "Stopping"}
           /\ s' = SpeechChainExhausted(s, skip)
        \/ /\ s.speech = "Finishing"
           /\ LET a == [s EXCEPT !.speech = "Idle"] IN s' = BeginRefinement(a, skip)

AudioStep ==
    \/ /\ s.dev = "starting"
       /\ s' = MicrophoneStarted([s EXCEPT !.dev = "on"])
    \/ /\ s.dev \in {"starting", "on"}
       /\ \E again \in BOOLEAN : s' = MicrophoneFailed([s EXCEPT !.dev = "off"], again)
    \/ /\ s.restart
       /\ LET a == [s EXCEPT !.restart = FALSE]
          IN s' = IF a.state = "Listening" /\ a.mic = "Off" THEN StartMicrophone(a) ELSE a
    \/ /\ s.dev = "stopping"
       /\ s' = MicrophoneStopped([s EXCEPT !.dev = "off"])
    \/ /\ s.dev = "on" /\ s.state = "Listening"
       /\ s' = [s EXCEPT !.heard = TRUE]

ChainCompletes ==
    /\ s.chain = "Refining"
    /\ \E refined, reviewOn \in BOOLEAN :
        LET a == [s EXCEPT !.chain = "Idle"]
        IN s' = IF ActiveStep(s) THEN FinishRefinement(a, refined, reviewOn) ELSE a

ChainStep ==
    \/ /\ s.chain = "Walking"
       /\ \/ s' = EnterRefining(s)
          \/ s' = [EnterRefining(s) EXCEPT !.chain = "Refining"]
          \/ LET a == [s EXCEPT !.chain = "Idle"]
             IN s' = IF a.targetSel THEN FailSelectionEdit(a) ELSE DeliverFinal(a, a.run)
    \/ ChainCompletes
    \* A refiner fails and the chain walks on to the next.
    \/ /\ s.chain = "Refining"
       /\ ActiveStep(s)
       /\ s' = [s EXCEPT !.chain = "Walking"]

DeliveryStep ==
    \/ /\ s.unanswered > 0
       /\ \E ok, keepsText, missing \in BOOLEAN : s' = FinishDelivery(s, ok, keepsText, missing)
    \/ /\ s.timer
       /\ LET a == DropRecording([s EXCEPT !.timer = FALSE])
          IN s' = IF a.state = "Delivering" THEN SetState(a, "Idle") ELSE a

Next ==
    \/ UserStep
    \/ \E g \in s.popups : PopupPaints(g)
    \/ PopupWaitEnds
    \/ \E g \in s.captures : CaptureAnswers(g)
    \/ \E x \in s.replaces : ReplaceAnswers(x)
    \/ SpeechStep
    \/ AudioStep
    \/ ChainStep
    \/ DeliveryStep

Spec == Init /\ [][Next]_s

\* Sessions, revisions and deliveries in flight stay few enough to check
\* every interleaving.
Bounds == s.gen <= MaxGen /\ s.revision <= MaxRevision /\ s.unanswered <= 2

-----------------------------------------------------------------------------
(* Properties                                                              *)

IdleOrErrorReleasesResources ==
    s.state \in {"Idle", "Error"} =>
        /\ s.mic = "Off" /\ s.dev = "off"
        /\ ~s.micHeld
        /\ ~s.muffled
        /\ ~s.mediaPaused

\* m_microphone always says what the AudioInput is doing, and
\* microphoneChanged has announced whether the session holds it.
MicrophoneMirrorsInput ==
    /\ s.micHeld = Held(s)
    /\ CASE s.mic = "Off" -> s.dev = "off"
         [] s.mic = "Starting" -> s.dev = "starting"
         [] s.mic = "On" -> s.dev = "on"
         [] OTHER -> s.dev = "stopping"

ReviewConsistent ==
    /\ s.followingUp => s.reviewUp
    /\ s.state = "Reviewing" => s.reviewUp /\ ~s.followingUp

\* The Target is looked for only while a start waits for it, so what finds it
\* need not check.
TargetSoughtOnlyWhileStarting ==
    s.popupWait \/ s.gen \in s.captures => s.state = "Starting" /\ s.settings

\* Only the words under way await an answer.
AwaitsOnlyWhileDelivering ==
    s.awaiting => s.state = "Delivering" /\ s.unanswered > 0 /\ ~s.timer

\* No path reads m_sessionSettings after it was reset.
SettingsPresentWhenRead == ~s.badDeref

\* The popup offers to try again only what History has too.
ErrorIsSaved == s.state = "Error" /\ s.rec => Saved(s)

\* What was said is let go of only once its words are out, History has it, or
\* the person cancelled it and let that stand. Quitting is no cancel, but of an
\* edit under review, which has its words.
SaidIsNeverLost ==
    [][s.rec /\ s.heard /\ ~s'.rec =>
         \/ s.recRun \in s'.kept
         \/ s.awaiting /\ s.awaitRun \in s'.emitted
         \/ s.recRun \in s'.cancelled /\ (s.reviewUp \/ s.state = "Idle" \/ s' # CancelForShutdown(s))]_s

\* A run that was cancelled, discarded or shut down never asks for a
\* delivery, never shows Delivering, and its delivery already under way is
\* never reported delivered.
CancelNeverDelivers ==
    [][/\ s'.unanswered > s.unanswered => s'.awaitRun \notin s'.cancelled
       /\ s'.state = "Delivering" /\ s.state # "Delivering" => s'.awaitRun \notin s'.cancelled
       /\ s'.emitted # s.emitted => s.awaitRun \notin s.cancelled]_s

\* An answer that carries an older generation than the session's changes
\* nothing but its own bookkeeping.
StaleCallbackIgnored ==
    [][/\ \A g \in s.popups :
            PopupPaints(g) /\ g < s.gen => s' = [s EXCEPT !.popups = s.popups \ {g}]
       /\ \A g \in s.captures :
            CaptureAnswers(g) /\ g < s.gen => s' = [s EXCEPT !.captures = s.captures \ {g}]
       /\ ChainCompletes /\ s.chainGen < s.gen => s' = [s EXCEPT !.chain = "Idle"]]_s

\* The review as it was, with nothing of the follow-up left running.
Recovered(t, u) ==
    /\ u.state = "Reviewing" /\ u.reviewUp
    /\ u.revision = t.revision /\ u.reviewRun = t.reviewRun
    /\ u.settings /\ u.targetSel
    /\ u.mic = "Off" /\ u.dev = "off" /\ ~u.micHeld
    /\ ~u.muffled /\ ~u.mediaPaused
    /\ u.speech = "Idle" /\ u.chain = "Idle"

\* A follow-up ends by revising the edit, by quitting, or back at the
\* review it was dictated for.
FollowUpRecovery ==
    [][s.followingUp /\ ~s'.followingUp =>
         \/ s'.revision = s.revision + 1
         \/ s' = CancelForShutdown(s)
         \/ Recovered(s, s')]_s

=============================================================================
