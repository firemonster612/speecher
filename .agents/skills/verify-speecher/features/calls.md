# Noticing calls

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

## Gotchas

- The stub can't record calls. Point `[stt] services` at `endpoint` and `[endpoint] speech\baseUrl` at a local server that answers `{"text": "…"}`.
- Speecher goes by the program's file name, so the copy of `pacat` must be called `slack`.
- A monitor source is not a microphone: `-d spk.monitor` must not be noticed.
