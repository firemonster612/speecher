.pragma library

// Rows for This computer on Models, all but its models in its panel. The
// acceleration, the graphics card and the folder are custom: their state comes from Models.
var rows = [
    { id: "localModelBrowser", page: "models", view: "speech", section: "Speech models", kind: "custom",
      label: "Speech models", help: "Models run on this computer, with no account and no network once downloaded.",
      // A build without transcribe.cpp (SPEECHER_WITH_LOCAL_SPEECH off)
      // has no Local Model service to run them.
      notInBuild: "This build of Speecher can't run local models",
      notInBuildHelp: "Speecher's packages and installers include local speech. A build from source needs SPEECHER_WITH_LOCAL_SPEECH turned on.",
      getBuild: "Download Speecher",
      keywords: "download library whisper parakeet moonshine qwen cohere voxtral delete speed test use model offline" },

    { id: "localIdleUnload", page: "models", panel: "computer", section: "Performance and storage", kind: "choice", control: "select",
      label: "Unload the model when idle", help: "Frees memory. The next dictation loads it again while you speak.",
      keywords: "memory ram free unload idle timeout",
      options: [
          { id: "1", label: "After 1 minute" },
          { id: "10", label: "After 10 minutes" },
          { id: "60", label: "After 1 hour" },
          { id: "0", label: "Never" }
      ] },
    { id: "localAcceleration", page: "models", panel: "computer", section: "Hardware", kind: "custom",
      label: "Acceleration", help: Qt.platform.os === "osx"
          ? "For everything not set below. Automatic uses the graphics card, then the CPU. Who's speaking uses the NPU first, and nothing else runs on it."
          : "For everything not set below. Automatic uses the fastest graphics card, then the NPU, then the CPU. Who's speaking uses the NPU first.",
      runningHelp: "The loaded model is running on %1.",
      keywords: "npu ryzen ai intel core ultra apple neural engine gpu cuda vulkan metal rocm cpu backend hardware speed" },
    { id: "localGraphicsCard", page: "models", panel: "computer", section: "Hardware", kind: "custom",
      label: "Graphics card", help: "The card this acceleration runs on.",
      keywords: "gpu device card nvidia amd intel" },
    { id: "dictationRunsOn", page: "models", panel: "computer", section: "Hardware", kind: "custom",
      label: "Dictation",
      keywords: "gpu cpu npu hardware device acceleration dictation speech to text" },
    { id: "recordingFirstRunsOn", page: "models", panel: "computer", section: "Hardware", kind: "custom",
      label: "Meetings, during the call",
      keywords: "gpu cpu npu hardware device acceleration meeting live" },
    { id: "recordingSecondRunsOn", page: "models", panel: "computer", section: "Hardware", kind: "custom",
      label: "Meetings, after the call",
      keywords: "gpu cpu npu hardware device acceleration meeting second" },
    { id: "recordingSpeakersRunsOn", page: "models", panel: "computer", section: "Hardware", kind: "custom",
      label: "Who's speaking",
      keywords: "gpu cpu npu hardware device acceleration meeting diarization speakers" },
    { id: "localModelFolder", page: "models", panel: "computer", section: "Performance and storage", kind: "custom",
      label: "Model folder", help: "Where downloaded models are kept.", actionLabel: "Open model folder",
      keywords: "folder directory storage disk path files location" }
];
