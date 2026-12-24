# History

History lists what Speecher kept on this computer, newest first. A dictation row shows the words, app, time, duration and writing profile. The row also tells you when Speecher could only copy the text.

## Sub-features

- `recent` lists the newest entries.
- `find` narrows results by words, kind, day and limit.
- `delivery` distinguishes a paste from a clipboard copy.
- `unfinished` keeps a dictation whose speech failed, or that Speecher closed during, until Try again.

## How to get to it (user POV)

Click History below Home in the sidebar, choose Search History from the search palette, or run `speecher history`. The Privacy & data link opens retention settings in the Settings dialog.

## Driving it

Start with the [baseline](README.md) on Linux or macOS. Leave the daemon running through every check.

| Action | Command or control | Proof |
| --- | --- | --- |
| Check the empty list | `$S cli history --json` | Prints `[]` and exits 1. |
| Dictate once | `$S cli start`, wait for `$S cli status` to print `listening`, wait 1.5 s, then `$S cli stop`. Poll status until `idle`. | `$S cli last` prints `The quick brown fox jumps over the lazy dog and keeps going.` |
| Read History | `$S cli history` | One dated line ends with the same sentence. |
| Find today's dictation | `$S cli history 'brown fox' --kind dictation --since "$(date +%F)" --limit 1 --json` | One object in an array. Check `kind=dictation`, `words=12`, the full `text` and `outcome`. |
| Rule out a false match | `$S cli history unfindable --json` | Prints `[]` and exits 1. |
| Check the window | On a desktop, open History and compare the Today row with the CLI. Select Dictations and search for `brown fox`. | The same sentence remains. With no paste target, the row reads "Not pasted, copied" and JSON says `copied`. |
| Confirm a paste | Repeat [dictation into a focused text box](dictation.md), then run `$S cli history --kind dictation --limit 1 --json`. | The field contains the sentence and History reports `delivered` for that app. |
| Save a crash | Launch with `SPE_WAV=<speech.wav>`, `$S cli start`, wait 5 s, `kill -9` the `speecher` process, then start the binary again in the instance's `env`. | `$S cli history` prints `(not transcribed yet)`; History shows "Speecher closed before it was finished" with Try again |
| Save a failure | Seed a first speech service that fails, such as `[endpoint]` at a server answering 429, dictate and stop. | The popup says "Saved, not transcribed yet" with Try again; the row in History has the reason |
| Try again | Make the service work, then press Try again on the row. | The row gets its words, and its file leaves `data/…/history/audio` |

## Gotchas

- If `last` works but History is empty, check Settings → Privacy & data before dictating again. A prefilled profile can migrate to stats only. The helper chooses text retention for the test instance.
- `history` reads through the running daemon. A missing daemon also gives exit 1, with an error on stderr. In a script with `set -e`, handle an expected empty result explicitly.
- Headless file transcription runs outside the daemon. Use the Transcribe files page to test file entries in History.
- `$S down` deletes the test profile. Save the JSON and screenshot first.
