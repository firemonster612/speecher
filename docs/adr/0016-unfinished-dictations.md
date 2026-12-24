# What was said is never lost

Status: accepted, 2026-12-24. Amends
[0010](0010-apps-service-order-and-history.md): History also holds dictations
without words.

## Context

A dictation lived in memory until it was delivered. A speech service that
failed once the person had stopped, a crash, a quit or a mistaken cancel threw
away everything they had said, even with What Speecher Keeps at Text and audio.

## Decision

**Every dictation is written to disk as it is heard**, before any service has
it, whatever What Speecher Keeps says (`dictation/SessionRecording`). The file
is ADTS AAC, as a meeting's is, which can be read however it was cut off. It
goes the moment the words are delivered, unless History keeps audio. A password
field is never recorded.

**One that never got its words is a History Entry**, `unfinished`, with its
audio and why. The entry is added as the microphone starts, so a crash leaves
it behind, and the next start lists it. Try again transcribes it into the
entry (`app/TranscribeSaved`). It goes after 7 days, a fixed time because the
text and audio settings are about dictations that worked.

**The popup says it is saved and offers to try again at once**, which runs the
recording through the same session, so the words still go into the app they
were meant for. A cancel offers Undo for 6 seconds the same way. Where every
service needs a sign-in or setting up it offers Models instead, as trying again
can't mend that.

**Safe means all of it.** When the disk fills up on the way, or History can't
write its entry, the popup says only what went wrong, offers Try again from
memory and stays until answered. The shortcut tries again too, rather than talk
over it, and an update's restart waits. The part that was written stays in
History.

## Consequences

- Audio touches the disk even where History keeps nothing. Privacy & data says
  so, and the file is in the owner-only History folder.
- `formal/DictationSession.tla` checks that no path lets go of what was said
  without delivering it, saving it or a cancel that stood.
- Dictation audio kept by History is now `.aac` instead of `.m4a`; older files
  still play.
