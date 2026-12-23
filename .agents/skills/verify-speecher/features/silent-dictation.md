# Silent dictation

The user presses the Silent dictation shortcut, or runs `speecher toggle --silent`, and moves their lips. The camera comes on, the popup shows a camera icon and follows the mouth, and the words appear as they are read. When they stop, the words go through the same cleanup and paste as any dictation.

## How to get to it (user POV)

- Models → Silent dictation → Download (433 MB).
- Settings → Shortcuts → Silent dictation, unset by default.
- CLI: `speecher toggle --silent`, `speecher start --silent`.

## Driving it

Needs a camera, the model and a build with local speech (`-DSPEECHER_WITH_LOCAL_SPEECH=ON`, or any package). It uses no stub, so it runs the same on a release build.

1. Start a Testbed desktop with `devices: {"camera": true}`. Linux desktops and `win11` have one; `macos-vm` doesn't.
2. Get a video of one person facing the camera whose words you know. The State Department's video messages on archive.org are in the public domain and work well. Strip the sound, so nothing else can explain the words: `ffmpeg -i talk.mp4 -an -r 30 -vf scale=1280:720 silent.mp4`.
3. Push it, and play it with `testbed_camera`.
4. Put the model in the instance's `models` folder in the app data directory, or download it on the Models page.

| Action | Command | Proof |
| --- | --- | --- |
| Without the model | `speecher toggle --silent` | the popup says it needs its model and offers Models; no camera light |
| Dictate | `speecher toggle --silent`, wait 12 s, the same again, then `speecher last` | most of the words said in the video, in order |
| Popup | a screenshot while listening | the camera icon, a moving range, and the words so far |
| No face | play a video of an empty room | the popup says `Can't see your face` |
| Nothing said | play a video of someone sitting still, toggle twice | `No words were read.` and nothing pasted |
| Microphone | `pactl list source-outputs` while it listens | no Speecher in it |

## Gotchas

- The raw words have no capitals or punctuation. Cleanup adds them.
- The first preview comes after about a second of moving lips; a phrase is settled once the mouth rests for a second.
- The log names the camera format, and as the camera closes, how many pictures it was too slow for (`skipped=`). It never has the words. Wrong words with many skipped are the computer's speed, not the reading: check on more cores.
