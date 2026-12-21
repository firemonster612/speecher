---------------------------- MODULE TextDeliveryClipboard ----------------------------
(***************************************************************************)
(* How deliveries borrow the clipboard: TextDelivery::Run (src/output/     *)
(* TextDelivery.cpp), its PreviousClipboard, the process-wide              *)
(* ClipboardTurns queue, and the restore of ClipboardDelivery /            *)
(* WlClipboardDelivery.                                                    *)
(*                                                                         *)
(* Runs are deliveries of different TextDelivery objects. The app has two  *)
(* (the dictation session's and Paste Again's), so two runs can hold or    *)
(* wait for the clipboard at once. Each run takes one request from its     *)
(* plan to its answer and is then destroyed, as Run is.                    *)
(*                                                                         *)
(* Every helper answer (focus check, insertion, wl-paste, wl-clipboard     *)
(* helper, paste backend, verification, the 500 ms grace timer) is its own *)
(* step, so any of them can interleave with the other run, the user        *)
(* copying, or the answer deadline. Code that C++ runs synchronously is    *)
(* sometimes split into more than one step here; that only adds            *)
(* interleavings, so a safety property checked here holds for the code.    *)
(*                                                                         *)
(* Clipboard contents: "U0" is what the user had copied before any run,    *)
(* "U1" a copy the user makes at some point, and a run id the words that   *)
(* run copied.                                                             *)
(***************************************************************************)
EXTENDS Naturals, Sequences, FiniteSets

CONSTANTS Runs, NONE

ASSUME NONE \notin Runs

Contents == {"U0", "U1"} \cup Runs

\* DeliverySteps of the plan choosePlan settled on.
Plans == [insert : BOOLEAN, press : BOOLEAN, keep : BOOLEAN]

\* Where a run is. "done" is answered (finish), "dropped" is stopped by the
\* answer deadline or ~TextDelivery before it answered. Either waits for
\* deleteLater, which is Destroy.
Pcs == {"focus", "copy", "verifyInsert", "waitTurn", "capture", "gate",
        "backend", "verifyPaste", "grace", "restoreCheck", "restoreWrite",
        "done", "dropped"}

VARIABLES
    clip,          \* the system clipboard
    userCopied,    \* the user made the copy "U1"
    pc,
    plan,
    focused,       \* m_targetFocused
    afterCopy,     \* the step copy() goes on to
    alive,         \* the Run object exists (QPointer<Run> not null)
    turnTaken,     \* ClipboardTurns::taken
    waiting,       \* ClipboardTurns::waiting, by run
    handoff,       \* the queued invocation giveClipboardTurn posted, or NONE
    hasTurn,       \* PreviousClipboard::m_hasTurn
    saved,         \* PreviousClipboard::m_saved
    snapshot,      \* PreviousClipboard::m_snapshot
    copied,        \* Run::m_copied
    ownCopy,       \* copy tracked through the last pending restore write
    \* History, read only by the properties.
    captureOk,     \* capture answered ok
    restorable,    \* canRestore(snapshot) answered true
    wrote,         \* the run's words reached the clipboard
    inserted,      \* the Target accepted a direct insertion
    pressed,       \* the paste backend was asked to press the keys
    partial,       \* keys may have gone out before a failure: words stay copied
    restoreFailed, \* the previous clipboard could not be put back
    aborted,       \* stopped after its words reached the clipboard
    pendingAtCopy, \* runs already writing a restore when the user copied
    clobbered      \* runs whose restore overwrote the user's copy

vars == <<clip, userCopied, pc, plan, focused, afterCopy, alive, turnTaken,
          waiting, handoff, hasTurn, saved, snapshot, copied, ownCopy,
          captureOk, restorable, wrote, inserted, pressed, partial,
          restoreFailed, aborted, pendingAtCopy, clobbered>>

turnVars == <<turnTaken, waiting, handoff>>
historyVars == <<captureOk, restorable, wrote, inserted, pressed, partial,
                 restoreFailed, aborted, pendingAtCopy, clobbered>>

Running(r) == pc[r] \notin {"done", "dropped"}

TypeOK ==
    /\ clip \in Contents
    /\ userCopied \in BOOLEAN
    /\ pc \in [Runs -> Pcs]
    /\ plan \in [Runs -> Plans]
    /\ focused \in [Runs -> BOOLEAN]
    /\ afterCopy \in [Runs -> {"none", "insert", "pressCopied"}]
    /\ alive \in [Runs -> BOOLEAN]
    /\ turnTaken \in BOOLEAN
    /\ waiting \in Seq(Runs)
    /\ handoff \in Runs \cup {NONE}
    /\ hasTurn \in [Runs -> BOOLEAN]
    /\ saved \in [Runs -> BOOLEAN]
    /\ snapshot \in [Runs -> Contents]
    /\ copied \in [Runs -> BOOLEAN]
    /\ ownCopy \in [Runs -> BOOLEAN]
    /\ \A f \in {captureOk, restorable, wrote, inserted, pressed, partial,
                 restoreFailed, aborted} : f \in [Runs -> BOOLEAN]
    /\ pendingAtCopy \subseteq Runs
    /\ clobbered \subseteq Runs

Init ==
    /\ clip = "U0"
    /\ userCopied = FALSE
    /\ pc = [r \in Runs |-> "focus"]
    \* choosePlan settles each run's steps as it starts.
    /\ plan \in [Runs -> Plans]
    /\ focused = [r \in Runs |-> FALSE]
    /\ afterCopy = [r \in Runs |-> "none"]
    /\ alive = [r \in Runs |-> TRUE]
    /\ turnTaken = FALSE
    /\ waiting = <<>>
    /\ handoff = NONE
    /\ hasTurn = [r \in Runs |-> FALSE]
    /\ saved = [r \in Runs |-> FALSE]
    /\ snapshot = [r \in Runs |-> "U0"]
    /\ copied = [r \in Runs |-> FALSE]
    /\ ownCopy = [r \in Runs |-> FALSE]
    /\ captureOk = [r \in Runs |-> FALSE]
    /\ restorable = [r \in Runs |-> FALSE]
    /\ wrote = [r \in Runs |-> FALSE]
    /\ inserted = [r \in Runs |-> FALSE]
    /\ pressed = [r \in Runs |-> FALSE]
    /\ partial = [r \in Runs |-> FALSE]
    /\ restoreFailed = [r \in Runs |-> FALSE]
    /\ aborted = [r \in Runs |-> FALSE]
    /\ pendingAtCopy = {}
    /\ clobbered = {}

Goto(r, where) == pc' = [pc EXCEPT ![r] = where]

Set(f, r, v) == [f EXCEPT ![r] = v]

\* giveClipboardTurn: the turn is free, or the first waiter gets it on a
\* later turn of the event loop.
GiveTurn ==
    IF waiting = <<>>
    THEN /\ turnTaken' = FALSE
         /\ handoff' = NONE
         /\ waiting' = waiting
    ELSE /\ handoff' = Head(waiting)
         /\ waiting' = Tail(waiting)
         /\ turnTaken' = turnTaken

-----------------------------------------------------------------------------
(* The synchronous part of a run between two answers: insertOrPress, then  *)
(* press(), up to the next step that waits.                                *)

\* pressCopied: the words are on the clipboard, unless the copy failed; the
\* keys go out once preparePasteInFocus checked the focus.
PressCopiedNext(isCopied) == IF isCopied THEN "gate" ELSE "done"

\* press(): no Press step, focus moved, or no paste backend ends undelivered;
\* Keep presses what is already copied; otherwise the paste borrows the
\* clipboard, once it is this run's turn (takeClipboardTurn). Sets pc',
\* hasTurn' and the turn.
Press(r, isFocused, isCopied) ==
    IF ~plan[r].press \/ ~isFocused
    THEN /\ Goto(r, "done")
         /\ UNCHANGED <<turnVars, hasTurn>>
    ELSE \E backend \in BOOLEAN :
         IF ~backend
         THEN /\ Goto(r, "done")
              /\ UNCHANGED <<turnVars, hasTurn>>
         ELSE IF plan[r].keep
         THEN /\ Goto(r, PressCopiedNext(isCopied))
              /\ UNCHANGED <<turnVars, hasTurn>>
         ELSE IF turnTaken
         THEN /\ waiting' = Append(waiting, r)
              /\ Goto(r, "waitTurn")
              /\ UNCHANGED <<turnTaken, handoff, hasTurn>>
         ELSE /\ turnTaken' = TRUE
              /\ hasTurn' = Set(hasTurn, r, TRUE)
              /\ Goto(r, "capture")
              /\ UNCHANGED <<waiting, handoff>>

\* insertOrPress: a planned insertion goes straight into the app, where
\* canInsertText and insertText accept it, or reject it (unavailable
\* included) and the run goes on to press(). Sets pc', inserted', hasTurn'
\* and the turn.
InsertOrPress(r, isFocused, isCopied) ==
    \/ /\ plan[r].insert
       /\ Goto(r, "verifyInsert")
       /\ inserted' = Set(inserted, r, TRUE)
       /\ UNCHANGED <<turnVars, hasTurn>>
    \/ /\ inserted' = inserted
       /\ Press(r, isFocused, isCopied)

-----------------------------------------------------------------------------
(* focusChecked, copy, insertedDirectly                                    *)

\* With Keep on the words are copied first, and the clipboard is not
\* borrowed: nothing is saved and nothing goes back.
FocusChecked(r) ==
    /\ pc[r] = "focus"
    /\ \E f \in BOOLEAN :
        /\ focused' = Set(focused, r, f)
        /\ IF plan[r].keep
           THEN /\ Goto(r, "copy")
                /\ afterCopy' = Set(afterCopy, r, "insert")
                /\ UNCHANGED <<inserted, turnVars, hasTurn>>
           ELSE /\ InsertOrPress(r, f, copied[r])
                /\ afterCopy' = afterCopy
    /\ UNCHANGED <<clip, userCopied, plan, alive, saved, snapshot, copied, ownCopy>>
    /\ UNCHANGED <<captureOk, restorable, wrote, pressed, partial,
                   restoreFailed, aborted, pendingAtCopy, clobbered>>

\* ClipboardDelivery::copy answers. The wl-clipboard helper publishes the
\* words whether or not the run still waits, and the run then goes on
\* through whileRunning. A failed copy leaves the clipboard alone and
\* forgets the last copy (m_copiedParts.clear()).
CopyAnswered(r) ==
    /\ pc[r] = "copy"
    /\ \E ok \in BOOLEAN :
        /\ clip' = IF ok THEN r ELSE clip
        /\ copied' = Set(copied, r, ok)
        /\ ownCopy' = Set(ownCopy, r, ok)
        /\ wrote' = Set(wrote, r, wrote[r] \/ ok)
        /\ IF afterCopy[r] = "insert"
           THEN InsertOrPress(r, focused[r], ok)
           ELSE /\ Goto(r, PressCopiedNext(ok))
                /\ UNCHANGED <<inserted, turnVars, hasTurn>>
    /\ UNCHANGED <<userCopied, plan, focused, afterCopy, alive, saved, snapshot>>
    /\ UNCHANGED <<captureOk, restorable, pressed, partial, restoreFailed,
                   aborted, pendingAtCopy, clobbered>>

\* verifyInsertion answers verified or not. Either way an accepted insertion
\* ends the delivery: pressing the keys after it could put the words in
\* twice.
VerifyInsertion(r) ==
    /\ pc[r] = "verifyInsert"
    /\ \E verified \in BOOLEAN :
        Goto(r, "done") \* insertedDirectly(verified) answers; it never presses.
    /\ UNCHANGED <<clip, userCopied, plan, focused, afterCopy, alive, hasTurn,
                   saved, snapshot, copied, ownCopy>>
    /\ UNCHANGED turnVars /\ UNCHANGED historyVars

-----------------------------------------------------------------------------
(* PreviousClipboard::save, pressKeys                                      *)

\* The queued call giveClipboardTurn posted. Its context, the Run, may be
\* gone: the turn passes on. A run the deadline stopped but that is not yet
\* deleted still takes the turn; what it reads is dropped by whileRunning,
\* and its destructor gives the turn back.
HandOff ==
    /\ handoff # NONE
    /\ LET h == handoff IN
       IF alive[h]
       THEN /\ hasTurn' = Set(hasTurn, h, TRUE)
            /\ handoff' = NONE
            /\ pc' = IF pc[h] = "waitTurn" THEN Set(pc, h, "capture") ELSE pc
            /\ UNCHANGED <<turnTaken, waiting>>
       ELSE /\ GiveTurn
            /\ UNCHANGED <<hasTurn, pc>>
    /\ UNCHANGED <<clip, userCopied, plan, focused, afterCopy, alive, saved,
                   snapshot, copied, ownCopy>>
    /\ UNCHANGED historyVars

\* saveNow: canSnapshot and capture (wl-paste reads the clipboard as it is
\* now). Only a snapshot restore can put back whole is kept; anything else
\* ends the delivery before a word is copied.
Capture(r) ==
    /\ pc[r] = "capture"
    /\ \E ok \in BOOLEAN :
       \E canRestore \in (IF ok THEN BOOLEAN ELSE {FALSE}) :
       LET savedWhole == ok /\ canRestore IN
        /\ captureOk' = Set(captureOk, r, ok)
        /\ restorable' = Set(restorable, r, canRestore)
        /\ snapshot' = Set(snapshot, r, clip)
        /\ saved' = Set(saved, r, savedWhole)
        /\ IF savedWhole
           THEN /\ Goto(r, "copy")
                /\ afterCopy' = Set(afterCopy, r, "pressCopied")
           ELSE /\ Goto(r, "done")
                /\ afterCopy' = afterCopy
    /\ UNCHANGED <<clip, userCopied, plan, focused, alive, hasTurn, copied,
                   ownCopy>>
    /\ UNCHANGED turnVars
    /\ UNCHANGED <<wrote, inserted, pressed, partial, restoreFailed, aborted,
                   pendingAtCopy, clobbered>>

\* finishPressFailed: a borrowed clipboard goes back where no key can have
\* gone out; otherwise the words stay copied.
PressFailed(r, keysCleared, noInputSent) ==
    IF ~plan[r].keep /\ (~keysCleared \/ noInputSent)
    THEN /\ Goto(r, "restoreCheck")
         /\ partial' = partial
    ELSE /\ Goto(r, "done")
         /\ partial' = Set(partial, r, ~plan[r].keep)

\* preparePasteInFocus: focus moved off the Target, or it can't be readied.
\* No key went out.
FocusGate(r) ==
    /\ pc[r] = "gate"
    /\ \/ /\ Goto(r, "backend")
          /\ pressed' = Set(pressed, r, TRUE)
          /\ partial' = partial
       \/ /\ PressFailed(r, FALSE, FALSE)
          /\ pressed' = pressed
    /\ UNCHANGED <<clip, userCopied, plan, focused, afterCopy, alive, hasTurn,
                   saved, snapshot, copied, ownCopy>>
    /\ UNCHANGED turnVars
    /\ UNCHANGED <<captureOk, restorable, wrote, inserted, restoreFailed,
                   aborted, pendingAtCopy, clobbered>>

\* DeliveryBackend::deliver answers. "refused": the last-moment gate said no
\* or the backend failed before asking it; "ok": the keys went out;
\* "noInput": the gate cleared them but the backend knows none was sent;
\* "partialKeys": some may have gone. The macOS Paste menu uses the
\* same transitions: focus loss before AXPress is refused, success goes
\* to verifyPaste, and an unanswered AXPress may already have pasted.
Backend(r) ==
    /\ pc[r] = "backend"
    /\ \/ /\ Goto(r, "verifyPaste") /\ partial' = partial
       \/ PressFailed(r, FALSE, FALSE)
       \/ PressFailed(r, TRUE, TRUE)
       \/ PressFailed(r, TRUE, FALSE)
    /\ UNCHANGED <<clip, userCopied, plan, focused, afterCopy, alive, hasTurn,
                   saved, snapshot, copied, ownCopy>>
    /\ UNCHANGED turnVars
    /\ UNCHANGED <<captureOk, restorable, wrote, inserted, pressed,
                   restoreFailed, aborted, pendingAtCopy, clobbered>>

\* pasted / answerPaste: with Keep off the previous clipboard goes back, at
\* once for a verified paste, else after the grace period.
VerifyPaste(r) ==
    /\ pc[r] = "verifyPaste"
    /\ \E verified \in BOOLEAN :
        Goto(r, IF plan[r].keep THEN "done"
                ELSE IF verified THEN "restoreCheck" ELSE "grace")
    /\ UNCHANGED <<clip, userCopied, plan, focused, afterCopy, alive, hasTurn,
                   saved, snapshot, copied, ownCopy>>
    /\ UNCHANGED turnVars /\ UNCHANGED historyVars

GraceElapsed(r) ==
    /\ pc[r] = "grace"
    /\ Goto(r, "restoreCheck")
    /\ UNCHANGED <<clip, userCopied, plan, focused, afterCopy, alive, hasTurn,
                   saved, snapshot, copied, ownCopy>>
    /\ UNCHANGED turnVars /\ UNCHANGED historyVars

-----------------------------------------------------------------------------
(* PreviousClipboard::restore -> restorePreservingNewCopy                  *)

\* Nothing saved: nothing to put back. No copy remembered: reported
\* restored. Otherwise wl-paste reads the clipboard; a failed read leaves the
\* words up; another copy since ours is kept (keptNewerCopy); our own copy
\* still there is replaced by the snapshot. Wayland takes m_copiedParts
\* out of the object at the read. Track that copy through the helper write.
RestoreCheck(r) ==
    /\ pc[r] = "restoreCheck"
    /\ IF ~saved[r] \/ ~ownCopy[r]
       THEN /\ Goto(r, "done")
            /\ UNCHANGED <<ownCopy, restoreFailed>>
       ELSE \E ok \in BOOLEAN :
            IF ~ok
            THEN /\ Goto(r, "done")
                 /\ restoreFailed' = Set(restoreFailed, r, TRUE)
                 /\ ownCopy' = ownCopy
            ELSE /\ Goto(r, IF clip = r THEN "restoreWrite" ELSE "done")
                 /\ ownCopy' = Set(ownCopy, r, pc'[r] = "restoreWrite")
                 /\ restoreFailed' = restoreFailed
    /\ UNCHANGED <<clip, userCopied, plan, focused, afterCopy, alive, hasTurn,
                   saved, snapshot, copied>>
    /\ UNCHANGED turnVars
    /\ UNCHANGED <<captureOk, restorable, wrote, inserted, pressed, partial,
                   aborted, pendingAtCopy, clobbered>>

\* The helper publishes the snapshot, or fails and the words stay up.
RestoreWrite(r) ==
    /\ pc[r] = "restoreWrite"
    /\ \/ /\ clip' = snapshot[r]
          /\ clobbered' = IF clip = "U1" THEN clobbered \cup {r} ELSE clobbered
          /\ restoreFailed' = restoreFailed
       \/ /\ restoreFailed' = Set(restoreFailed, r, TRUE)
          /\ UNCHANGED <<clip, clobbered>>
    /\ Goto(r, "done")
    /\ ownCopy' = Set(ownCopy, r, FALSE)
    /\ UNCHANGED <<userCopied, plan, focused, afterCopy, alive, hasTurn, saved,
                   snapshot, copied>>
    /\ UNCHANGED turnVars
    /\ UNCHANGED <<captureOk, restorable, wrote, inserted, pressed, partial,
                   aborted, pendingAtCopy>>

-----------------------------------------------------------------------------
(* Run::stop and destruction                                               *)

\* The answer deadline or ~TextDelivery stops a run; whileRunning drops
\* every answer after. The deadline outlasts every clipboard helper's own
\* time limit, so it never lands while a copy or restore is being written.
Stop(r) ==
    /\ Running(r)
    /\ pc[r] \notin {"copy", "restoreWrite"}
    /\ Goto(r, "dropped")
    /\ aborted' = Set(aborted, r, wrote[r])
    /\ UNCHANGED <<clip, userCopied, plan, focused, afterCopy, alive, hasTurn,
                   saved, snapshot, copied, ownCopy>>
    /\ UNCHANGED turnVars
    /\ UNCHANGED <<captureOk, restorable, wrote, inserted, pressed, partial,
                   restoreFailed, pendingAtCopy, clobbered>>

\* deleteLater runs. ~PreviousClipboard gives the turn back.
Destroy(r) ==
    /\ alive[r]
    /\ ~Running(r)
    /\ alive' = Set(alive, r, FALSE)
    /\ hasTurn' = Set(hasTurn, r, FALSE)
    /\ IF hasTurn[r] THEN GiveTurn ELSE UNCHANGED turnVars
    /\ UNCHANGED <<clip, userCopied, pc, plan, focused, afterCopy, saved,
                   snapshot, copied, ownCopy>>
    /\ UNCHANGED historyVars

-----------------------------------------------------------------------------
(* The user copies something, at any moment.                               *)

UserCopies ==
    /\ ~userCopied
    /\ userCopied' = TRUE
    /\ clip' = "U1"
    /\ pendingAtCopy' = {r \in Runs : pc[r] = "restoreWrite" /\ ownCopy[r]}
    /\ UNCHANGED <<pc, plan, focused, afterCopy, alive, hasTurn, saved,
                   snapshot, copied, ownCopy>>
    /\ UNCHANGED turnVars
    /\ UNCHANGED <<captureOk, restorable, wrote, inserted, pressed, partial,
                   restoreFailed, aborted, clobbered>>

Finished == \A r \in Runs : ~alive[r]

\* Every run is gone and the turn is free: nothing is left to happen, which
\* is not a deadlock.
Terminated ==
    /\ Finished
    /\ handoff = NONE
    /\ UNCHANGED vars

Next ==
    \/ \E r \in Runs :
        \/ FocusChecked(r) \/ CopyAnswered(r) \/ VerifyInsertion(r)
        \/ Capture(r) \/ FocusGate(r) \/ Backend(r) \/ VerifyPaste(r)
        \/ GraceElapsed(r) \/ RestoreCheck(r) \/ RestoreWrite(r) \/ Stop(r) \/ Destroy(r)
    \/ HandOff
    \/ UserCopies
    \/ Terminated

Spec == Init /\ [][Next]_vars /\ WF_vars(Next)

-----------------------------------------------------------------------------
(* Properties                                                              *)

\* At most one run holds the clipboard; a taken turn always has a holder or
\* a handoff on its way to one, so it is never lost; every waiter is still
\* queued; and once every run is gone the turn is free.
ClipboardTurnExclusive ==
    /\ Cardinality({r \in Runs : hasTurn[r]}) <= 1
    /\ \A r \in Runs : hasTurn[r] => alive[r] /\ turnTaken
    /\ handoff # NONE => turnTaken /\ \A r \in Runs : ~hasTurn[r]
    /\ turnTaken => (\E r \in Runs : hasTurn[r]) \/ handoff # NONE
    /\ \A r \in Runs :
          pc[r] = "waitTurn" => handoff = r \/ \E i \in 1..Len(waiting) : waiting[i] = r
    /\ Finished /\ handoff = NONE => ~turnTaken /\ waiting = <<>>

\* Words replace the clipboard only when Keep asked for them to stay, or the
\* previous clipboard was saved whole first.
NoClipboardDataLoss ==
    \A r \in Runs :
        wrote[r] /\ ~plan[r].keep => captureOk[r] /\ restorable[r]

\* An accepted direct insertion, verified or not, never goes on to press the
\* paste keys.
NoDoublePaste ==
    \A r \in Runs : inserted[r] => ~pressed[r]

\* U1 is distinguishable from our words (see RESIDUALS.md for identical
\* text without a marker). A restore must preserve U1 if it was visible at
\* RestoreCheck. Wayland cannot check and write atomically, so only a write
\* already pending when the user copied may overwrite U1.
NoClobberUserNewCopy == clobbered \subseteq pendingAtCopy

\* Once every run is gone, the clipboard holds the user's own copy, unless a
\* run's words were meant to stay or could not be taken back: Keep, keys that
\* may have gone out, a failed restore, or a run stopped after it copied.
WordsNeverLingerUnexcused ==
    Finished =>
        clip \in {"U0", "U1"}
                 \cup {r \in Runs : plan[r].keep \/ partial[r]
                                    \/ restoreFailed[r] \/ aborted[r]}

\* Every run is answered or stopped, and destroyed.
Termination == <>Finished

=============================================================================
