<p align="center">
  <img src="packaging/io.github.firemonster612.speecher.svg" alt="Speecher icon" width="96" height="96">
</p>

<h1 align="center">speecher</h1>

<p align="center">Speech-to-text for Linux, macOS, and Windows that reuses your existing subscriptions, or runs a model on your own computer.</p>

## Quick start

### Prerequisites

Speecher needs one way to turn speech into text:

- [Gemini Helium](#gemini-for-speech-and-cleanup) through Antigravity CLI, CLI Proxy API or a Gemini API key. New installs use Helium for speech and cleanup.
- A ChatGPT plan with Astra access. [Sign in once in Speecher](#gpt-63-astra-for-speech) for speech and text cleanup. Desktop releases include everything you need.
- For live text as you speak, the same ChatGPT sign-in (GPT Live Transcribe), or a Claude Voice sign-in.
- An OpenAI API key for GPT Transcribe or GPT-6.3 Astra, or a key for another cloud speech service.
- A Local Model, which the setup assistant downloads and which runs on your computer with no account. Release packages include local speech; a source build needs `-DSPEECHER_WITH_LOCAL_SPEECH=ON` (see [Build](#build)).
- Your own speech server, set up on the Models page.

For live speech, Speecher can refresh expired OAuth logins and save rotated tokens back to the selected store. macOS Codex Keychain logins and oversized Claude Keychain entries require the owning CLI to refresh them.

```sh
# Arch
sudo pacman -S cmake ninja gcc openssl qt6-base qt6-multimedia qt6-shadertools qt6-websockets qt6-svg qt6-wayland layer-shell-qt qtkeychain-qt6 wl-clipboard at-spi2-core kglobalaccel libpulse libpipewire tesseract tesseract-data-eng

# Debian
sudo apt install cmake ninja-build g++ libssl-dev qt6-base-dev qt6-base-private-dev libqt6sql6-sqlite qt6-multimedia-dev qt6-shadertools-dev qt6-websockets-dev qt6-svg-plugins qt6-wayland liblayershellqtinterface-dev qtkeychain-qt6-dev wl-clipboard libatspi2.0-dev libkf6globalaccel-dev libpulse-dev libpipewire-0.3-dev tesseract-ocr tesseract-ocr-eng libwebrtc-audio-processing-dev

# Fedora
sudo dnf install cmake ninja-build gcc-c++ openssl-devel qt6-qtbase-devel qt6-qtbase-private-devel qt6-qtmultimedia-devel qt6-qtshadertools-devel qt6-qtwebsockets-devel qt6-qtsvg qt6-qtwayland layer-shell-qt-devel qtkeychain-qt6-devel wl-clipboard at-spi2-core-devel kf6-kglobalaccel-devel pulseaudio-libs-devel pipewire-devel tesseract tesseract-langpack-eng

# macOS
brew install cmake ninja pkgconf openssl@3 qt qtkeychain
```

On Linux the libpulse development package enables system audio capture; a
build without it leaves system audio out.

Qt's private GUI headers (`qt6-base-private-dev`, `qt6-qtbase-private-devel`;
Arch's `qt6-base` has them) enable KWin's blur behind the translucent sidebar
on Plasma's Wayland session. They tie the binary to the exact Qt it was built
against, so a distribution package needs a rebuild with every Qt update. A
build without them, and Plasma's X11 session, keep the sidebar opaque.

The webrtc-audio-processing 1.x development package enables echo
cancellation, which takes system audio out of a recording's microphone. Debian
13 and Ubuntu 26.04 ship it as `libwebrtc-audio-processing-dev`. Arch and
Fedora 44 ship only 2.x, which Speecher does not use yet, so their builds
record without echo cancellation. Homebrew has no formula for it; on macOS,
`brew install meson` and run
`packaging/macos/build-webrtc-audio-processing.sh ~/webrtc-audio-processing 15.0`
(15.0 is Speecher's minimum macOS),
then build with `PKG_CONFIG_PATH=~/webrtc-audio-processing/lib/pkgconfig`.

On Windows 11, install the MSVC 2022 build tools and Qt 6.8.3, then follow
[`docs/windows.md`](docs/windows.md). Windows release builds install from
`Speecher-Setup-x64.exe`.

### Install

```sh
make install
```

The Makefile detects Linux and macOS; pass `PLATFORM=linux` or
`PLATFORM=macos` to be explicit. Windows build commands are in
[`docs/windows.md`](docs/windows.md).

On Linux this installs to your per-user prefix, `~/.local`:

- binary: `~/.local/bin/speecher`
- desktop file: `~/.local/share/applications/io.github.firemonster612.speecher.desktop`
- icon: `~/.local/share/icons/hicolor/scalable/apps/io.github.firemonster612.speecher.svg`

To install somewhere else:

```sh
make install PREFIX=/usr/local
```

Packagers: install `libexec/speecher/speecher-keywatchd` and
`speecher_keywatchd.cil` exactly as built. The key helper's installer checks
both against SHA-256 digests compiled in at build time, so stripping or
patching them (a package build's strip step, `patchelf`) makes key helper
setup fail its integrity check. Exclude them from the strip step.

On macOS `make install` puts `speecher.app` in `/Applications`. First launch runs a setup assistant that walks the microphone and Accessibility grants; Speecher restarts itself when setup finishes so macOS hands it the permissions.

Portable packages:

- Linux: `make appimage` → `dist/Speecher-x86_64.AppImage`
- macOS: `make dmg` → `build/speecher.dmg`, a drag-to-Applications disk image with Qt bundled
- Windows: `pwsh packaging/windows/build-installer.ps1 -BuildDir build` → `dist\Speecher-Setup-x64.exe`

## Installation & updates

On Linux, download the AppImage, make it executable, and run it:

```sh
chmod +x Speecher-x86_64.AppImage
./Speecher-x86_64.AppImage
```

It updates itself from inside the app. External update tools use the zsync metadata embedded for the channel this AppImage was built for, even if you switch the in-app Update Channel.

On macOS, open the DMG and drag `speecher.app` to Applications. On macOS 15 and later, Gatekeeper blocks the first launch. Choose **System Settings > Privacy & Security > Open Anyway**, or run:

```sh
xattr -dr com.apple.quarantine /Applications/speecher.app
```

The app is not Developer ID signed or notarized because there is no Apple Developer account. Releases use one stable self-signed identity so Accessibility grants survive updates. Sparkle verifies later updates with EdDSA signatures.

On Windows, run `Speecher-Setup-x64.exe`. The unsigned installer may show a
Microsoft Defender SmartScreen warning after a browser download. Choose
**More info > Run anyway** after checking that the file came from the Speecher
GitHub release. The installer is per-user and needs no administrator access.
Speecher downloads later installers in-app, verifies their SHA-256 values, and
runs them silently after the active Dictation Session finishes. The installer also
adds its folder to your user Path, so `speecher` works in a new Command Prompt or
PowerShell window; uninstalling takes it off again.

The default Update Channel is Stable Release. Nightly Builds are republished from every push to `master`, not on a nightly schedule. Switch channels in **Settings > General > Updates**.

### Global shortcut

On macOS, Speecher registers its own global hotkey — set it in the setup assistant or Settings, including press-and-hold push-to-talk. Nothing to configure outside the app.

On KDE Plasma and desktops with a Global Shortcuts portal, Speecher registers the shortcut automatically. Set it in the setup assistant or Settings. Holding the shortcut dictates and releasing it stops, the same press-and-hold push-to-talk as macOS, on any backend that reports key release (Plasma and GNOME 48+ do). A backend that reports only the press keeps the shortcut a plain tap-to-toggle.

If your desktop does not support either method, bind a key to the CLI manually:

```sh
/path/to/speecher toggle
```

If you installed with the default `make install`, the command is:

```sh
~/.local/bin/speecher toggle
```

If you installed an AppImage:

```sh
/path/to/Speecher-x86_64.AppImage toggle
```

On Plasma, the manual fallback is:

1. Open `System Settings > Keyboard > Shortcuts`.
2. Select `Add New > Command or Script`.
3. Set the command to `/path/to/speecher toggle`.
4. Click `Add`.
5. Assign your preferred shortcut under `Custom Shortcuts`.

Speecher also has separate `start` and `stop` commands, for press-and-hold on desktops the portal and KGlobalAccel don't cover. Bind the key-press action to `speecher start` and the matching key-release action to `speecher stop` in whichever Plasma shortcut tool or input remapper you use.

Add `--format html` or `--format plain` to `toggle` or `start` when you want a shortcut that overrides the saved output format for one dictation.

Add `--profile <name>` to `toggle` or `start` to use one Writing Profile for that dictation, whichever app you dictate into. Give the profile's current name in any case, quoted if it has spaces, or with `-` between its words: `--profile email`, `--profile "AI coding"` or `--profile ai-coding`, and `--profile stand-up` for one of your own named "Stand up". `speecher --help` lists the names your settings offer. If one of your profiles shares a name with another, rename one of them.

Add `--language <code>` to `toggle` or `start` to dictate one session in another Spoken Language, such as `--language de` for German or `--language auto` to let the speech service detect it. The code must be one the chosen speech service or Local Model lists under Spoken Language on the Models page. The options combine, and none of them changes your settings.

## Android

Speecher for Android is a dictation keyboard with a button that docks beside your usual keyboard. Tap the button, speak, then insert the text into the field you were typing in. It transcribes with your own ChatGPT or Claude account, signed in on the phone, or with your key for a cloud speech service. It is not on the Play Store.

1. Download `Speecher-<version>.apk` from the newest [`android-v*` release](https://github.com/firemonster612/speecher/releases) on the phone and open it. Allow your browser to install unknown apps when Android asks.
2. Open Speecher and work through the setup list: sign in, allow the microphone, turn on the Speecher keyboard, and turn on the dictation button.
3. Android may block the dictation button, because it is an accessibility service in a sideloaded app. If it does, open **App info** for Speecher, tap the three-dot menu, choose **Allow restricted settings**, and turn the button on again.

No computer or adb is needed. When a new version is out, Home shows an update row. The first update asks you to let Speecher install apps. After that, Android installs Speecher's updates without asking again.

## Build

```sh
make build
make test
```

or

```sh
cmake -S . -B build -G Ninja -DSPEECHER_BUILD_TESTS=ON
cmake --build build
ctest --test-dir build --output-on-failure
```

For ChatGPT speech and text cleanup, desktop releases include OpenAI’s standalone Codex app server. To bundle it in a source build, configure with `-DSPEECHER_BUNDLE_CODEX_APP_SERVER=ON` and run `cmake --install build` after building. Speecher looks for the helper beside its executable and can also use an installed Codex CLI.

On macOS the Makefile adds the Homebrew Qt paths for you; the raw CMake equivalent is in `docs/macos.md`.
Windows prerequisites, build commands, and installer details are in
[`docs/windows.md`](docs/windows.md).

Required Qt modules are Core, Widgets, Network, and Multimedia. Linux builds require the KDE GlobalAccel and LayerShellQt development packages by default. Pass `-DSPEECHER_WITH_KDE=OFF` only for a reduced development build without the complete Plasma integration.

CMake prints a `Speecher feature summary` for KDE, LayerShellQt, Qt WebSockets, QtKeychain, AT-SPI, PipeWire, and the Wayland helper. A missing optional dependency appears as `0` there and omits that integration. Release AppImages use `SPEECHER_RELEASE_BUILD=ON`, which rejects every missing release integration. AT-SPI supplies target discovery, context, and paste verification on Linux; macOS uses the Accessibility API instead.

Local speech (transcribe.cpp) is off in a default build because it more than
doubles a clean build. Turn it on with `-DSPEECHER_WITH_LOCAL_SPEECH=ON`; that
compiles one CPU backend tuned for your machine. Release packages also pass
`-DSPEECHER_LOCAL_SPEECH_ALL_CPUS=ON` so one package runs on any x86-64 CPU, and
`SPEECHER_RELEASE_BUILD=ON` turns both on. Custom endpoints and local runners
such as Ollama need no build option.

## AppImage

Build a portable AppImage with:

```sh
packaging/build-appimage.sh
```

The script creates `dist/Speecher-x86_64.AppImage`. It uses CMake install output and `appimagetool`. If `wl-copy` is installed on the build machine, it is bundled into the AppImage by default; pass `--no-bundle-wl-clipboard` to keep wl-clipboard external.

Requirements: Speecher's AppImage requires glibc 2.43 or newer (Debian 14, Fedora 44, Ubuntu 26.04, or later).

## DMG

```sh
make dmg
```

builds `build/speecher.dmg`: a copy of the app run through `macdeployqt` so Qt travels inside the bundle, plus an `/Applications` symlink in the classic drag-install layout. The script is `packaging/macos/build-dmg.sh`.

## Run

```sh
./build/speecher            # Linux
open build/speecher.app     # macOS
.\build\speecher.exe         # Windows PowerShell
./build/speecher toggle
./build/speecher start
./build/speecher stop
./build/speecher status
./build/speecher status --watch
./build/speecher last
./build/speecher vocabulary add FileTranscriptionSession "Speecher CLI"
./build/speecher --version
```

These CLI commands contact the running app through a per-user socket (on macOS the binary lives at `build/speecher.app/Contents/MacOS/speecher`; see [docs/macos.md](docs/macos.md#the-speecher-command) for a `speecher` command on the PATH). `toggle` switches recording on or off, `start` only starts it, `stop` only stops it, and `status` prints the current state. If `toggle` or `start` can't find a running instance, it starts a popup-only background process and begins listening. Calling `stop` or `status` without a running instance prints `idle`. `status --json` prints one object, `{"state": "idle", "recording": false}`, where `recording` is the object `meetings status --json` prints while a recording runs. `status --watch` is for status bars such as Waybar, tmux and SketchyBar: it prints a line at once and another whenever the dictation state changes or a recording starts, stops, or has a stream reconnect or stop, until Ctrl-C ends it with status 0. A line is the state, such as `idle` or `listening`, or while recording `recording 00:12:03`, after the state unless that is idle, and the duration is the recording's at that change. With `--json` each line is the object `status --json` prints. Started before Speecher, it prints `idle` and looks for Speecher every 2 seconds; when Speecher quits, it exits with status 0. A Speecher too old for `--watch` makes it say so and exit with 1. `last` prints the running app's last transcript, the text Home shows, which helps when a paste landed in the wrong window. It is kept in memory only, so it prints nothing and exits with status 1 when there is no transcript yet or no running app. `vocabulary add <terms...>` saves the terms to the vocabulary as spellings, where Settings > Vocabulary and the next dictation have them without a restart. A term already spelled in the list, in any case, is skipped and named on stderr. Put `--` before terms that start with `-`, as in `vocabulary add -- -fsanitize`. With no running app it saves them to the settings directly. It exits with status 0 when every term was added or already there, 1 when the settings could not be saved, and 2 for a usage mistake.

On Windows, `speecher` in Command Prompt or PowerShell runs `speecher.com`, a console launcher that waits for `speecher.exe` and returns its exit status; see [docs/windows.md](docs/windows.md#installing) for how it works.

### Transcribing audio files

`speecher transcribe memo.wav` (or opening an audio file with Speecher from a file manager) opens a small Transcribe window with the file listed. Any option below runs it without a window instead: the files are transcribed in the calling process, progress goes to stderr, and each transcript is saved as `<name>-transcribed.txt` next to its audio file. It uses its own provider connections, so it never interrupts a running Speecher's dictation.

```sh
speecher transcribe --headless memo.wav                  # settings' choices, save beside
speecher transcribe --refine none --stdout *.m4a         # raw speech, printed too
speecher transcribe --profile email --output ~/notes talk.mp3
speecher transcribe --json --output none a.wav b.wav     # one JSON object per file, then a summary
speecher transcribe --model local --srt talk.mp3         # talk-transcribed.srt subtitles
ffmpeg -i talk.mp4 -f wav - | speecher transcribe --stdout -   # audio from stdin
```

`--model` picks the speech provider, `--refine` the refinement provider (or `none`), `--cleanup` the cleanup level (`none`, `light`, `medium`, `high`), `--profile` a writing profile whose saved cleanup and tone seed the run, `--tone` a tone, and `--language` the Spoken Language (a code such as `de`, or `auto`). `--no-vocabulary` skips custom vocabulary, and `--vocab-file <path>` adds the file's terms to it for this run only, one per line, skipping blank lines and lines starting with `#`, so a coding agent can pass identifiers from the repo it works in. They go to the speech service and to refinement ahead of your saved terms, in the file's order, as many as each takes, even with `--no-vocabulary`. Your settings are not changed. `--raw` prints and saves the unrefined transcript. `--srt` or `--vtt` saves and prints SRT or WebVTT subtitles instead of text, the same file the Transcribe window's Export writes, and with `--json` each object's `text` holds the subtitles. Subtitles come from the raw transcript and need timings, which only Local models that time their segments, such as Whisper, return; with any other model or speech provider each file fails. A Local Model or Codex hears long audio 20 to 40 seconds at a time, each piece ending at a pause, and their text is joined in order, since some models abort or leave out words on a long run and Codex drops all the text of one it cannot keep up with. `--output none` needs `--stdout` or `--json`. Unset choices come from your settings. `-` as the only file reads the audio from stdin, so `ffmpeg` or `sox` can pipe it in; the audio is spooled to a temporary file that is removed when the run ends, even when a signal interrupts it; on Windows, removal when the run is interrupted is best effort and can leave the file in the temporary folder. Stdin must be a pipe or file, not a terminal. It always runs without a window, needs `--stdout`, `--json` or `--output <folder>`, and is named `stdin` in progress and saved as `stdin-transcribed.txt`; with `--json` its `file` is `-`. Empty stdin fails the run with status 1. The exit status is 0 when every file was transcribed and saved, 1 when any failed or could not be saved or stdout did not take the output (a full disk, or a reader that quit), and 2 for a usage error. `speecher --help` lists every option. The command uses the same settings and accounts as the desktop app.

The desktop UI is one Qt Quick UI on every platform, which the running app
shows in its own process (see
[ADR 0009](docs/adr/0009-one-quick-ui-inside-the-daemon.md)). It opens when
you launch Speecher or click its tray icon; on macOS, choose Open Speecher
from the menu bar icon's menu. That menu also starts and stops dictation.
`speecher --daemon` starts without a window.

### Voice input from the terminal

`speecher listen` records from the microphone once and prints the transcript to stdout, so a script or a coding agent can take spoken input. Progress and errors go to stderr. Ctrl-C, or Enter when stdin is a terminal, stops the recording and keeps what was said; `--until-silence [seconds]` also stops it after that much silence once you have started speaking (2 seconds when no number is given). An agent has no key to press, so it needs `--until-silence`. Piped stdin is left unread, so `listen` can run inside a `while read` loop.

```sh
git commit -m "$(speecher listen --until-silence)"
speecher listen --until-silence 2 --refine none   # no refinement
speecher listen --json --profile ai-coding        # one JSON object with the text
```

It takes the same `--model`, `--refine`, `--cleanup`, `--profile`, `--tone`, `--language`, `--no-vocabulary`, `--vocab-file`, `--raw` and `--json` choices as `transcribe`, with unset ones from your settings. Like `transcribe`, it runs in the calling process with its own microphone and provider connections, so it works while Speecher is running and even while it is dictating. Silence is judged by the Skip silence threshold in your microphone settings. The exit status is 0 when a transcript was printed, 1 when it failed or heard no speech, and 2 for a usage error.

### Talking with GPT-Live

`speecher live` holds a conversation with GPT-Live, ChatGPT's voice model, signed in with the ChatGPT sign-in chosen on Models, as GPT Live Transcribe is. No API key is involved. The caller is an audio file, played at the pace it was spoken, or raw 16-bit mono PCM streamed on stdin (`-`, at `--rate`, default 24000 Hz). It is meant for scripts, such as a voice gateway that answers calls: without `--json` it prints a `user: …` and an `assistant: …` line for each turn, and with `--json` one JSON object a line for each event:

```sh
speecher live --instructions "Answer in one short sentence." --audio-out reply.wav question.wav
ffmpeg -i call.webm -ar 8000 -ac 1 -f s16le - | speecher live --rate 8000 --json -
speecher live --audio-out - question.wav | aplay -f S16_LE -r 24000 -c 1
```

The events are `session.started`, `user.speech_started` and `assistant.speech_started` (a turn began), `user.transcript.delta` and `assistant.transcript.delta` (a word or two at a time, with `start_ms` and `end_ms` from the session's start), `user.turn` and `assistant.turn` (the whole turn's `text`), `assistant.audio` (`pcm_s16le_24k`, base64 24 kHz mono PCM, left out with `--audio-out`), `assistant.interrupted` (the user talked over the assistant, which stopped: `text` is what it said and `heard_ms` how long, so a player flushes what it still holds), `usage` (`audio_ms`), `error` (a `message` the session survived) and, always last, `session.closed` (`reason`: `client_request`, or `connection_closed` when GPT-Live hung up, or did not answer the close within 5 seconds, without saying goodbye: about a third of sessions take the audio in at half speed, answer late and never acknowledge the close). `--audio-out` writes the assistant's audio as a WAV file, or as raw 24 kHz PCM to stdout with `-`, when the turn lines go to stderr instead. `--voice` picks one of ChatGPT Voice's voices: juniper (default), breeze, cove, ember, maple, arbor, spruce, vale or sol; it is fixed for the session. `--instructions` or `--instructions-file` tell the assistant how to behave. GPT-Live answers on its own when the caller stops talking. Once the input has all gone out, the session closes as soon as the assistant has answered and the caller stayed quiet for two seconds, or after `--linger` seconds (default 30) in which neither side said anything. The exit status is 0 when the session ran and closed, 1 when it could not start or broke off (GPT-Live ending it by itself included), and 2 for a usage error.

For a host app that holds a conversation open, `speecher live --protocol jsonl` takes commands on stdin (the caller's audio, mute, context for the assistant, stop playback, end) and runs until the host ends it; [docs/live-protocol.md](docs/live-protocol.md) is that protocol, versioned. About a third of GPT-Live sessions run at half speed, too slow to talk with: `speecher live` spots one in its first 2 seconds and calls again, unless `--accept-slow`. GPT-Live ignores its own voice played back into the input; `--echo-cancel` also takes it out on Speecher's side.

The call is WebRTC, as the ChatGPT login reaches GPT-Live no other way (see [docs/research/0010](docs/research/0010-gpt-live-protocol.md)); the caller's audio goes out as PCMU, and the assistant's comes back over a websocket. It is built only when asked for, with `-DSPEECHER_WITH_GPT_LIVE=ON`, which needs OpenSSL and fetches libdatachannel at configure time; the release packages leave it out until they carry OpenSSL, and a build without it says so and exits with 1. `SPEECHER_GPT_LIVE_TRACE=<file>` writes every message of the session's websocket to that file, with its audio cut short. `SPEECHER_GPT_LIVE_FORCE_SLOW=<n>` counts the first n sessions as slow, to try the redial.

### Checking providers

`speecher providers` lists every speech and refinement provider this build offers, with whether it is configured, signed in and usable, so a script or agent can check before calling `listen`. `--json` prints a JSON array of objects with `id`, `role`, `label`, `signsIn`, `configured`, `signedIn`, `usable` and `problem`.

```sh
speecher providers
speecher providers --json | jq '.[] | select(.usable == false)'
```

It judges each provider the way a dictation does before it passes a fallback over, and words a problem in one sentence ("No server URL is set."). While Speecher is running it asks Speecher, which knows the sign-ins it has seen and the Local Runners it has looked for. Otherwise it judges from your settings, the downloaded Local Models and the system's network state. It makes no network calls, reads no keyring and refreshes no sign-in, so a sign-in nothing has checked yet, and whether a Local Runner is running, read as `Unknown` in the table and `null` in JSON. A provider that doesn't sign in has `signsIn` false, `signedIn` `null` and `-` in the table.

### Recording a meeting

`speecher meetings start` records a call into a transcript file that a coding agent can follow with `tail -f`, and prints the file's path. Your microphone is written as `me` and the people on the call, whom Speecher tells apart on this computer in what it plays, as `Speaker 1`, `Speaker 2` and so on, until you name them. Before the models for that are downloaded, or on a computer too slow for it, they are all `them`. A word too short to tell which of several people said it is `Someone`. The recording runs in the Speecher app, which `meetings start` starts when it isn't running; dictation keeps working meanwhile. Each stream has its own session with the speech provider. Each utterance is appended as one line once the speaker pauses, or after 25 seconds of unbroken speech, and the provider has finished its text:

```
[00:12:03] Priya: Can you look at the retry logic before Friday?
[00:12:09] me: Yes, I'll check it today.
[00:14:31] me: (dictating, not on the call)
```

The time is when the provider finished the text, counted from the start of the recording. The two streams finish utterances at different speeds, so a line can land slightly before an earlier one from the other side. Lines are written as they arrive and never moved while the call runs; sort by time if the order matters.

Once the call ends, a slower and more accurate model goes over its audio and replaces the words in the same file, in order and timed by when each was said, on this computer unless you pick another on Models, where you can also turn it off. The names you gave stay, and a file you edited is left alone. The audio is kept beside the transcript as one `.aac` file, you on the left and the call on the right, unless Keep the audio on Meetings is off; it can be played while it still records.

Name a speaker by pressing their name on the Meetings page during the call, or Name Speaker 1 in the finished meeting, and every line of theirs changes, in the file too. In release builds, Speecher then knows their voice in later meetings. It names them when it is sure and otherwise asks, as in "Tomas?". Each meeting they are in makes it surer, most of all when you answer "Is this Tomas?" in the finished meeting. The voices are encrypted, only on this computer, and Meeting settings lists them to forget or turns this off. On the Meetings page, In the room records people around one microphone and tells them apart the same way. Clean up the transcript, in Meeting settings, has your cleanup service remove filler words and fix misheard ones after the call; it is off until you turn it on, as the service gets the whole transcript. It follows the Meeting writing profile, every line keeps its speaker and time, and the meeting's As spoken shows the words before it. If Speecher closes during a meeting, the page offers to finish it or keep recording into the same files.

While you dictate during a recording, the microphone's stream sends silence instead of what you say, from the moment you start the dictation until its microphone has stopped, `meetings status` shows the microphone as `paused`, and the file gets one `me: (dictating, not on the call)` line per dictation, including one that was already under way when the recording started. In warm microphone mode the dictation also keeps the moment of audio before you started it (the pre-roll), which the recording has already heard. System audio keeps recording.

```sh
speecher meetings start                       # <yyyy-mm-dd-hhmm>.md in the folder Meetings saves to
speecher meetings start --name "Weekly sync"  # weekly-sync-<yyyy-mm-dd-hhmm>.md, named so in History
speecher meetings start --to call.md          # or this file
speecher meetings start --mic-only            # the microphone alone, without system audio
speecher meetings status                      # path, duration and streams; --json for one object
speecher meetings stop                        # writes the last utterance, then prints the path
```

The folder, the format (Markdown, `.md`, or plain text, `.txt`, with the same lines) and whether system audio is recorded are the Meetings page's settings; the folder is Documents/Speecher unless you chose another, and an install that recorded before keeps `recordings` in Speecher's data folder (`~/.local/share/io.github.firemonster612/speecher` on Linux). `--to` and `--mic-only` win over them. Every recording is also in History, as it runs. A recording stops itself once neither side has spoken for 30 minutes, which Stop after silence on Meetings changes. Speecher also notices when Slack, Microsoft Teams, Zoom, Discord or Google Meet in a browser starts using the microphone and asks whether to record the call; it looks only at which app holds the microphone. Recordings can also be started and stopped on the Meetings page, from the tray, and with the optional Record a call shortcut in Settings › Shortcuts. An existing file is never overwritten: the recording goes to `call-2.md` and so on instead. Files are kept until you delete them. `--vocab-file <path>` adds the file's terms to the custom vocabulary for this recording only, read the same way as for `transcribe`; an unreadable file is a usage error (exit 2). The tray icon and its tooltip show that a recording is running.

A recording writes with one model, chosen on Models with Use for…: a Local Model that takes your Spoken language unless you pick another. Nothing stands in for it, so a call never goes to a service you didn't choose for calls; when it can't run, for example because it isn't downloaded, `meetings start` says so. `meetings start` prints the path once the provider is connected. When it can't connect, for example when you are signed out or offline, or the provider refuses a second session while you dictate, `meetings start` says why, leaves no file and exits with 1. If the stream drops later, Speecher reconnects after 1, 2, 5 and 10 seconds, then every 30 seconds, for as long as the recording runs, and `meetings status` says it is reconnecting. What you say meanwhile is sent once the stream is back, up to the last 10 minutes of it. The words the provider was still working on when the stream dropped are written as a line as they stood, since it will never finish them. Before each new stream Speecher renews the sign-in when it is due, and once more when the provider turns it down. A failure a reconnect can't mend, such as being signed out, stops the stream: the recording stays open and `meetings status` says why, on stdout and stderr, until you stop it. `meetings stop` still prints the path when the recording missed something, such as lines it could not write to the file, says what on stderr, and exits with 1. `meetings status` exits with 1 when nothing is recording.

On Linux, system audio is read from the default output's monitor through PulseAudio or PipeWire. On macOS it is captured with ScreenCaptureKit, which needs Speecher allowed under System Settings > Privacy & Security > Screen & System Audio Recording. On both, Speecher cancels its echo out of the microphone with webrtc-audio-processing, so speakers work without headphones; on macOS this is used rather than the system's voice processing, which turns other audio down. While echo is cancelled, the recording's microphone doesn't skip silence, whatever the Skip silence setting, because the echo canceller needs it whole; with `--mic-only`, or without echo cancellation, it follows the setting. When echo cancellation can't start, the recording goes on without it: `meetings start` says why on stderr, and `meetings status` shows it as a `warning` line (`echoCancellationWarning` in JSON). The other side may then also be written as `me` on speakers.

On Windows, system audio is captured from the default output with WASAPI loopback, and the recording opens the microphone for calls, which turns on Windows' echo cancellation where the microphone's driver has it, without turning other audio down; dictation opens it as before. A microphone that records without echo cancellation is reported the same way, with or without `--mic-only`.

When system audio can't start, or its stream stops on its own, the recording goes on with the microphone alone: `meetings start` still succeeds and says why on stderr, and `meetings status` shows the system audio stream as `stopped` with the reason. On Linux and macOS, when system audio itself stops, it also says echo cancellation is off; when only its stream stops, for example because the provider refuses a second session, Speecher keeps capturing system audio to cancel its echo. `meetings start` fails only when the microphone's stream can't connect.

A speech server has no stream to connect, so `meetings start` prints the path at once. Each utterance is uploaded on its own when it ends, after the one before has been transcribed, with your vocabulary and the end of the text before it as the prompt. The quiet between utterances is not uploaded, except the 300 ms before each, so a recording that hears no speech uploads nothing. An utterance the endpoint fails to transcribe because it is down, slow or busy is missing from the file: `meetings status` says so, the recording goes on with the next, and `meetings stop` exits with 1. Any other failure, such as a refused key, a wrong path or an account out of quota, would fail every utterance, so it stops the stream at once, with no retry, as there is no sign-in to renew: `meetings status` says why and `meetings stop` exits with 1. With a speech server, `meetings stop` waits up to 65 seconds for each utterance still to be transcribed, rather than the 15 seconds other providers get, as a slow server may say nothing for a minute while it works, and three minutes in all.

A Local Model is loaded once for both sides of the call, and for dictation where it uses the same one, each with a session of its own. `meetings start` prints the path once the model is loaded. A model that shows words as you speak streams each utterance and writes it as a line when it ends; one that shows text after you stop transcribes each utterance whole when it ends. As with a speech server, only the 300 ms of quiet before each utterance goes in with it. The model runs one utterance at a time, so the two sides wait for each other on a slow computer, and `meetings stop` waits up to 60 seconds for each utterance left. While a recording runs, the Speed Test asks you to finish first, and a dictation that uses a different Local Model loads it beside the call's.

### Shell completions

`speecher completions bash|zsh|fish` prints a script that completes Speecher's commands, options and files in that shell. Writing Profile, tone and cleanup names are not written into the script: it runs `speecher completions --list profiles` (or `tones`, `cleanup`) each time it completes one, which reads your settings without starting Speecher, so a profile you add later is offered without reinstalling. A profile's name is offered with `-` between words, as `--profile` takes it, or as the profile's id where two profiles share that name.

```sh
# bash
mkdir -p ~/.local/share/bash-completion/completions
speecher completions bash > ~/.local/share/bash-completion/completions/speecher
# zsh: a folder on $fpath; add `fpath=(~/.zfunc $fpath)` before compinit in ~/.zshrc
mkdir -p ~/.zfunc
speecher completions zsh > ~/.zfunc/_speecher
# fish
mkdir -p ~/.config/fish/completions
speecher completions fish > ~/.config/fish/completions/speecher.fish
```

Open a new shell afterwards. Reinstall the script after an update that adds options.

## Uninstall

Remove Speecher's shortcut in your desktop's keyboard settings. If you added an AppImage to the app menu, delete `~/.local/bin/speecher`, `~/.local/share/applications/io.github.firemonster612.speecher.desktop`, and `~/.local/share/icons/hicolor/scalable/apps/io.github.firemonster612.speecher.svg`.

On Windows, uninstall Speecher from **Settings > Apps > Installed apps**.

## Transcription

On the Models page, open the service panel to connect Gemini, sign in to Claude or ChatGPT, add a cloud speech service's API key or set up your own server. Choose a model from the list on the page. The cloud speech services are AssemblyAI, Azure OpenAI, Azure Speech, Cohere, Deepgram, DeepInfra, ElevenLabs, Google Gemini, Groq, Mistral, OpenAI API, OpenRouter, Speechmatics, Together AI and xAI; Speecher tries each job's order first to last. The setup assistant reads the same provider registry, so newly registered transcription services appear in both places without separate wizard changes.

ChatGPT has one sign-in, under **Models → ChatGPT → Sign in with**, for all its models: [GPT-6.3 Astra](#gpt-63-astra-for-speech), **GPT Live Transcribe**, plan text cleanup and `speecher live`. Choose how Speecher signs in:

- **Your browser**: Speecher keeps its own sign-in. Choose **Continue with ChatGPT** and finish in the browser.
- **Codex CLI**: Speecher uses the login from `codex login` and renews it as the Codex CLI does.
- **CLI Proxy API**: Speecher uses a local CLI Proxy API account file, chosen under **Account**.

For the Codex CLI and CLI Proxy API, Speecher passes the access token to its private Codex helper for Astra and plan cleanup. The helper keeps no copy. Codex marks this way of signing in as experimental, so a future helper version may change it. Text cleanup billing is a separate setting.

GPT Live Transcribe streams phrases as you pause. With **Transcribe again for accuracy** enabled, it also sends the complete dictation to **GPT Transcribe** when you stop.

With the Codex CLI, Speecher reads `auth.json` inside `CODEX_HOME`, or `~/.codex` when unset. If the
file is absent, it reads Codex's native login from macOS Keychain or Windows
Credential Manager. An unreadable or malformed file does not select the native
login. This file-first policy is independent of Codex's `cli_auth_credentials_store`
configuration. Linux currently supports the file store.

Native entries use service `Codex Auth` and account `cli|` followed by the first
16 SHA-256 hex characters of the canonical Codex home path. On Windows, the
target is `<account>.Codex Auth` and the password blob is UTF-16LE. OAuth refresh
writes back to the selected file or Windows Credential Manager entry and
preserves unknown fields. It checks for a login or logout that happened during
the OAuth request before writing. A native refresh never creates an `auth.json`
file.

On macOS, Speecher only reads Codex Keychain entries. Refresh them with
`codex login`; Speecher rejects automatic refresh before contacting OAuth so it
does not change the native entry's ownership. File-based Codex refresh still
works. See [macOS Keychain details](docs/macos.md#cli-login-keychain-prompts).

Refresh preflight checks the compact document and known output fields against
store limits. A provider can still return larger tokens. If the final document
no longer fits after token rotation, sign in again with the owning CLI.

Native binaries use one stable user socket, so the desktop app and CLI shortcut talk to the same instance after `make install`. AppImages have their own stable socket because their internal mounted path changes on each launch.

## Learning from your edits

In **Vocabulary → Learning from your edits**, choose **Off**, **Accessibility** (the default), or **Screen + AI**. New spellings appear automatically under **Learned**, where you can edit, disable or undo them. A spelling applies across apps. Three matching, unambiguous fixes in the same app can also teach a replacement for that app.

On Linux, **Screen + AI** uses the XDG ScreenCast portal and PipeWire. Choose an image-capable model independently of cleanup, exclude any apps you want to skip, then choose a source in the desktop picker. Share again after restarting Speecher or changing providers.

Screen learning uses the selected provider's cleanup connection. For a ChatGPT plan, sign in under **Models → ChatGPT**. For Claude Code, sign in to the Claude CLI. A configured proxy or custom server must accept image input.

- **Share window** uses Tesseract locally to check for the pasted text in the first image. If it cannot find the passage, Speecher skips the request. The check can miss small text or non-English scripts, and the same passage in two windows can match both.
- **Share monitor** on Plasma crops each image to the focused window. It needs both monitor and window bounds. Moving or resizing the window ends observation. Notifications and other windows overlapping that area can appear in the images.

Speecher watches for 30 seconds after pasting by default. Change this to 5–120 seconds or cancel an observation from the tray while its eye is visible. Changing focus or starting another dictation ends observation early. Speecher skips known secure fields and excluded apps. It keeps images in memory and pauses capture between dictations.

When the view changes, Speecher sends the pasted text, applicable vocabulary hints and up to eight images in order to the chosen provider in one request. Anything visible in those images goes to that provider. Select a local vision model to keep analysis on this computer. Screen learning works independently of the screenshot context setting for refinement.

## Refinement

New installs use Gemini Helium for speech and cleanup. Speecher keeps your saved service orders on upgrade. Change either job on the Models page. The default style is `Balanced` with adaptive Markdown-compatible output. Refinement is built from composable rules: always-on preservation rules, cumulative level rules, output-style rules, and conflict-resolution rules.

Anthropic refinement defaults to Claude Opus 5.5. The Settings model picker shows one simple display name per built-in Claude model, such as Claude Opus 5.5, Claude Opus 5, Claude Sonnet 5.5, and Claude Haiku 5.5. It intentionally excludes Fable 5 and Mythos 5 after their June 13, 2026 access suspension. The field is editable for newer or account-specific model IDs.

Refinement effort is configurable per provider. OpenAI effort maps to `reasoning.effort` on the Responses API and defaults to `none` with GPT-6 Luna. Claude Code takes the selected effort through `--effort`. For a configured CLI Proxy API server, Speecher sends the effort supported by the selected Claude model. Anthropic effort defaults to `low`.

Settings also includes output controls for choosing how Speecher delivers text, including setup for typing directly into focused text fields. When virtual-keyboard paste is enabled, Speecher can optionally restore the previous clipboard contents after delivery.

Target context uses the focused application's accessibility data when available, including the caret, selection and nearby text. Screenshot context is off by default. When enabled for supported providers, it can send a screenshot with the cleanup request. Speecher omits screenshots for selection edits and secure fields.

Refinement styles:

- `Light cleanup`: applies always-on rules plus light cleanup. It stays close to the transcript while fixing punctuation, capitalization, spacing, obvious speech-to-text mistakes, minimal grammar accidents, and explicit corrections.
- `Balanced`: applies always-on, light, and balanced rules. It produces natural dictation that is clean enough to paste anywhere while staying close to what was said; it removes speech artifacts, lightly improves wording, infers simple obvious structure, and handles common corrections.
- `Strong polish`: applies always-on, light, balanced, and strong rules. It rewrites dictated speech into polished, useful text while preserving meaning; it may infer useful organization, consolidate overlap, repair clear insertions or moves, reduce rambling, and handle broad natural corrections.

Output style:

- Adaptive Markdown-compatible output renders normal prose as paragraphs, unordered lists as hyphen bullets, and ordered steps or rankings as numbered lists when that structure is explicit or allowed by the selected refinement style.
- Short simple lists stay inside a sentence when that reads naturally. Standalone ingredients, materials, supplies, items, or options lists prefer a lead-in plus hyphen bullets when the list is the main content or has several items.
- Spoken ordinal cues such as `first step`, `number three`, and `fourth step` are treated as ordered-list structure for procedures, recipes, checklists, rankings, and other obvious sequences.

Refinement level controls how much the transcript may be transformed. Output style controls how permitted structure is rendered. For example, `Light cleanup` still does not infer lists or headings, but it will render explicitly dictated structure clearly. `Balanced` may infer simple obvious lists. `Strong polish` may organize content more aggressively when that makes the result more useful. When rules conflict, Speecher favors always-on preservation rules, explicit user instructions, technical literals, and the least transformative interpretation.

Spoken corrections are applied inside the current capture before delivery. Phrases like `oops remove that`, `scratch that`, `I meant X not Y`, and `replace X with Y` are treated as edits according to the selected refinement style, then removed from the final text.

Technical text is preserved more literally. Commands, paths, URLs, environment variables, identifiers, inline code, config values, issue IDs, and verbatim errors may be wrapped in backticks when clearly dictated. Spoken symbols such as `slash`, `backslash`, `dash`, `underscore`, `dot`, `colon`, `pipe`, `equals`, `plus`, `at`, `hash`, brackets, braces, comma, semicolon, and ampersand are converted to literal characters when the context is technical.

## Credentials

### Gemini for speech and cleanup

In **Models → Gemini → Sign in with**, choose how Speecher reaches Gemini.

- **Antigravity CLI** uses the installed `agy` and its own sign-in. Run `agy login` to sign in, then use the refresh button in the Gemini panel to check your sign-in. Helium uses `gemini-api://gemini-helium`, which needs a Gemini API connection in the CLI. Other models use their names in `agy models`. Speecher gives the CLI a private temporary directory with the recording and any screenshot you opted to include. The CLI's own history settings apply.
- **CLI Proxy API** uses the server URL and server key shared with the other services. The server needs to offer the model on its Gemini API. Check `GET /v1beta/models` for availability.
- **Gemini API key** shares the [Google AI Studio key](https://aistudio.google.com/apikey) and server address with the Google Gemini speech service. Removing that service clears both. Direct requests use Google's [audio input](https://ai.google.dev/gemini-api/docs/audio) with a 20 MB limit including encoded audio, instructions and images.

Choosing a Gemini speech model also puts it first for cleanup. With cleanup enabled and the same model first for both jobs, Speecher applies your writing profile while transcribing. Text arrives after you stop. Pick a different cleanup model for a separate pass. Selection edits still have a review step.

To try the models selected under Gemini, run the following command. Add `--raw` to keep fillers and repetitions.

```sh
speecher transcribe --model gemini-ai --refine gemini-ai --cleanup medium --stdout --output none recording.wav
```

For Google's dedicated [Gemini Transcribe 1](https://ai.google.dev/gemini-api/docs/transcribe), add **Google Gemini** under **Models → More speech services → Add a service**, then select **Gemini Transcribe 1**. The default remains Gemini 3.5 Transcribe. This speech-only service keeps the CLI id `gemini`. It sends audio to `POST /v1beta/interactions` and uses a separate model for cleanup.

### GPT-6.3 Astra for speech

In **Models → Speech to text**, find **GPT-6.3 Astra** under **ChatGPT**.

- **ChatGPT plan** — Choose **Sign in and use** and finish in the browser, or [sign in with the Codex CLI or CLI Proxy API](#transcription). Astra becomes your first speech model. If ChatGPT is already signed in, choose **Use**. Desktop releases include OpenAI’s [Codex app server](https://developers.openai.com/codex/app-server/#auth), so you can use both features without installing Codex. Both Standard and Fast count against your plan allowance.
- **OpenAI API** — For separate API billing, choose **More speech services → Add a service → OpenAI API**. Enter your key and choose **GPT-6.3 Astra**. Fast costs twice the Standard rate.

When you switch to Astra for speech, Speecher also puts **GPT-6.3 Astra** first in **Models → Cleanup**. Your other cleanup services stay in order as backups. This choice applies even if **Clean up my words** is off.

Astra returns text after you stop speaking. With cleanup on and Astra first for both jobs, it transcribes and applies your writing profile in one request. Set **Thinking** on the cleanup row and **Speed** on the speech row. Choose another cleanup model and Astra only transcribes. The model you chose cleans up the transcript.

With cleanup off, Astra gives you the original words. Selection edits keep a separate review step. When Astra transcribes and cleans up a file in one request, it returns only the finished text. Use `--raw` for the original words.

Standard is the default. Astra has no Ultrafast tier. Each request can contain up to 20 minutes of speech and 50 MiB of inline audio.

To transcribe a file with Medium cleanup in one request, sign in and choose GPT-6.3 Astra as ChatGPT's cleanup model first.

```sh
speecher transcribe --model chatgpt-astra --refine openai --cleanup medium --stdout --output none recording.wav
```

### Text cleanup

- **ChatGPT plan** — Choose a model under **Models → Cleanup → ChatGPT**. The same sign-in covers ChatGPT's speech models. To sign in without changing models, open **ChatGPT** and choose **Continue with ChatGPT**.
- **OpenAI API key** — Before you set up ChatGPT, **Automatic** looks for `OPENAI_API_KEY` and then the key saved in Speecher. Once ChatGPT signs in by any method, Automatic stays on your plan, even if you sign out. On upgrade, Speecher asks you to sign in again if Automatic could have used a Codex login. This applies to macOS and Windows, where logins can survive in the system credential store, and to Linux when a Codex login file exists. If you used a key with Automatic, choose its source under **Text cleanup billing**. Explicit key and proxy choices stay in place.
- **Claude Code** — Install Claude Code and sign in there. Speecher starts the CLI while you speak and passes one transcript over standard input. Tools, slash commands and session persistence are disabled. The CLI handles its own authentication. See [Anthropic's terms for using Claude Code](https://code.claude.com/docs/en/legal-and-compliance#authentication-and-credential-use). Claude Voice continues to use its existing speech credentials.
- **CLI Proxy API** — Cleanup through a configured server uses its URL and server key. Without a server, ChatGPT cleanup uses the ChatGPT sign-in and Claude cleanup requires switching to Claude Code or configuring a server.

GPT-6.3 Astra uses the cleanup row's **Thinking** setting, with Low as its minimum. For a separate cleanup request, a saved Ultrafast preference uses Fast on Astra, and a public API key runs at Standard speed. ChatGPT's default text model is GPT-6 Luna.

For a Local Runner or an OpenAI-compatible server, choose None, Low, Medium or High under **Thinking**. The default is None. Anthropic-compatible servers ignore this setting.

For API-key requests, `OPENAI_ORG_ID` or `OPENAI_ORGANIZATION` is sent as the optional `OpenAI-Organization` header, and `OPENAI_PROJECT_ID` or `OPENAI_PROJECT` is sent as the optional `OpenAI-Project` header. The same values can be provided in the selected Codex credential store alongside `OPENAI_API_KEY`.

The app settings key is stored through QtKeychain when QtKeychain is available at build time. On Linux, QtKeychain uses the desktop keyring backend exposed by the session, such as Secret Service/libsecret-compatible keyrings on GNOME-like desktops or KWallet on KDE; on macOS it uses the system Keychain. If an older plaintext key exists in Qt settings, Speecher attempts to migrate it into the keyring and remove the plaintext setting. If no keyring backend is available or the keyring is locked, saving the app settings key fails instead of silently writing a new plaintext API key.

Claude schema-only diagnostics can be enabled with:

```sh
SPEECHER_DEBUG_CLAUDE_SCHEMA=1 ./build/speecher
```

Speecher mirrors Claude Code's voice stream parameters for Deepgram Nova-3, including typed interim transcripts, and reads the installed Claude Code version at runtime for the voice stream user agent. Typed interims are enabled by default and can be disabled for debugging with:

```sh
SPEECHER_CLAUDE_FORWARD_INTERIMS_TYPED=0 ./build/speecher
```

The diagnostic path records message types and schema keys only.
