# Dictation

The user presses a shortcut, clicks the tray or runs a command. A popup at the bottom of the screen shows the live transcript, a waveform, a timer, Pause and Cancel while they speak. Settings → Popup has a gallery of popup styles; four of them show an animation over a box with the timer, the buttons and the words. With Show status pill off, the box has only the words, and the timer and buttons come in their place while the pointer rests on the popup or the dictation is paused. When they stop, Speecher refines the text and pastes it into the app that had focus, and the last transcript stays available.

## Sub-features

- `toggle`: start or stop with one action.
- `start-stop`: explicit start, then stop.
- `cancel`: throw away the dictation in progress.
- `status`: current state, once, as JSON, or watched.
- `last`: read back the last transcript.
- `popup`: the overlay with the live preview, timer, pause and cancel.
- `popup-style`: the gallery in Settings → Popup, and the popup in each style.
- `paste`: delivery into the focused app.
- `tray`: Start dictation / Stop dictation in the tray menu.
- `shortcut`: the global toggle shortcut.

## How to get to it (user POV)

- Set the global shortcut in the setup assistant or Settings → Shortcuts. The same dialog holds Popup, Audio and Pasting. Choose speech services on Models and cleanup preferences on Writing.
- Tray menu: Start dictation, which reads Stop dictation while listening.
- CLI: `speecher toggle`, `start`, `stop`, `cancel`, `status`, `last`.
- `speecher --start-listening` at launch.

## Driving it

The baseline checks use the stub on Linux and macOS. The Gemini check uses a real provider. On Windows a release build has no provider until someone signs in.

### CLI (Linux offscreen, Linux desktop, macOS)

Preconditions: baseline.

| Action | Command | Proof |
| --- | --- | --- |
| Start | `$S cli toggle` (or `start`) | prints `starting`; `$S cli status` prints `listening` |
| Stop | `$S cli toggle` (or `stop`), then poll `$S cli status` until `idle` | `stopping`, then `idle` in about 5 s offscreen, about 10 s on an Intel macOS VM |
| Read back | `$S cli last` | `The quick brown fox jumps over the lazy dog and keeps going.`, exit 0 |
| Check [History](history.md) | `$S cli history --kind dictation --limit 1 --json` | The text matches `last`. Expect `copied` offscreen or `delivered` after a successful paste. |
| Cancel | `$S cli start; sleep 0.6; $S cli cancel` | `$S cli status` prints `idle`; `$S cli history` gains no entry, and `data/…/history/audio` is empty 7 s later |
| JSON status | `$S cli status --json` | `{"recording":false,"state":"idle"}` |
| Log | `$S log \| grep -E 'state changed\|deliverFinal'` | `starting`, `listening`, `stopping`, `refining`, `delivering`, `idle`, and `deliverFinal length= 60` |

### Gemini dictation (Linux)

Use an account authorized for the model. Set `SPE_WAV` to a short 16 kHz mono WAV with a distinctive phrase and a filler word. The launcher uses a temporary home. Configure the connection in that instance, or put an authenticated `agy` launcher on its PATH. Keep credentials out of the evidence directory.

1. Run `$S up` and `$S doctor`. On **Models**, open the Gemini, ChatGPT and Claude panels. Check that each offers sign-in and has no model pickers or empty job sections. Check Gemini's star and connection choices. Close the panel, choose Helium for dictation on the page and check it leads **Cleanup** too. Check Undo restores both orders, then select Helium again. For an offscreen Antigravity run, export the following before launch.

   ```sh
   export SPE_INI='[stt]
   services="{\"order\":[\"gemini-ai\"]}"
   [refinement]
   services="{\"order\":[\"gemini-ai\"]}"'
   ```

2. Run `$S cli start`, wait for the clip to finish, then `$S cli stop`. At idle, compare `$S cli last` with `$S cli history --json --limit 1`. Expect the spoken phrase with cleanup applied. Check `$S log` for `speechProvider=gemini-ai refinementProvider=gemini-ai` and delivery without a separate refining state.
3. Run `$S cli transcribe --headless --json --output none --raw "$SPE_WAV"`. Expect the original words. Switch only cleanup to a different supported model and repeat without `--raw`. Expect a separate refining step. Check the request model names and count in the provider log when available.
4. Cancel a new dictation and verify history gained no entry. Run `$S down`. Record which connection and models actually answered. Repeat for each available connection.
5. In a separate instance, use a test Antigravity CLI that reports signed in and put `e2e-stub` second for speech. Have the CLI report signed out before dictating. The popup should point to `agy login`, the backup should transcribe, and `$S cli providers` should show both Gemini jobs signed out.
6. Repeat with Gemini only for cleanup, then with different Gemini models for speech and cleanup. Use `e2e-stub` as the backup for each job. Expect one login instruction on the receipt and no model request to the signed-out CLI.

### Popup and paste (Linux desktop)

Preconditions: desktop baseline launched with `up --daemon` (no main window to cover the target), then `$S target`. The `Paste target` window has focus.

| Action | Command | Proof |
| --- | --- | --- |
| Focus the target | click the center of the `Paste target` window | it is the active window |
| Start | `$S cli toggle`, wait 1.5 s, take a screenshot | the popup under the target shows `going`, a waveform and a running timer |
| Stop | `$S cli toggle`, poll `$S cli status` until `idle` | the AT-SPI tree of the target shows `Paste target text` holding `"The quick brown fox jumps over the lazy dog and keeps going."`; `$S log` has `target captured app=qml role=text` and `deliverFinal length= 60` |

### Popup styles (Linux desktop)

The software renderer, which `spe` uses offscreen, draws only Ridges and Level bars, and the gallery then has only those two. Seed a style with `SPE_INI=$'[ui]\npopupStyle=cut'` (`ridges`, `bars`, `cut`, `exposure`, `hotEcho`, `trace`). `SPE_WAV` gives them a voice to follow.

| Action | Command | Proof |
| --- | --- | --- |
| Gallery | open Settings → Popup | six cards play the same dictation; turning off both live text rows takes the words out of each, and Show status pill off then leaves the four animations alone. Show status pill is greyed out for Ridges and Level bars |
| Choose | click a card | it gets the check; `$S conf` shows `popupStyle` |
| Dictate | `$S cli start`, wait 2 s, screenshot | the animation over a box with the time, Pause and Cancel over the words, in the app's own colours; pointing at it moves nothing |
| Cancel | `$S cli cancel` while it listens | the animation closes; the same box becomes Canceled with Undo, without going away or changing colour |
| Buttons with the pill off | seed `statusPillEnabled=false`, dictate, move the pointer onto the animation | the box shows the time, Pause and Cancel; off it, the words again |
| No words with the pill off | also turn off both live text rows (`transcriptionPreviewEnabled`, `refinementPreviewEnabled`), dictate, `$S cli stop` | only the animation, from the start until the words are in the target |
| Finish | `$S cli stop` with the target focused | the animation closes and nothing is left on screen; the words are in the target |

### Backups (Linux offscreen)

Seed `[stt] services` with a first service that fails and `e2e-stub` after it, such as `endpoint` with `[endpoint] speech\baseUrl` at a local server that answers 429. `SPEECHER_POPUP_CAPTURE_DIR=<dir>` saves the popup's frames.

| Action | Command | Proof |
| --- | --- | --- |
| Fails at the stop | `$S cli start`, wait 3 s, `$S cli stop`, poll until `idle` | `$S cli last` prints the stub's sentence; the receipt names the service and why |
| Known to be out | dictate again within 5 minutes | the popup says who has this one from the start; the server gets no request |
| None left | seed only the failing server, unreachable, and dictate | the popup says to keep talking; the stop saves it to [History](history.md) |

### Microphone trouble

| Action | Command | Proof |
| --- | --- | --- |
| Muted | without `SPE_WAV`, which is silence: `$S cli start`, wait 5 s | the popup says "Not hearing you"; with `SPE_WAV` it doesn't |
| Unplugged (Linux desktop) | with a second input there, `pactl unload-module` or unplug the one in use while dictating | the popup says "The microphone cut out. Still recording." and `$S cli status` stays `listening` |

### Tray and shortcut (Linux desktop)

Use a fresh screenshot to locate the tray menu on the current desktop.

| Action | Command | Proof |
| --- | --- | --- |
| Tray start | right-click the microphone icon in the panel, screenshot, click the `Start dictation` row by pixel | `$S cli status` prints `listening`; the menu then reads `Stop dictation` |
| Tray stop | right-click again, click the same row | status passes `refining` and ends `idle` |
| Shortcut | set a dictation shortcut in Settings → Shortcuts, focus the target, press it, wait, press again | `listening` after the first press, the sentence in the target after the second |
| Tap while stopping | in hybrid mode, stop a dictation, then tap the shortcut once or several times during `stopping` | the first sentence arrives once, then `listening` resumes once if delivery finishes within five seconds of the last tap |
| Release while stopping | hold the shortcut for 400 ms and release it while the previous dictation is still `stopping` | the first sentence arrives and the microphone stays off |

## Gotchas

- Something counts as said once the microphone's level rises: launch with `SPE_WAV` for a cancel's Undo and for saving a [dictation that fails](history.md). Silence is thrown away.
- After a cancel, `last` prints the words heard before it, not the previous dictation's.
- `deliverFinal` means delivery started. Confirm a paste in the focused field and check History for `delivered`. With no target, the offscreen run reports `copied`.
- `target captured app=plasmashell` means the click missed the target, and nothing pastes.
- The tray menu isn't in the accessibility tree. Its rows sit just above the icon; screenshot before clicking.
- `SPE_INI` can't choose the keys on Plasma: KDE's saved ones win, and Speecher's default applies when it has none. Settings → Shortcuts shows the ones in force.
- The stub refiner ignores the text before the cursor, so a second dictation into the same field joins without a space (`going.The quick`). That is the stub, not a spacing bug.
- `speecher listen` runs in the CLI process and never ends on its own with the stub's silent audio. Use `timeout -s INT --preserve-status 3 $S cli listen`.
- `--format`, `--profile` and `--language` work only with `toggle` and `start`.
