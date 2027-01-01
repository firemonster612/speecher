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

The baseline checks use the stub on Linux and macOS. The Gemini and Claude checks use a real provider. On Windows a release build has no provider until someone signs in.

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

Use a Google account signed in to Antigravity. Set `SPE_WAV` to a short 16 kHz mono WAV with a distinctive phrase and a filler word. Keep credentials out of the evidence directory. Speecher renews a login with under 30 minutes left and writes it back, so give the instance a copy: a login CLI Proxy API or `agy` is using belongs to them.

1. Put a copy of a CLI Proxy API `antigravity-*.json` in a private directory and launch with it:

   ```sh
   export SPE_INI='[stt]
   services="{\"order\":[\"gemini-ai\"]}"
   [refinement]
   services="{\"order\":[\"gemini-ai\"]}"
   [gemini]
   signIn=cliproxy
   [cliproxy]
   oauthDir=/path/to/the/copy'
   ```

2. Run `$S cli start`, wait for the clip to finish, then `$S cli stop`. At idle, compare `$S cli last` with `$S cli history --json --limit 1`. Expect the phrase without its filler. `$S log` shows `speechProvider=gemini-ai refinementProvider=gemini-ai`, then `refining` and `gemini refinement request model=gemini-helium-low thinking=minimal`, about a second before `delivering`.
3. Run `$S cli transcribe --headless --json --output none --raw "$SPE_WAV"`. Expect the original words, filler included. Add a name from the clip with `$S cli vocabulary add` and repeat: the name should be spelled your way more often. Transcribe a file over two minutes and check its text runs to the end.
4. Set `signIn=cli` and put a test login under `/tmp/spe-<name>/home/.gemini/antigravity-cli/antigravity-oauth-token`. Choose a cleanup model that `agy` offers. Expect `antigravity cli session ready` during speech, then `antigravity cli refinement request`. Check that no `speecher-agy-*` directory remains. With an unsupported model or `SPEECHER_TEST_ANTIGRAVITY_INSTALLED=0`, expect `gemini refinement request`.
5. Check **Models → Sign in with** against the [provider table](../../../../README.md#transcription). CLI Proxy API shows a folder and account picker. Browser sign-in opens the provider page and displays the account on return. **Sign out** removes it.
6. Choose an audio model for speech. It should move to the front of cleanup too. Dictate and expect `gemini speech request` or `antigravity cli speech request`, then `delivering` without `refining`. Undo restores both orders. Choosing **Gemini transcription** leaves cleanup alone and logs `model=transcription`, then `refining`. A silent file should report `No speech was recognized`.
7. With only an API key in `agy` and `{"modelProvider":"gemini"}` in its `settings.json`, check that both jobs show as signed in and list only CLI models, default first. An unavailable choice should use that default. Without either credential, expect `Run agy login to sign in to Gemini.` and transcription by the next service.

### Claude dictation (Linux)

Use a Claude plan's sign-in and a `SPE_WAV` with speech in it. Claude rotates refresh tokens, so renewing a copy signs its owner out: take `refresh_token` out of the copy, and use one whose `expired` is hours away.

1. Put a copy of a CLI Proxy API `claude-*.json` in a private directory and launch with it, as for Gemini, with `claude` as the speech service, `anthropic` as the cleanup one and `[anthropic]` `signIn=cliproxy`.
2. Dictate. `$S cli last` prints the phrase, and `$S log` shows `claude websocket opening url=wss://api.anthropic.com/…`, `connected`, then `anthropic refinement request … endpoint=https://api.anthropic.com/v1/messages`. With Fast selected, a plan without usage credits also logs `fast mode failed, retrying at standard speed`.
3. For Claude Code, launch with `signIn=cli` and write `{"claudeAiOauth":{"accessToken":…,"expiresAt":<milliseconds>,"scopes":["user:inference"]}}` to `/tmp/spe-<name>/claude/.credentials.json`. Dictate with `claude` on `PATH`: `$S log` shows `claude code refinement request` and no `anthropic refinement request`. With a cleanup model that doesn't exist, both lines appear, in that order. With a `claude` that exits at once, `claude code session unavailable` and `anthropic refinement request` appear, and the next dictation within a minute has only the second. Launched with `SPEECHER_TEST_CLAUDE_INSTALLED=0`, only the second does. Then move the file away and dictate: `$S cli providers` shows both Claude jobs signed out with `Run claude and use /login to sign in to Claude.`

### ChatGPT dictation (Linux)

Use a Codex login whose token has days left, so nothing renews it: a renewal from a copy signs its owner out. `spe` gives the instance a Codex home of its own at `/tmp/spe-<name>/codex`; for a login in the keyring, or to check what Codex writes, run a copy of `spe` with `CODEX_HOME` pointed at the real home.

1. Launch with `signIn=cli` under `[openai]`, `codex` as the speech service, `openai` as the cleanup one and a cleanup model Codex offers (`\"choices\":{\"openai\":{\"model\":\"gpt-6-luna\"}}` beside `order`). Put `auth.json` in the instance's Codex home.
2. Dictate twice with `codex` on `PATH`. `$S log` shows `chatgpt request model=gpt-6-luna in the installed codex` each time, a little over a second before `delivering`, and `pgrep -af 'codex app-server'` shows the same process throughout. Codex's `config.toml`, `auth.json`, `sessions/` and `history.jsonl` stay as they were.
3. Choose a model Codex lacks. Each request should run `in the helper`. With `openai_base_url` in the Codex home's `config.toml`, the helper's requests go to that address too. Kill the installed `codex app-server` instead, and the helper takes over for about a minute, then the log says `in the installed codex` again. Launched without `codex` on `PATH`, or with `SPEECHER_TEST_CODEX_INSTALLED=0`, only `in the helper` appears.
4. Launch with `chatgpt-astra` as the speech service and `gpt-6.3-astra` as the cleanup model, and dictate twice. `$S cli last` prints the phrase, and `$S log` shows one `chatgpt request model=gpt-6.3-astra in the installed codex` for each, four to six seconds before `delivering`, with no `refining`. With `SPEECHER_TEST_CODEX_INSTALLED=0` and a build that has the bundled helper beside it, the same happens `in the helper`.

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
