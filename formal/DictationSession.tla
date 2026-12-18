------------------------------ MODULE DictationSession ------------------------------
(***************************************************************************)
(* DictationSession's state machine (src/dictation/DictationSession.cpp):  *)
(* DictationState, the Microphone sub-state and the AudioInput under it,   *)
(* m_microphoneHeld, the audio muffler and paused media, EditReview with   *)
(* follow-up dictation, m_generation, and the delivery it hands to         *)
(* TextDelivery.                                                           *)
(*                                                                         *)
(* The session is one record, s. Each C++ method is an operator from       *)
(* record to record, so a handler reads as the code does: what it calls,   *)
(* in order. Each step is one entry point: a user command (toggle,         *)
(* stopListening, togglePause, cancel, cancelForShutdown,                  *)
(* replaceSelection) or one callback (popup painted or its fallback timer, *)
(* target captured, AudioInput, DictationSpeech, RefinementChain, the      *)
(* delivery's answer, the completion timer, Replace's selection check).    *)
(*                                                                         *)
(* Left out: handlers of the session's own signals that re-enter it (the   *)
(* m_step checks after an emit). Each entry point runs to completion.      *)
(*                                                                         *)
(* Collaborators are abstract:                                             *)
(*  - AudioInput keeps the contract in DictationPorts.h: start() replaces  *)
(*    any capture silently, stop() while starting drops the start and      *)
(*    stopped() follows, abort() says nothing more.                        *)
(*  - DictationSpeech moves through its phases; cancel() silences it.      *)
(*    readyToListen only comes while it starts, ended() only after         *)
(*    stop() and proceed().                                                *)
(*  - RefinementChain: begin() and cancel() silence it, and a refiner's    *)
(*    answer counts only while the session's activeStep is non-zero.       *)
(*  - The provider choices (target has a selection, providers selectable,  *)
(*    refinement skipped, review turned on, outcomes) are free.            *)
(***************************************************************************)
EXTENDS Naturals, FiniteSets

CONSTANTS MaxGen, MaxRevision

States == {"Idle", "Starting", "Listening", "Paused", "Stopping", "Refining",
           "Reviewing", "Delivering", "Error"}
Mics == {"Off", "Starting", "On", "Pausing", "Stopping"}
Devices == {"off", "starting", "on", "stopping"}
SpeechPhases == {"Idle", "Preparing", "MicStarting", "Listening", "Paused",
                 "Stopping", "Finishing"}
ChainPhases == {"Idle", "Walking", "Refining"}

VARIABLE s

\* Fields, by the member they stand for:
\*   state m_state; mic m_microphone; micHeld m_microphoneHeld;
\*   muffled the AudioMuffler; mediaPaused the MediaController;
\*   dev the AudioInput; gen m_generation;
\*   contGen m_continuedStartupGeneration; settings m_sessionSettings set;
\*   speech DictationSpeech's phase; words the transcript is not empty;
\*   chain RefinementChain; chainGen the generation it was run for;
\*   refGen m_refinementGeneration; targetSel m_target has a selection;
\*   editsSel m_transcriptPipeline.editsSelection;
\*   reviewUp / followingUp EditReview; revision counts its revisions;
\*   unanswered m_unansweredDeliveries;
\*   awaitFresh m_awaitedDelivery.step is still m_step;
\*   timer m_completionTimer is active;
\*   popups the popup-painted answers and fallback timers still to come;
\*   captures TargetProvider::capture answers still to come;
\*   replaces Replace's selection checks still to come.
\* History, read only by the properties:
\*   run the generation the session started with (startSession);
\*   reviewRun the run whose edit is under review;
\*   awaitRun the run whose words the awaited delivery carries;
\*   cancelled runs a cancel, discard or shutdown threw away;
\*   emitted runs reported delivered (transcriptDelivered);
\*   badDeref an empty m_sessionSettings was dereferenced.

Init ==
    s = [state |-> "Idle", mic |-> "Off", micHeld |-> FALSE, muffled |-> FALSE,
         mediaPaused |-> FALSE, dev |-> "off", gen |-> 0, contGen |-> 0,
         settings |-> FALSE, speech |-> "Idle", words |-> FALSE,
         chain |-> "Idle", chainGen |-> 0, refGen |-> 0, targetSel |-> FALSE,
         editsSel |-> FALSE, reviewUp |-> FALSE, followingUp |-> FALSE,
         revision |-> 0, unanswered |-> 0, awaitFresh |-> FALSE, timer |-> FALSE,
         popups |-> {}, captures |-> {}, replaces |-> {},
         run |-> 0, reviewRun |-> 0, awaitRun |-> 0, cancelled |-> {},
         emitted |-> {}, badDeref |-> FALSE]

Gens == 0..MaxGen + 1

TypeOK ==
    /\ s.state \in States
    /\ s.mic \in Mics
    /\ s.dev \in Devices
    /\ s.speech \in SpeechPhases
    /\ s.chain \in ChainPhases
    /\ s.gen \in Gens /\ s.contGen \in Gens /\ s.refGen \in Gens
    /\ s.chainGen \in Gens
    /\ s.popups \subseteq [g : Gens, k : {1, 2}]
    /\ s.captures \subseteq [g : Gens, fresh : BOOLEAN]
    /\ s.replaces \subseteq [n : {1, 2}, fresh : BOOLEAN]
    /\ s.unanswered \in 0..3
    /\ s.cancelled \subseteq Gens /\ s.emitted \subseteq Gens

-----------------------------------------------------------------------------
(* Small pieces                                                            *)

\* Every setState() bumps m_step: what waits on the old step is stale.
Tick(t) ==
    [t EXCEPT !.captures = {[c EXCEPT !.fresh = FALSE] : c \in t.captures},
              !.replaces = {[x EXCEPT !.fresh = FALSE] : x \in t.replaces},
              !.awaitFresh = FALSE]

Held(t) == t.mic # "Off" \/ t.state \in {"Starting", "Listening"}

UpdateMicrophoneHeld(t) == [t EXCEPT !.micHeld = Held(t)]

\* setState without the follow-up's way back to its review.
SetStatePlain(t, st) == UpdateMicrophoneHeld([Tick(t) EXCEPT !.state = st])

EnterReview(t) == SetStatePlain(t, "Reviewing")

\* The revision under review comes back: its Target, settings and pipeline.
ReturnToReview(t) ==
    EnterReview([t EXCEPT !.followingUp = FALSE, !.refGen = 0, !.settings = TRUE,
                          !.targetSel = TRUE, !.editsSel = TRUE])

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

ForgetSession(t) == [t EXCEPT !.settings = FALSE, !.targetSel = FALSE, !.editsSel = FALSE]

\* Every completion still to come goes stale; nothing is delivered.
Discard(t) ==
    LET d == ForgetSession(
               [SpeechCancel(AbortMicrophone([t EXCEPT !.gen = t.gen + 1]))
                EXCEPT !.chain = "Idle", !.refGen = 0, !.timer = FALSE])
    IN RestoreOtherAudio(d)

\* m_refinementChain->run's activeStep: a refiner's answer counts only while
\* this is true.
ActiveStep(t) == t.state = "Refining" /\ t.refGen = t.gen

-----------------------------------------------------------------------------
(* Failing, delivering, reviewing                                          *)

FailSession(t) ==
    LET a == AbortMicrophone(t)
        b == IF a.state # "Refining" THEN ReleaseRefiner(a) ELSE a
    IN SetState(RestoreOtherAudio([b EXCEPT !.settings = FALSE]), "Error")

FailSelectionEdit(t) ==
    FailSession([t EXCEPT !.refGen = 0, !.targetSel = FALSE, !.editsSel = FALSE])

\* content is the run whose words go out.
DeliverFinal(t, content) ==
    IF ~t.settings
    THEN FailSession(t)
    ELSE LET d == SetState([t EXCEPT !.refGen = 0], "Delivering")
         IN [d EXCEPT !.awaitFresh = TRUE, !.awaitRun = content,
                      !.unanswered = d.unanswered + 1]

\* reviseSelectionEdit reads *m_sessionSettings.
Revise(t) ==
    [t EXCEPT !.revision = t.revision + 1, !.reviewUp = TRUE, !.followingUp = FALSE,
              !.reviewRun = t.run, !.badDeref = t.badDeref \/ ~t.settings]

\* checkSelectionUnchanged asks the Target; its answer comes later.
ReplaceWithRevision(t) ==
    [t EXCEPT !.replaces =
        t.replaces \cup {[n |-> IF \E x \in t.replaces : x.n = 1 THEN 2 ELSE 1,
                          fresh |-> TRUE]}]

DeliverRevision(t) ==
    DeliverFinal([t EXCEPT !.reviewUp = FALSE, !.followingUp = FALSE], t.reviewRun)

FinishRefinement(t, refined, reviewOn) ==
    IF refined /\ t.editsSel /\ reviewOn
    THEN EnterReview([Revise(t) EXCEPT !.refGen = 0])
    ELSE IF refined /\ t.followingUp
    THEN ReplaceWithRevision(SetState([Revise(t) EXCEPT !.refGen = 0], "Reviewing"))
    ELSE IF refined
    THEN DeliverFinal(t, t.run)
    ELSE IF t.editsSel
    THEN FailSelectionEdit(t)
    ELSE DeliverFinal(t, t.run)

EnterRefining(t) ==
    IF t.state = "Refining" THEN t
    ELSE SetState([t EXCEPT !.refGen = t.gen], "Refining")

\* skip: refinement is off, speech already cleaned up, or bindings alone do.
BeginRefinement(t, g, skip) ==
    IF g # t.gen \/ t.state # "Stopping" THEN t
    ELSE IF ~t.words \/ ~t.settings THEN FailSession(t)
    ELSE LET p == [t EXCEPT !.editsSel = t.targetSel \/ t.followingUp]
         IN IF skip
            THEN IF p.editsSel THEN FailSelectionEdit(ReleaseRefiner(p))
                 ELSE DeliverFinal(ReleaseRefiner(p), p.run)
            ELSE [p EXCEPT !.chain = "Walking", !.chainGen = p.gen]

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
            ELSE SetState([a EXCEPT !.speech = IF a.speech = "MicStarting" THEN "Listening"
                                               ELSE a.speech,
                                    !.muffled = a.muffled \/ a.settings], "Listening")

-----------------------------------------------------------------------------
(* stopListening, cancel                                                   *)

CancelFollowUp(t) ==
    LET d == Discard([t EXCEPT !.cancelled = t.cancelled \cup {t.run}])
    IN ReturnToReview(d)

StopListening(t) ==
    IF t.followingUp /\ t.state \in {"Starting", "Refining"}
    THEN CancelFollowUp(t)
    ELSE IF t.state = "Error"
    THEN SetState([t EXCEPT !.gen = t.gen + 1], "Idle")
    ELSE IF t.state = "Refining"
    THEN LET a == [t EXCEPT !.refGen = 0, !.chain = "Idle"]
         IN IF a.editsSel THEN SetState(ForgetSession(a), "Idle")
            ELSE DeliverFinal(a, a.run)
    ELSE IF t.state = "Paused"
    THEN SpeechProceed(RestoreOtherAudio(SetState(SpeechStop(t), "Stopping")))
    ELSE IF t.state = "Starting"
    THEN SetState(Discard([t EXCEPT !.cancelled = t.cancelled \cup {t.run}]), "Idle")
    ELSE IF t.state # "Listening"
    THEN t
    ELSE StopMicrophone(SetState(SpeechStop(t), "Stopping"), "Stopping")

Cancel(t) ==
    IF t.state \in {"Idle", "Delivering"} THEN t
    ELSE IF t.state = "Error" THEN StopListening(t)
    ELSE IF t.state = "Reviewing"
    THEN SetState(Discard([t EXCEPT !.reviewUp = FALSE, !.followingUp = FALSE,
                                    !.cancelled = t.cancelled \cup {t.run, t.reviewRun}]),
                  "Idle")
    ELSE IF t.followingUp
    THEN CancelFollowUp(t)
    ELSE SetState(Discard([t EXCEPT !.cancelled = t.cancelled \cup {t.run}]), "Idle")

CancelForShutdown(t) ==
    IF t.state = "Idle" THEN t
    ELSE SetState(Discard(
            [t EXCEPT !.reviewUp = FALSE, !.followingUp = FALSE,
                      !.cancelled = t.cancelled \cup {t.run}
                                    \cup (IF t.reviewUp THEN {t.reviewRun} ELSE {})
                                    \cup (IF t.state = "Delivering" THEN {t.awaitRun} ELSE {})]),
         "Idle")

-----------------------------------------------------------------------------
(* Speech failures                                                         *)

EndSpeechAfterFailure(t, skip) ==
    LET hearing == t.state \in {"Listening", "Paused"}
    IN IF t.words /\ (hearing \/ t.state = "Stopping")
       THEN IF hearing
            THEN LET a == RestoreOtherAudio(
                            SetState(AbortMicrophone(SpeechCancel(t)), "Stopping"))
                 IN BeginRefinement(a, a.gen, skip)
            ELSE LET a == IF t.mic # "Off" THEN RestoreOtherAudio(AbortMicrophone(t)) ELSE t
                 IN BeginRefinement(a, a.gen, skip)
       ELSE FailSession(SpeechCancel(t))

SpeechChainExhausted(t, skip) ==
    IF t.state # "Starting" THEN EndSpeechAfterFailure(t, skip)
    ELSE FailSession(t)

MicrophoneFailed(t, heard) ==
    LET was == t.mic
        a == [t EXCEPT !.mic = "Off"]
    IN IF was = "Off" THEN t
       ELSE IF a.state = "Starting" THEN FailSession(SpeechCancel(a))
       ELSE IF was = "Starting" THEN StopListening(a)
       ELSE IF a.words \/ heard THEN StopListening(a)
       ELSE FailSession(SpeechCancel(a))

-----------------------------------------------------------------------------
(* Starting                                                                *)

\* providersOk: selectProviders found the speech provider and the Spoken
\* Language; otherwise the start fails.
ContinueStartupWithTarget(t, sel, providersOk) ==
    LET a == [t EXCEPT !.targetSel = sel]
    IN IF ~providersOk THEN FailSession(a)
       ELSE [a EXCEPT !.mediaPaused = TRUE, !.speech = "Preparing"]

ContinueStartupAfterPopup(t, g, providersOk) ==
    IF g # t.gen \/ g = t.contGen \/ t.state # "Starting" \/ ~t.settings
    THEN t
    ELSE LET a == [t EXCEPT !.contGen = g]
         IN IF a.followingUp
            \* A follow-up edits the review's selection: no new capture.
            THEN ContinueStartupWithTarget(a, TRUE, providersOk)
            ELSE [a EXCEPT !.captures = a.captures \cup {[g |-> g, fresh |-> TRUE]}]

StartSessionBody(t) ==
    LET followUp == t.state = "Reviewing" /\ t.followingUp
        showingReceipt == t.state = "Delivering" /\ t.timer
    IN IF t.state \notin {"Idle", "Error"} /\ ~followUp /\ ~showingReceipt
       THEN t
       ELSE LET g == t.gen + 1
                a == [t EXCEPT !.timer = FALSE, !.gen = g, !.speech = "Idle",
                               !.settings = TRUE, !.targetSel = FALSE, !.chain = "Idle",
                               !.words = FALSE, !.run = g]
                b == SetState(a, "Starting")
            IN [b EXCEPT !.popups = b.popups \cup {[g |-> g, k |-> 1], [g |-> g, k |-> 2]}]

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

FinishDelivery(t, ok) ==
    IF t.unanswered > 1
    THEN [t EXCEPT !.unanswered = t.unanswered - 1]
    ELSE LET a == [t EXCEPT !.unanswered = 0, !.awaitFresh = FALSE]
         IN IF ~t.awaitFresh
            THEN a
            ELSE LET b == [a EXCEPT !.settings = FALSE, !.targetSel = FALSE,
                                    !.badDeref = a.badDeref \/ (ok /\ ~a.settings)]
                 IN IF ok THEN [b EXCEPT !.emitted = b.emitted \cup {t.awaitRun}, !.timer = TRUE]
                    ELSE SetState(b, "Error")

-----------------------------------------------------------------------------
(* Steps                                                                   *)

UserStep ==
    \/ s' = Toggle(s)
    \/ s' = StopListening(s)
    \/ s' = TogglePause(s)
    \/ s' = Cancel(s)
    \/ s' = CancelForShutdown(s)
    \/ /\ Cardinality(s.replaces) < 2
       /\ s' = ReplaceSelection(s)

PopupFires(p) ==
    \E providersOk \in BOOLEAN :
        s' = ContinueStartupAfterPopup([s EXCEPT !.popups = s.popups \ {p}], p.g, providersOk)

CaptureAnswers(c) ==
    \E sel, providersOk \in BOOLEAN :
        LET a == [s EXCEPT !.captures = s.captures \ {c}]
        IN s' = IF c.g = a.gen /\ c.fresh THEN ContinueStartupWithTarget(a, sel, providersOk)
                ELSE a

ReplaceAnswers(x) ==
    LET a == [s EXCEPT !.replaces = s.replaces \ {x}]
    IN s' = IF x.fresh THEN DeliverRevision(a) ELSE a

SpeechStep ==
    \E skip \in BOOLEAN :
        \/ /\ s.speech = "Preparing"
           /\ \/ s' = StartMicrophone([s EXCEPT !.speech = "MicStarting"])
              \/ s' = SpeechChainExhausted([s EXCEPT !.speech = "Idle"], skip)
        \/ /\ s.speech \in {"MicStarting", "Listening", "Paused", "Stopping", "Finishing"}
           /\ \/ /\ ~s.words
                 /\ s' = [s EXCEPT !.words = TRUE]
              \/ s' = EndSpeechAfterFailure([s EXCEPT !.speech = "Idle"], skip)
        \/ /\ s.speech = "Finishing"
           /\ LET a == [s EXCEPT !.speech = "Idle"] IN s' = BeginRefinement(a, a.gen, skip)

AudioStep ==
    \/ /\ s.dev = "starting"
       /\ s' = MicrophoneStarted([s EXCEPT !.dev = "on"])
    \/ /\ s.dev \in {"starting", "on"}
       /\ \E heard \in BOOLEAN : s' = MicrophoneFailed([s EXCEPT !.dev = "off"], heard)
    \/ /\ s.dev = "stopping"
       /\ s' = MicrophoneStopped([s EXCEPT !.dev = "off"])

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
             IN s' = IF a.editsSel THEN FailSelectionEdit(a) ELSE DeliverFinal(a, a.run)
    \/ ChainCompletes
    \* A refiner fails and the chain walks on to the next.
    \/ /\ s.chain = "Refining"
       /\ ActiveStep(s)
       /\ s' = [s EXCEPT !.chain = "Walking"]

DeliveryStep ==
    \/ /\ s.unanswered > 0
       /\ \E ok \in BOOLEAN : s' = FinishDelivery(s, ok)
    \/ /\ s.timer
       /\ LET a == [s EXCEPT !.timer = FALSE]
          IN s' = IF a.state = "Delivering" THEN SetState(a, "Idle") ELSE a

Next ==
    \/ UserStep
    \/ \E p \in s.popups : PopupFires(p)
    \/ \E c \in s.captures : CaptureAnswers(c)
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

\* No path reads m_sessionSettings after it was reset.
SettingsPresentWhenRead == ~s.badDeref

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
    [][/\ \A p \in s.popups :
            PopupFires(p) /\ p.g < s.gen => s' = [s EXCEPT !.popups = s.popups \ {p}]
       /\ \A c \in s.captures :
            CaptureAnswers(c) /\ c.g < s.gen => s' = [s EXCEPT !.captures = s.captures \ {c}]
       /\ ChainCompletes /\ s.chainGen < s.gen => s' = [s EXCEPT !.chain = "Idle"]]_s

\* The review as it was, with nothing of the follow-up left running.
Recovered(t, u) ==
    /\ u.state = "Reviewing" /\ u.reviewUp
    /\ u.revision = t.revision /\ u.reviewRun = t.reviewRun
    /\ u.settings /\ u.targetSel /\ u.editsSel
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
