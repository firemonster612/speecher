# Noticing and recording calls

Speecher notices when Slack, Teams, Zoom, Discord or Google Meet in a browser holds the microphone, asks in a notification, and sees to the recording when the call ends. This recipe is for Linux; macOS and Windows have none yet.

## Set up

The offscreen instance has its own `XDG_RUNTIME_DIR` and D-Bus, so give it a sound server and a notification service of its own. Never use your session's.

1. `$S up --daemon`. Seed `[recording]` keys with `SPE_INI`, such as `callApps="{\"zoom\":\"record\"}"` or `callEnd=ask`.
2. With `XDG_RUNTIME_DIR=/tmp/spe-verify/run`, start `pipewire`, `wireplumber` and `pipewire-pulse`. Speecher connects within 5 seconds.
3. Make a microphone: `pactl load-module module-null-sink sink_name=spk`, then `pactl load-module module-remap-source source_name=mic master=spk.monitor`.
4. Take `DBUS_SESSION_BUS_ADDRESS` from the app's `/proc/<pid>/environ` and run `dunst` with it on an Xvfb display.

## Drive

| Flow | Do | Expect |
| --- | --- | --- |
| Ask | `cp /usr/bin/pacat /tmp/slack && /tmp/slack --record -d mic > /dev/null` | after 3 s, "Slack huddle started" with two buttons |
| End | stop `slack` | the call ends 10 s later; a recording started during it stops 15 s after that |
| Google Meet | a page titled `Meet – abc-defg-hij` that calls `getUserMedia` | "Google Meet call started"; another title before that is no call |

`dunstctl context` presses a button, through the `dmenu` command in dunst's config.

## Record a call with real models

Shows who says what, with nothing sent anywhere. It needs a build without the stub.

1. Set up the sound server above, with one more null sink. Make the microphone from its monitor, so the call isn't also you: `master=quiet.monitor`. Make `spk` the default sink.
2. Link `nemotron-3.5-asr-streaming-0.6b-Q8_0.gguf` and `Nemotron-3-Diarization-Q8_0.gguf` into the instance's `models` folder, under `XDG_DATA_HOME`. Speecher takes a file of the right size as downloaded.
3. Seed `[stt] language=auto` and `[recording] first="{\"service\":\"local\",\"model\":\"nemotron\"}"`.
4. `$S cli meetings start --to /tmp/call.md`, `paplay -d spk <build>/_deps/transcribe-src/samples/nemotron3-diar-8spk-mix.wav`, then `$S cli meetings stop`.

To see a voice remembered, build with `-DSPEECHER_WITH_QUICK_CLEANUP=ON` (Rust) and link CAM++ into `models` as `campplus-voices.onnx` (`voiceModel()` in `src/core/LocalModelCatalog.cpp` has its address). Play two people for 10 s each, press a name in the live lanes, type one and keep Remember this voice on. Stop, then record a second call with other recordings of the same people: their names replace Speaker 1 and 2 after 5 to 20 s of each, and Meeting settings › Speakers lists them. Meetings opens the second meeting as it stops, with both names and no question. Press a name: "Is this <name>?" asks. No makes them a number again, with a "Name Speaker 1" button under the lanes. Someone who only may be a person you named has the question under the lanes at once.

The popup's pill opens upward with its chevron, which stays under the pointer. A dictation takes the pill's place, with a "Recording" chip and Stop over it, until the dictation is over. To see just this, `$S cli meetings start --mic-only` with `SPEECHER_AUDIO_WAV` needs no sound server.

The eye on the popup's pill hides it until the next recording. Turning Show the meeting popup off and on in Meeting settings brings it back sooner.

To see a transcript cleaned up, set `[recording] cleanUp=true`, `[refinement] enabled=true` and `services="{\"order\":[\"anthropic\"]}"`, with a [Claude sign-in](dictation.md#claude-dictation-linux). This sends the sample's transcript to that service. After the stop, the meeting says it is being cleaned up, then shows Cleaned up and As spoken; the file has the refined lines, with the same speakers and times.

To see a crash, `kill -9` the app mid-call and start it again. Meetings offers Finish it and Keep recording.

Expect a line for each of Speaker 1 to Speaker 8 within 45 s, each in a language of its own but for the two in English, and Speaker 1 again at 0:51.

On an Apple Silicon Mac, telling speakers apart runs on the Neural Engine, live and after the call. `speecher.log` says `telling speakers apart: Core ML plans 6000 of 6553 operations for the Neural Engine` once, with its own first number, and `telling speakers apart left the NPU` or `The NPU can't tell speakers apart` where it fell back. A virtual machine has no Neural Engine, so there Speecher neither shows it nor downloads its model.

## Gotchas

- With the spoken language on English, most of that sample is left out: it is in eight languages.
- The stub can't record calls. Point `[stt] services` at `endpoint` and `[endpoint] speech\baseUrl` at a local server that answers `{"text": "…"}`.
- Speecher goes by the program's file name, so the copy of `pacat` must be called `slack`.
- A monitor source is not a microphone: `-d spk.monitor` must not be noticed.
