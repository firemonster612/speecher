.pragma library

// The Meetings page's rows: the recorder, which search lands on, what a
// recording runs with, where it saves, and how it records. Its wording
// beyond them is pages/meetings/MeetingWords.js's.
var rows = [
    { id: "recordingControl", page: "meetings", section: "", kind: "custom",
      label: "Record a meeting",
      help: "Records your microphone and what your computer plays, and writes what's said to a file as it goes. Nothing is pasted.",
      keywords: "record call meeting start stop transcript minutes interview" },
    { id: "recordingSources", page: "meetings", section: "While it records", kind: "choice", control: "segmented",
      label: "Record",
      help: "Call audio is everything your computer plays, so mute music first.",
      fixedHelp: "This computer can't capture what it plays, so meetings take your microphone only.",
      keywords: "system audio speakers them microphone only mic sources",
      options: [
          { id: "both", label: "Microphone and call audio" },
          { id: "mic", label: "Microphone only" }
      ] },
    { id: "recordingProfile", page: "meetings", section: "While it records", kind: "custom",
      label: "Writing profile",
      help: "Its vocabulary spells names and terms, and its cleanup and rules shape the transcript.",
      keywords: "profile vocabulary words spelling terms names rules tone" },
    { id: "recordingCleanUp", page: "meetings", section: "While it records", kind: "toggle",
      label: "Clean up the transcript",
      help: "After the call, removes filler words and fixes misheard ones.",
      keywords: "refine refinement cleanup polish filler words llm ai prompt" },
    // Set on Models, with the rest of the models.
    { id: "recordingService", page: "models", view: "speech", section: "Meetings", kind: "custom",
      label: "Model during meetings",
      help: "Writes the words as people talk.",
      keywords: "meeting call live transcription model local cloud during" },
    { id: "recordingSecond", page: "models", view: "speech", section: "Meetings", kind: "custom",
      label: "Model after meetings",
      help: "Goes over the whole call again and fixes mistakes.",
      keywords: "meeting call final second pass accurate transcription model after" },
    { id: "recordingDetectCalls", page: "meetings", section: "Calls", kind: "toggle",
      label: "Tell me when a call starts",
      help: "Speecher sees which app is using your microphone. It doesn't listen until you start.",
      keywords: "detect notice call notification slack teams zoom discord google meet automatic record" },
    // A row an app, from Settings' list.
    { id: "recordingCallApps", page: "meetings", section: "Calls", kind: "custom",
      label: "When an app's call starts",
      help: "Ask, record by itself, or ignore it, for each app.",
      keywords: "slack microsoft teams zoom discord google meet ask automatic ignore",
      options: [
          { id: "ask", label: "Ask me" },
          { id: "record", label: "Record by itself" },
          { id: "ignore", label: "Ignore" }
      ] },
    { id: "recordingCallEnd", page: "meetings", section: "Calls", kind: "choice", control: "select",
      label: "When the call ends",
      help: "For a meeting recorded during a call.",
      keywords: "stop end finish hang up leave",
      options: [
          { id: "stop", label: "Stop after 15 seconds" },
          { id: "ask", label: "Ask me" },
          { id: "keep", label: "Keep recording" }
      ] },
    { id: "recordingVoices", page: "meetings", section: "Speakers", kind: "toggle",
      label: "Remember voices",
      help: "People you name are recognized in later meetings. Their voices are stored encrypted, only on this computer.",
      keywords: "voice print fingerprint recognize speaker people names forget biometric" },
    { id: "recordingFolder", page: "meetings", section: "Save transcripts", kind: "custom",
      label: "Folder",
      help: "Each meeting gets its own files, named by its name and when it started.",
      keywords: "folder directory location documents path files save transcripts in" },
    { id: "recordingFormat", page: "meetings", section: "Save transcripts", kind: "choice", control: "segmented",
      label: "File format",
      help: "Markdown and plain text hold the same lines, [00:01:23] me: …. History exports JSON too.",
      keywords: "markdown md txt plain text extension",
      options: [
          { id: "md", label: "Markdown" },
          { id: "txt", label: "Plain text" }
      ] },
    { id: "recordingKeepAudio", page: "meetings", section: "Save transcripts", kind: "toggle",
      label: "Keep the audio",
      help: "Saves one file beside the transcript, you on the left and the call on the right, so you can play a line back. It grows as you record. It stays until you delete the meeting, whatever Privacy & data keeps for dictations. About 30 MB an hour.",
      micOnlyHelp: "Saves your microphone's audio beside the transcript, so you can play a line back. It grows as you record. It stays until you delete the meeting, whatever Privacy & data keeps for dictations. About 30 MB an hour.",
      keywords: "audio sound save m4a play back retention days delete" },
    { id: "recordingPill", page: "meetings", section: "While it records", kind: "toggle",
      label: "Show the meeting popup",
      help: "A small bar at the bottom of the screen with who is talking, Pause and Stop. Screen shares show it too.",
      keywords: "recording pill indicator overlay popup pop-up hide screen share visible call" },
    // The page adds what counts as speaking (MeetingWords.js).
    { id: "recordingAutoStop", page: "meetings", section: "While it records", kind: "choice", control: "select",
      label: "Stop after silence",
      help: "Ends a recording you forgot, once neither side has spoken for this long.",
      keywords: "auto stop silence quiet forgot timeout minutes",
      options: [
          { id: "5", label: "5 minutes" },
          { id: "15", label: "15 minutes" },
          { id: "30", label: "30 minutes" },
          { id: "60", label: "An hour" },
          { id: "0", label: "Never" }
      ] },
    { id: "meetingList", page: "meetings", section: "Your meetings", kind: "custom",
      label: "Your meetings",
      help: "Every meeting you recorded, newest first. Search finds what was said.",
      keywords: "past recordings meetings transcripts history open read export search" }
];
