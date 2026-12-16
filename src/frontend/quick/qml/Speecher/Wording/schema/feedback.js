.pragma library

var rows = [
    { id: "showLiveText", page: "popup", section: "What you see while you dictate", kind: "toggle",
      label: "Show live text while you speak", help: "The popup shows your latest words as they are heard.",
      // Said when the speech service in use only sends text at the end.
      afterStopHelp: "%1 sends its text after you stop, so the popup shows it then.",
      keywords: "preview transcript overlay" },
    { id: "showRefinementText", page: "popup", section: "What you see while you dictate", kind: "toggle",
      label: "Show live text during refinement", help: "Watch the cleaned-up text arrive before it is pasted.",
      noRefinerHelp: "No service cleans up, so there is no cleaned-up text to show.",
      keywords: "streaming preview cleanup" },
    { id: "previewWords", page: "popup", section: "What you see while you dictate", kind: "slider",
      label: "Live text length", help: "Words the popup keeps in view: up to 8 fit on one line, up to 20 on two, more on three.",
      min: 4, max: 30, step: 1, unit: "words", keywords: "words count", enabledWhen: { id: "showLiveText", equals: true },
      disabledHelp: "Turn on live text above to set its length." },
    // Core stores 0 to 5 seconds; 0 doesn't show it.
    { id: "resultDuration", page: "popup", section: "What you see while you dictate", kind: "slider",
      label: "Show the result for", help: "How long the popup stays after pasting. Set it to 0 to not show it.",
      min: 0, max: 5000, step: 50, unit: "ms", keywords: "receipt dismiss timeout" },
    // Core's boringMode: true shows the level bars.
    { id: "boringMode", page: "popup", section: "What you see while you dictate", kind: "custom",
      label: "Voice display", help: "How the popup shows your voice while you dictate.",
      options: [ { id: "ridges", label: "Ridges" }, { id: "bars", label: "Level bars" } ],
      keywords: "boring mode popup waveform level bars meter ridges range wave light animation plain simple calm" },
    { id: "recordingPill", page: "popup", section: "What you see while you dictate", kind: "toggle",
      label: "Show a pill while recording a call",
      help: "A small pill with the time and Stop stays at the bottom of the screen while a recording runs. Screen shares show it too.",
      keywords: "recording pill indicator overlay popup screen share visible call" },
    { id: "playSounds", page: "audio", section: "", kind: "toggle",
      label: "Play start and stop sounds", help: "A soft chime when dictation starts and stops.",
      keywords: "audio chime beep" },
    // Any, all or none of its options; a muffle needs PipeWire.
    { id: "whileDictating", page: "audio", section: "", kind: "multi",
      label: "While you dictate", help: "What happens to other sound until you stop. Your microphone is never changed.",
      options: [ { id: "pause", label: "Pause media" },
                 { id: "muffle", label: "Muffle other audio", needs: "canMuffleAudio" } ],
      keywords: "pause media music spotify youtube mpris muffle duck lower quiet volume underwater drown background sound" }
];
