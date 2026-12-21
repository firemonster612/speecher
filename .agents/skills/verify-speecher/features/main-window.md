# Main window

Home opens after setup. The flat sidebar lists Home, History, Transcribe files and Recordings, then Writing, Vocabulary and Models. Settings at the bottom opens the modal `SettingsDialog` over the current page. Its pages are General, Shortcuts, Popup, Audio, Pasting, Privacy & data and About.

## Sub-features

- `open` and `sidebar` cover the main window and its seven pages.
- `settings` covers the modal dialog and returning to the underlying page.
- `search` finds a setting by name.
- `theme` covers System, Light and Dark in General.
- `about` covers the version, update channel and What's new.

## How to get to it (user POV)

Launch Speecher, choose Settings in the tray, run `speecher settings` or launch with `--show-settings`. These bring the window forward. Use the Settings button at the foot of the sidebar for the dialog.

## Driving it

Start with the [baseline](README.md). Use the desktop for clicks. On Linux, select a `page tab` by name. On macOS look for an `AXRadioButton`. On Windows use the latest screenshot.

| Action | Command or control | Proof |
| --- | --- | --- |
| Show Home | `$S shot main-light` after a fresh launch | Home is selected and all seven rows are visible. |
| Switch pages | Choose History, then Vocabulary | The selection and title move together. |
| Open Settings | Click Settings below the model status | General opens over Vocabulary on first use. Look contains Theme, Colors and Layout. |
| Switch theme | In General, choose Dark | The window darkens. On Linux, `$S conf` contains `theme=dark` under `[ui]`. |
| Check the build | Choose About, then What's new | About shows the version and update channel. What's new has a Back to About link. |
| Return | From What's new, press Escape twice | The first press returns to About. The second closes Settings and reveals Vocabulary. |
| Search | Press Ctrl+K or Cmd+K on macOS, search for Theme and open that result | Settings opens at Theme in General. |
| Close Main | Close the window, then run `$S doctor` | It still passes: the daemon answers without a window. |

For a second capture on Linux, leave the first instance running and use a separate name.

```bash
SPE_NAME=dark SPE_INI=$'[ui]\ntheme=dark' $S up
SPE_NAME=dark $S doctor
SPE_NAME=dark $S shot main-dark
SPE_NAME=dark $S down
```

## Gotchas

- `$S shot` captures the current main window about two seconds after showing it. The offscreen grab here is 800 × 800. It excludes the separate dictation popup.
- Settings remembers its last page. After an upgrade, What's new can cover Home. Close it with the dialog's ×.
- Offscreen, Home can report "No microphone found" even when CLI dictation works with the test WAV. Check hardware readiness on a desktop.
