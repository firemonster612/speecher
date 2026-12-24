# Backups hear the whole dictation

Status: accepted, 2026-12-24. Ends rule A7 for dictation, which
[0006](0006-local-models-and-custom-endpoints.md) kept.

## Context

Rule A7 said audio one speech service had taken was never sent to another. It
kept a recording with one company and never paid for it twice. It also meant a
backup could only take over while the person was still talking. A service that
transcribes after the stop, as Astra does, fails after the stop too, so one out
of usage lost the dictation with a working backup next in line. A stream that
dropped lost the words in flight.

## Decision

**A failed attempt's audio goes to whoever takes over**, from the last point an
attempt ended well: the same service for a stream that dropped, else the next
one, before or after the stop. The words the failed attempt sent are taken back
rather than guessed at, and come back only if nobody does better. A live stream
gets a long recording at the pace a file is sent; a service that takes files
gets it at once.

**A live stream that ends by itself is heard again from its last finished
sentence.** A dropped connection and a service closing its stream look the same,
so either may still have owed words. Finished sentences stay, which keeps what is
sent again short however long the dictation. Claude and Codex say what a finished
sentence answers (`SpeechTranscriber::answeredBytes`); for a service that can't,
the whole attempt is heard again.

**The microphone waits for nobody.** It opens with the shortcut, and what it
hears waits for the first service that is ready. A service has 10 seconds to
get ready before the next is tried.

**No service is no reason to stop talking.** With none left, the dictation is
recorded on and the popup says so; the stop tries every service once more
before it is saved ([0016](0016-unfinished-dictations.md)). A password field
and a follow-up to an edit are not recorded, so they fail at once.

**A service out of usage is passed over for 5 minutes**, unless it is the last
one, so the next dictation starts on the backup. Speecher learns this from the
failure: the services have no common way to ask beforehand.

## Consequences

- A second company may hear a dictation the first one took, and both may charge
  for it. Only services the person put in their own order get it.
- "A few words may be missing" is said only when every service failed; the
  whole recording is then in History too.
- Transcribing files and recording meetings keep rule A7.
