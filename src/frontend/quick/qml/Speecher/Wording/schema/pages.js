.pragma library

// The app's pages. Main's sidebar lists those without dialog, in order: the
// pages for what was said (Home, History, Transcribe files, Recordings),
// then the pages that set dictation up. Settings opens a dialog over the
// window that lists the pages with dialog: true, in order. subtitle is the
// line of explanation under a page's title.
//
// A dialog page may have folds: views that take the page's place, under a
// way back to it, for rows few people change. Each fold is a row at the foot
// of its page (FoldRow), and rows in it carry fold: "<id>". A fold with needs
// is there only on a computer that has it, as a row's needs say.
//
// aliases are old page ids and the page that took each one's place, as
// QuickNavigation.cpp maps them for links core and saved settings still
// make (a test checks the two agree); the UI's own QML names the new ids.

var pages = [
    { id: "home", title: "Home", icon: "house", file: "HomePage.qml",
      keywords: "insights stats streak words recent" },
    { id: "history", title: "History", icon: "history", file: "HistoryPage.qml",
      subtitle: "Everything you dictated, transcribed or recorded on this computer, newest first.",
      keywords: "past dictations transcripts search find copy paste again replay audio log" },
    { id: "transcribe", title: "Transcribe files", icon: "file-audio", file: "TranscribePage.qml",
      subtitle: "Turn meetings, interviews and voice memos into text, cleaned up the way your dictation is.",
      keywords: "audio file recording meeting podcast export" },
    { id: "recordings", title: "Recordings", icon: "circle-dot", file: "RecordingsPage.qml",
      subtitle: "Record a call to a transcript file: your microphone as me, everything your computer plays as them.",
      keywords: "record call meeting minutes interview transcript system audio speakers" },

    { id: "refinement", title: "Refinement", icon: "spell-check", file: "RefinementPage.qml",
      subtitle: "Turns what you said into clean text before it's pasted, with the services you put in order. Your writing profile decides how much it changes.",
      keywords: "cleanup llm model ai punctuation filler prompt context screenshot" },
    { id: "profiles", title: "Writing profiles", icon: "pen-line", file: "ProfilesPage.qml",
      subtitle: "Speecher picks a profile from the app you're dictating into, then cleans up your words to match it.",
      keywords: "tone style app per-app cleanup level rules instructions translate" },
    { id: "apps", title: "Apps", icon: "app-window", file: "AppsPage.qml",
      subtitle: "Set how Speecher writes and pastes in each app.",
      keywords: "app application per-app type category recognize match writing profile paste terminal browser email exceptions" },
    { id: "vocabulary", title: "Vocabulary", icon: "book-a", file: "VocabularyPage.qml",
      subtitle: "Words Speecher spells your way, phrases that become exact text, and corrections it learned from your edits. Each can be limited to some writing profiles or apps.",
      keywords: "words names spelling corrections replacements snippets terms dictionary learned" },
    { id: "speech", title: "Speech to text", icon: "audio-lines", file: "SpeechPage.qml",
      subtitle: "The services that turn your voice into text, in the order Speecher tries them.",
      keywords: "transcription service provider language fallback order server whisper" },
    { id: "services", title: "Services", icon: "key-round", file: "ServicesPage.qml",
      subtitle: "The services Speecher can use, and how it signs in to each. Keys are kept in your system keychain.",
      keywords: "accounts sign in login openai anthropic chatgpt claude api key cli proxy this computer local server endpoint" },
    { id: "models", title: "This computer", icon: "cpu", file: "ModelsPage.qml",
      subtitle: "Speech models and the cleanup runner on this computer, with no account and no network once set up.",
      keywords: "local models offline download whisper gpu acceleration runner ollama lm studio llama-server" },

    { id: "general", title: "General", icon: "settings-2", dialog: true, file: "GeneralPage.qml",
      subtitle: "How Speecher starts and looks, and copying your settings to your phone.",
      keywords: "login startup phone appearance look theme dark light colors color scheme layout split framed translucent blur" },
    { id: "shortcuts", title: "Shortcuts", icon: "mic-vocal", dialog: true, file: "ShortcutsPage.qml",
      subtitle: "Start, pause and cancel a dictation from any app, without leaving the keyboard.",
      subtitleNoShortcuts: "Start a dictation with the speecher command, and pause or cancel it with the popup's buttons.",
      keywords: "dictate start shortcut hotkey keybinding push to talk toggle hold cancel pause dictation",
      folds: [{ id: "shortcutCommands", title: "Commands for your own keybindings", file: "ShortcutCommandsFold.qml",
                summary: "The commands that start, finish and cancel a dictation, to bind keys to yourself.",
                keywords: "command line cli terminal script keybinding", needs: "hasGlobalShortcuts" }] },
    { id: "popup", title: "Popup", icon: "message-square-text", dialog: true, file: "PopupPage.qml",
      subtitle: "What you see while you dictate. The preview follows your choices.",
      keywords: "overlay preview live text review feedback" },
    { id: "audio", title: "Audio", icon: "mic", dialog: true, file: "AudioPage.qml",
      subtitle: "The microphone Speecher records from, a test that it hears you, and what you hear while you dictate.",
      keywords: "input device audio recording silence level test microphone sounds media",
      folds: [{ id: "microphoneTiming", title: "Microphone timing", file: "MicrophoneTimingFold.qml",
                summary: "Keeping it open, waiting for it, and the audio taken before and after you speak.",
                keywords: "advanced timing latency" }] },
    { id: "pasting", title: "Pasting", icon: "clipboard-paste", dialog: true, file: "PastingPage.qml",
      subtitle: "How your words get into the app you're using.",
      keywords: "output delivery paste clipboard insertion virtual keyboard formatting" },
    { id: "privacy", title: "Privacy & data", icon: "shield", dialog: true, file: "PrivacyPage.qml",
      subtitle: "What Speecher keeps of your dictations, files and recordings, for how long, and what else it sends or holds.",
      keywords: "privacy data history insights stats keep retention delete clear share send" },
    { id: "about", title: "About", icon: "refresh-cw", dialog: true, file: "AboutPage.qml",
      subtitle: "Which version you have, which builds you get and when, and the setup assistant.",
      keywords: "version nightly stable channel release notes what's new updates setup assistant uninstall remove",
      folds: [{ id: "whatsNew", title: "What's new", file: "WhatsNewFold.qml",
                summary: "The release notes of this version and the ones it crossed.",
                keywords: "release notes changelog changes commits new settings" }] }
];

var aliases = { dictation: "shortcuts", feedback: "popup", microphone: "audio", appearance: "general", updates: "about" };
