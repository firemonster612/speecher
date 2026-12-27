# File transcription

The user drops audio or video files into Transcribe files, picks a writing profile and services, and gets text or subtitles back. The same thing runs without a window from the CLI, printing results or saving `<name>-transcribed.txt` beside each file.

## Sub-features

- `window`: the Transcribe files page (Configure, Transcribe, Export).
- `headless`: `speecher transcribe --headless`, text to stdout or files.
- `json`: one JSON object per file, then a summary.
- `subtitles`: `--srt` / `--vtt` (needs a local model that times segments).
- `stdin`: `-` reads audio from stdin.

## How to get to it (user POV)

- Sidebar: Transcribe files.
- File manager: Open with Speecher.
- CLI: `speecher transcribe <files>` (window), or with `--stdout`, `--json` or `--output <folder>` (no window).

## Driving it

Preconditions: baseline (`up --daemon` is enough for headless). Needs the stub, so Linux and macOS. Make an input:
`python3 -c 'import wave;w=wave.open("/tmp/spe-verify/clip.wav","wb");w.setnchannels(1);w.setsampwidth(2);w.setframerate(16000);w.writeframes(bytes(64000));w.close()'`

| Action | Command | Proof |
| --- | --- | --- |
| Headless text | `$S cli transcribe --headless --stdout /tmp/spe-verify/clip.wav` | stdout is `The quick brown fox jumps over the lazy dog and keeps going.` and the exit code is 0. Progress and the saved path go to stderr. |
| Saved file | `$S cli transcribe --headless --output /tmp/spe-verify /tmp/spe-verify/clip.wav` | stderr ends `saved /tmp/spe-verify/clip-transcribed.txt`; the file holds the refined sentence |
| Headless JSON | `$S cli transcribe --json --output none /tmp/spe-verify/clip.wav` | `{"file":...,"ok":true,"text":"The quick brown fox..."}`, then `{"failed":0,"files":1,"succeeded":1,"summary":true}` |
| Open in window | `$S shot transcribe transcribe /tmp/spe-verify/clip.wav` | the PNG shows Transcribe files, step Configure, `clip.wav` listed |
| Run in window (desktop) | after `$S cli transcribe /tmp/spe-verify/clip.wav`, click `Transcribe` | after about 10 s, step Export with the refined sentence and "Saved to /tmp/spe-verify/clip-transcribed.txt"; `Copy all` and `Export all` appear |

### One-pass backup

With an authorized Gemini connection, put a speech service missing its key first, Gemini Helium second and Helium first for cleanup. Transcribe a spoken WAV. The result should credit Gemini, show the cleaned text and omit **As spoken**. Select a different cleanup model for a separate pass and check that **As spoken** returns the original words.

Check a whole-phrase vocabulary replacement with separate cleanup. **As spoken** should still reveal the original phrase when the replacement skips cleanup. Then put Gemini first with a working backup and use a signed-out test CLI. Verify the backup receives the WAV once. A failure after the CLI receives the recording must not replay it to the backup.

## Gotchas

- `--model e2e-stub` is rejected as unknown. Leave `--model` out; the seeded settings pick the stub.
- Headless runs in the CLI process. `$S cli` supplies the stub environment. Check stdout and the saved file directly. This run adds no file entry to the daemon’s [History](history.md).
- With no display and no `QT_QPA_PLATFORM`, the windowed `transcribe <files>` aborts with exit 134 and no message. `$S cli` sets offscreen.
- `--srt`/`--vtt` can't work with the stub, which has no timings.
- The transcript text on the Export step isn't in the accessibility tree. Wait for `Copy all`, and prove the text with a screenshot or the saved file.
- `speecher start` during a file transcription is refused: "Dictation is unavailable while files are being transcribed."
