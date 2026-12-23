---
name: verify-speecher
description: Build, launch and drive the real Speecher app (the daemon, the `speecher` CLI, the Qt Quick main window, the dictation popup, the tray, paste into other apps) on Linux, macOS and Windows. Use to prove a runtime or UI change works in the real app.
---

# Verify Speecher

The daemon hosts the Qt Quick UI, and the CLI talks to it over a local socket. Each test instance has its own settings, data and socket, so use the helper for every command.

- `spe`: Linux and macOS. Builds in `build-verify/` (gitignored), runs under `/tmp/spe-<name>/`, keeps evidence in `/tmp/verify-speecher/evidence/<name>/`.
- `windows/spe.ps1`: Windows, from an installer.
- `paste-target.qml`: a text box for dictation to paste into (`spe target`).

```sh
S=.agents/skills/verify-speecher/spe   # from the checkout root; elsewhere, set SPE_REPO
```

Read `src/frontend/quick/DESIGN.md` before judging a page.

## Pick a route

| Platform | Needs | Dictation |
| --- | --- | --- |
| Linux, offscreen | Qt 6.9+ with ShaderTools, the README's build packages, the Qt SQLite driver | stub, full flow |
| Linux, Plasma desktop | the same, on a disposable VM with a logged-in Plasma session | stub, popup, tray, paste |
| macOS | a Mac or VM with Qt from aqt and Ninja | stub |
| Windows | a VM and a `windows-release` CI installer | none: release builds carry no stub |

The offscreen Linux route covers most changes. Use a desktop for the popup, tray, shortcuts and paste.

## Launch

### Linux, offscreen

```sh
$S build          # cmake + ninja into build-verify/, E2E hooks on, tests off
$S up             # instance "verify", main window open offscreen; --daemon opens none
$S doctor         # check the build, state and stub before driving
```

`up` prints `spe-verify ready` once the daemon answers and, without `--daemon`, the main window has painted. It fails after 30 s and names the logs. It wipes `/tmp/spe-<name>` first, so every launch starts from the baseline.

- The instance gets Claude and Codex homes of its own, on every platform, so it can't use your sign-ins. On Linux its `HOME` is a throwaway too.
- `SPE_INI` adds seed settings: `SPE_INI=$'[ui]\ntheme=dark' $S up`. Keys are in `src/core/settings/SettingsKeys.h`.
- `SPE_WAV=<speech.wav>` plays a recording as the microphone instead of silence, which moves the popup's animation.
- The `e2e-stub` providers turn every dictation and file into `The quick brown fox jumps over the lazy dog and keeps going.`
- Run two instances side by side with `SPE_NAME=b $S up`, and the same `SPE_NAME` on every later call.

### Linux, Plasma desktop

Run `spe` as the user logged into Plasma, with `SPE_DESKTOP=1 $S up`. It joins that session's display and D-Bus, so the tray, KGlobalAccel and AT-SPI see the app. It opens real windows, so use a VM.

### macOS

```sh
python3 -m venv ~/venv && ~/venv/bin/pip install aqtinstall ninja
~/venv/bin/aqt install-qt mac desktop 6.11.3 clang_64 -m qtmultimedia qtshadertools qtwebsockets -O ~/Qt
PATH="$HOME/venv/bin:$PATH" $S build && $S up && $S doctor
```

`SPE_QT` overrides `~/Qt/6.11.3/macos`. Settings live in the CFPreferences domain that `$S conf` prints. The release DMG is arm64 only.

### Windows

1. Download `windows-release` from a `release.yml` run whose head SHA is the commit under test: `gh run download <id> -n windows-release`.
2. Copy the installer and `windows/spe.ps1` (to `C:\spe\spe.ps1`) onto the VM. Set `$env:SPE_USER` when the desktop user isn't `admin`; that user must be logged in.
3. `& C:\spe\spe.ps1 install <installer>`, then `up`, then `doctor`, which prints the version. Check its `+g<sha>` against the commit.

Start one instance at a time: `up` takes any Speecher that appears while it waits for its own. Drive features that need no provider: vocabulary, settings pages, search, appearance.

### CI routes

Pushing a branch starts public workflow runs, so ask first.

- `ui-capture/<name>` runs `ui-capture.yml`: every settings page and setup step on macOS and Windows, light and dark, as artifacts.
- `e2e/<name>` runs `mac-update-e2e.yml`: the Sparkle update flow.
- `tests/e2e/linux-tray/run.sh` drives the tray over D-Bus in a virtual KWin.

## Doctor

`$S doctor` (or `spe.ps1 doctor`) checks the recorded process, prints the version and state, and on Linux and macOS fails unless `e2e-stub` is usable. It can't see a frozen UI; take a screenshot for that.

## Drive

Start with the [feature map](features/README.md).

- `$S cli <args>` runs the real `speecher` against the instance.
- `$S shot <name> [command]` runs a command that shows the main window (default `settings`) and saves a picture of it.
- `$S log` shows `state changed state=...` and `deliverFinal length=...`.
- `$S conf` prints the saved settings.
- Linux desktop: sidebar entries are AT-SPI `page tab` elements with their visible names.
- macOS: accessibility ids are the QML object names (`...vocabularyAdd`). Controls enter the tree once scrolled into view.
- Windows: click by pixel from a fresh screenshot.

## Evidence

Capture the action, the resulting state and the side effect in settings or the target app. Drive the real path: CLI, window, tray or shortcut. Seed settings before launch, never while the app runs. `$S shot` and `$S down` save to `/tmp/verify-speecher/evidence/<name>/`, which outlives cleanup; reusing an instance name overwrites it.

## Cleanup

`$S down` (or `spe.ps1 down`) stops what `up` recorded and removes the instance's data. `$S down` copies the log to evidence first; on Windows, copy what you need yourself. Run it after failed attempts too.

## Known traps

- **`speecher status` prints `idle` when nothing runs.** Use `doctor` to tell whether the instance is up.
- **The app outlives `dbus-run-session`.** `spe down` kills the whole group; killing the wrapper by hand leaves the daemon running.
- **A window command with no display aborts silently** with exit 134. `$S cli` sets offscreen; set `QT_QPA_PLATFORM` if you call the binary directly.
- **macOS dev builds use the install rpath**, so they need `DYLD_FRAMEWORK_PATH`, which `spe` sets. A dyld crash leaves a system dialog over the next run; click Ignore.
- **Sparkle's keys are not per instance on macOS.** They go to the bundle domain `io.github.firemonster612.speecher`.
- **On Windows, Speecher's pipe answers only its own user.** From a SYSTEM shell, go through `spe.ps1`.
- **A silent Windows install launches Speecher** unless you pass `/VERIFYINSTALL=1`, as `spe.ps1` does.
- **Enter doesn't save a vocabulary entry.** Scroll to the form's Add button.
- **The stub cannot record calls.** `speecher meetings start --mic-only` exits 1.
- **Keep run dirs short.** A long runtime dir overflows the socket path limit.
