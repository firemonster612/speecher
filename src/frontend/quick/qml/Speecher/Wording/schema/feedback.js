.pragma library

// figure: an animation of its own over a pill, which needs graphics that run
// shaders.
var popupStyles = [
    { id: "ridges", label: "Ridges" }, { id: "bars", label: "Level bars" },
    { id: "cut", label: "The Cut", figure: true }, { id: "exposure", label: "Exposure", figure: true },
    { id: "hotEcho", label: "Hot Echo", figure: true }, { id: "trace", label: "Trace", figure: true }
];

var rows = [
    { id: "popupStyle", page: "popup", section: "Style", kind: "custom",
      label: "Popup style",
      noShadersHelp: "More styles need graphics acceleration, which isn't available on this computer.",
      options: popupStyles,
      keywords: "voice display boring mode popup look theme animation gallery waveform level bars meter ridges wave light glow plain simple calm" },
    { id: "showStatusPill", page: "popup", section: "What you see while you dictate", kind: "toggle",
      label: "Show status pill", help: "The time, Pause and Cancel stay under the animation.",
      offHelp: "Point at the animation for the time, Pause and Cancel. They also show while paused.",
      enabledWhen: { id: "popupStyle", equals: popupStyles.filter(s => s.figure).map(s => s.id) }, needsShaders: true,
      disabledHelp: "This popup style always shows the time, Pause and Cancel.",
      keywords: "timer clock elapsed buttons controls hover hide animation reactor" },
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
      // Said when the popup's style has an animation of its own.
      figureHelp: "This popup style ends with its animation, and stays only to say something you need to know.",
      min: 0, max: 5000, step: 50, unit: "ms", keywords: "receipt dismiss timeout" },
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
