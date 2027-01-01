# Speecher feature map

Run from the checkout. See the [launch guide](../SKILL.md) for each platform.

## Baseline

- Linux and macOS use `$S up`, then `$S doctor`. Expect instance `verify`, state `idle`, setup complete, E2E stub for speech and refinement, empty Vocabulary and History, and text retention on. Home opens unless you pass `--daemon`.
- On a Plasma desktop VM, run as the desktop user and set `SPE_DESKTOP=1` at launch. Check the tray for the microphone icon.
- On Windows, run `& C:\spe\spe.ps1 up`, then `& C:\spe\spe.ps1 doctor`. The release installer has no stub. Close What's new if it covers Home.

The sidebar lists Home, History, Transcribe files and Meetings, then Writing, Vocabulary and Models. Settings at the bottom opens a modal dialog over the page. It lists General, Shortcuts, Popup, Audio, Pasting, Privacy & data and About.

## Features

| Flow | What to verify |
| --- | --- |
| [Dictation](dictation.md) | Start, stop, read back and cancel. Check [Gemini](dictation.md#gemini-dictation-linux) and [Claude](dictation.md#claude-dictation-linux) dictation with each Sign-in Method. Check the popup, paste, tray and shortcut on a desktop. |
| [File transcription](file-transcription.md) | Transcribe a WAV into text or JSON and open it in Transcribe files. |
| [Main window](main-window.md) | Navigate the sidebar, open Settings, search, switch themes and check the build. |
| [Vocabulary](vocabulary.md) | Add terms, reject duplicates and check both the saved entries and the page. |
| [History](history.md) | Find a dictation by text, kind and date. Compare its delivery outcome with the page. |
| [Noticing and recording calls](calls.md) | A call app takes the microphone: the question, its buttons, and the recording's end. A call with real models: who speaks, naming them, and knowing their voices in the next. |

The Gemini recipe covers the Gemini, ChatGPT and Claude sign-in panels. Setup has no recipe yet.

## Conventions

- Set `S=.agents/skills/verify-speecher/spe` from the checkout root. On Windows set `$W = 'C:\spe\spe.ps1'` and invoke it with `& $W`.
- Seed only before launch. Drive real entry points and report any you could not reach.
- Capture the command, output and exit status. For a UI action, capture the window before and after the click. Confirm stored changes with a second view, such as `$S conf`.
- Save local evidence under `/tmp/verify-speecher/evidence/<name>/`. Run `$S down` or `& $W down` for every instance, including failed launches.
