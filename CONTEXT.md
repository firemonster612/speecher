# Speecher

Speecher turns a short spoken input into text for a chosen desktop target. It can clean that text, place it on the clipboard, and attempt to insert it into the target.

## Language

**Dictation Session**:
One dictation, from the microphone opening through toggle or push-to-talk until Speecher produces and delivers text. Not a Recording, which is a call written to a file.
_Avoid_: Recording job, transcription run

**Silent Dictation**:
A Dictation Session whose words are read from the speaker's lips by the camera, without the microphone: started with the Silent Dictation Shortcut or `--silent`, in English, on this computer. A Local Model of its own reads them, which nothing stands in for, and from the Raw Transcript on it is a dictation like any other. The video is never kept or sent anywhere, and neither is any audio, so History has only its text.
_Avoid_: Lip-reading mode, silent mode, camera dictation

**Recording**:
A call recorded into a transcript file, started and stopped on the Meetings page, from the tray, with the Recording Shortcut or with `speecher meetings`. It streams the microphone (`me`) and, where Speecher captures it, system audio, whose Speakers it tells apart, to a speech model, each in its own session, and appends a timed line per utterance as it runs, beside any Dictation Session, and nothing is pasted, copied or refined. It writes with one model, chosen on Models for meetings, which nothing stands in for, and uses the Vocabulary of Other apps' Writing Profile, or of a profile chosen for recordings. It writes into the recordings folder (Documents/Speecher unless chosen), named by its name and when it started, or the file `--to` names, and is a History Entry as it runs. It stops itself after a stretch of silence on both sides (30 minutes unless changed), and may keep both sides' audio beside its transcript until it is deleted. Stopping it while it connects cancels it and leaves no file. Its History Entry keeps how it ended: stopped, after silence or by Speecher quitting, and what it missed (utterances not transcribed, audio lost while a side reconnected, a side that stopped, lines the file didn't take, audio that couldn't be saved). Distinct from a Dictation Session, which ends by delivering one text.
_Avoid_: Call session, meeting mode

**Speaker**:
Someone a Recording tells apart from the others in the call, or in a room with one microphone: "Speaker 2" until the person names them, on this computer whatever model writes the words. The microphone's owner is `me`, and the call as one, before its Speakers are told apart, `them`.
_Avoid_: Participant, attendee

**Voice**:
What Speecher remembers of a person named in a Recording to know them in later ones: prints of how they sound, encrypted on this computer, one for each Recording that taught it. A sure match names a Speaker; a likely one is a question ("Tomas?") until it is answered. Only a name the person gave or confirmed teaches one.
_Avoid_: Profile (a Writing Profile), voiceprint in the interface

**Second Pass**:
A Recording gone over again once it has ended, by a model chosen apart from the one that wrote during it, which replaces the words and keeps the names. It gives way to Dictation Sessions and Recordings, and leaves a transcript the person changed alone.
_Avoid_: Retranscription, post-processing

**Call**:
A conversation in Slack, Microsoft Teams, Zoom, Discord, or Google Meet in a browser, noticed by which app holds the microphone, never by listening. It starts once the app has held it for 3 seconds and ends once it has let go for 10. Each app is set to Ask, Record by itself or Ignore. A Recording that started during a Call stops 15 seconds after it, asks, or goes on, as chosen. A browser is in a Call only while a window's title says so as it begins; where the title can't be read, it is not.
_Avoid_: Meeting (for one that isn't recorded), huddle (outside Slack)

**Spoken Language**:
The language the first speech service in the Service Order listens for, for every Dictation Session, or Automatic where the service detects it. Each later entry of the speech Service Order may have its own; one the user hasn't set takes the main Spoken Language where it listens for it, otherwise English while the main one is Automatic and it takes English, otherwise it is skipped. Distinct from a Writing Profile's output language, which refinement translates into.
_Avoid_: Dictation language, input language, locale

**Raw Transcript**:
The speech provider's final text before optional cleanup.
_Avoid_: Unformatted result

**Refined Transcript**:
The final text after optional cleanup.
_Avoid_: AI transcript, formatted transcript

**Target**:
The desktop application and editable control selected when a Dictation Session starts. A Target that is a password field keeps its text out of History and Paste Again.
_Avoid_: Destination, focused app

**Writing Profile**:
How refinement treats a Target, chosen by its App or App Type, else Other apps' profile. A profile is built-in (Work, Email, Personal, AI coding, Other) or user-defined. It follows the default Cleanup Level unless it sets its own, and sets a Tone, which Rules are on and an optional output language that refinement translates into. It may also name a speech and a refinement Service, with a model, that it tries first, ahead of the Service Order on Models; unset, it is the same as that order. AI coding wins over a terminal's own identity when a coding agent is detected inside it.
_Avoid_: Style preset, persona, Writing Profile Override, default writing profile

**Cleanup Level**:
How much refinement may rewrite the Raw Transcript: None, Light, Medium or High. Writing (and Home's Your setup) sets the default to Light, Medium or High. The level decides which built-in Rules start on (None starts what Light does). A Writing Profile loses its switches for built-in Rules when its resolved level changes.
_Avoid_: Refinement style, polish level

**Tone**:
The voice a Writing Profile asks refinement to write in, one of the built-in tones, or no tone override.
_Avoid_: Style, voice preset

**Rule**:
Something refinement does that a Writing Profile switches on or off. A built-in rule is a part of the Cleanup Levels or the format step, such as removing filler words, writing digits or using Markdown, or writing for a coding agent; the Cleanup Level decides which start on. One of the person's rules has a name and an optional instruction, which refinement is told, or the name when it is blank; it is off unless a profile turns it on, or, set to every profile, on unless one turns it off. A custom system prompt replaces the built-in rules; the Tone and the person's rules still apply.
_Avoid_: Instructions, Additional Instructions, custom tone, custom cleanup level, preset

**Delivery Step**:
One of three ways Speecher delivers words. At least one must be on. Insert uses accessibility. If Insert is off, unavailable or rejected, Press paste keys copies the words and sends Ctrl+V or ⌘V unless an App or App Type picks Ctrl+Shift+V. Keep on clipboard copies the words before delivery and leaves them there.

With Keep off, Press skips the paste if Speecher can't save the clipboard in a form it can restore. Speecher tries to restore it immediately after a confirmed paste or when it knows no keys went out. If the keys went out but Speecher can't confirm the paste, it waits 500 ms before restoring so the app can read the words. A newer copy takes precedence. If the keystroke fails after some input may have gone out, Speecher leaves the words on the clipboard. They may also remain if restoration fails or delivery times out before Speecher can restore the clipboard.
_Avoid_: Output method, paste mode

**App**:
An application the person set something for, picked from installed apps or apps they dictated into. It holds an App Type, a Writing Profile, a Pasting choice and a History choice, each "Same as" what its App Type gives until changed. An App is recognized by its ids (desktop file id, bundle id or program name), or, for web apps and programs in a terminal, by text its name or window title contains; a window title never sets the App Type.
_Avoid_: App rule, app match, recognition rule, application recognition, exception

**App Type**:
The kind of app a Target is: Terminal, Browser, Email, Office, Code editor, AI coding, or Other. Speecher sorts common apps into them from a built-in list, and each carries a Writing Profile, a Pasting choice and a History choice its apps follow. Other apps' profile is what any app Speecher doesn't recognize writes with. The person can add their own types, which hold only the apps they put there. Built-in types can't be renamed or removed. Removing a custom type returns its apps to Automatic.
_Avoid_: Category, app category

**Pasting choice**:
How an App or App Type gets its words out: "Same as" what it follows, or Delivery Steps of its own, the same three switches as Pasting's, in Settings; and, apart from them, the paste keys Press presses. Steps of its own are its steps, one on at least, even one Pasting has off. Its steps and its keys each come from the app's own, then Terminals' for anything running in a terminal, then its App Type's, then Pasting and the usual keys. Terminals press Ctrl+Shift+V on Linux and Windows. Pasting lists those with steps or keys of their own, read-only, and Writing changes them.
_Avoid_: Paste Rule, exception, output route

**History choice**:
How an App or App Type lowers What Speecher Keeps for its dictations: Stats only or Nothing, never more than What Speecher Keeps. An app's own choice wins, then its App Type's, then Other apps'. Privacy & data lists the apps and types that keep less, read-only, and Apps changes them.
_Avoid_: Excluded app, blocklist, private app

**Vocabulary Entry**:
One entry of the Vocabulary, Speecher's one list of what it should spell or replace. A spelling is a word or phrase Speecher keeps spelled the person's way: as a key term the speech service takes it as a hint, and refinement reads every spelling, with a context that says what it means and when it applies. A replacement is a spoken phrase and the exact text written in its place, several lines included, where {date} and {time} become today's date and the time. Any entry may be limited to some Writing Profiles and some Apps; anywhere else neither the speech service nor refinement gets it, and no replacement is made. Of two replacements for one phrase, the person's own wins over a Learned Correction, and the narrower one, limited to an App, then to a profile, wins over the wider.
_Avoid_: Word, dictionary word, term (for the entry), binding, snippet (as a kind of its own)

**Learned Correction**:
A Vocabulary Entry Speecher adds when the person corrects a dictation after pasting. A clear edit teaches a spelling across apps. An uncertain spelling needs a second matching edit. Three unambiguous corrections of the same mishearing in one app can also teach a replacement limited to that app. The person can edit, disable or undo a Learned Correction in Vocabulary.
_Avoid_: Training sample, correction history

**Insights**:
Home's summary of History's delivered dictations: counts, streaks, apps and profiles. Kept while What Speecher Keeps is Stats or above.
_Avoid_: Insights history, insights log

**History**:
Everything Speecher kept on this computer of your Dictation Sessions, file transcriptions and Recordings, newest first and searchable, on the History page and through `speecher history`. Each History Entry keeps what What Speecher Keeps allowed when it was made, and Home's stats are a summary of it. Recordings are kept whatever What Speecher Keeps says, never expire, audio included, and stay through a Clear; deleting one may take its files, and stays until every file it was asked to take is gone. An edit to a Recording's file comes back into its lines and search. A file transcription's entry is removed from History alone; its audio and saved transcript stay.
_Avoid_: Log, archive, transcript list, insights log

**History Entry**:
One dictation, selection edit, transcribed file or Recording in History: its time, length, words, app and profile, and, when kept, its Refined and Raw Transcripts and its audio; a Recording's are its lines and its transcript file. A delete waits a moment for Undo, then is gone for good; a Recording's asks first instead. Refine again refines an entry's Raw Transcript once more with a Writing Profile, as a dictation into no app would.
_Avoid_: Record, item, transcript (alone)

**What Speecher Keeps**:
How much of each dictation History holds, set in Privacy & data: Nothing, Stats, Text, or Text and audio. A new install keeps Text; an upgrade from Keep insights keeps Stats, or Nothing where insights were off. An App or App Type may lower it with its History choice, never raise it, and a password field always keeps Stats. Text and audio are deleted after their days (90 and 7 by default), and the stats stay; a cancelled dictation keeps nothing.
_Avoid_: History mode, logging level, privacy level, Keep insights

**Privacy & data**:
The page of the Settings dialog that holds every choice about what Speecher keeps or shares, each in one place: What Speecher Keeps and its days, the History choices that keep less, Clear history, and links to what refinement sees (the text around the cursor and a screenshot, set on Writing) and to learning Learned Corrections (set on Vocabulary). The last dictation's text stays in memory until Speecher quits, whatever History keeps, for Paste Again and `speecher last`.
_Avoid_: Insights section, privacy settings (as several places)

**Paste Again**:
Delivering the last dictation's text once more into the app in front, through the Delivery Steps and that app's Pasting choice, from History, the tray or its optional Global Shortcut. It takes History's newest dictation while History keeps text, else the last one this run, and never one into a password field.
_Avoid_: Re-paste, repeat

**Silent Dictation Shortcut**:
An optional Global Shortcut that toggles a Silent Dictation as the Global Shortcut toggles a spoken one, with the same choice of toggle or push-to-talk. Either ends the session the other started. Unbound until the user sets one.
_Avoid_: Lip-reading hotkey

**Recording Shortcut**:
An optional Global Shortcut that starts a Recording with the saved choices and no name, or stops the one running. Unbound until the user sets one.
_Avoid_: Record hotkey

**Global Shortcut**:
The system-wide key combination that toggles a Dictation Session from anywhere on the desktop. While a selection edit waits for review, it dictates a follow-up instruction that changes the edit instead.
_Avoid_: Hotkey, global hotkey, keybinding

**Cancel Shortcut**:
An optional Global Shortcut that cancels the Dictation Session in progress: nothing is pasted, copied or recorded, and the tray keeps the words heard so far to copy. Unbound until the user sets one. It acts only during a session, so where the desktop lets Speecher take a key just for the session (Windows, macOS, Plasma, X11) it may be a bare key such as C or Escape. On Windows and macOS, Escape also cancels while a session is active, unless Escape is the Cancel or Pause Shortcut. While a selection edit waits for review, the Cancel Shortcut and Escape keep the original selection and Enter replaces it; Plasma and X11 take Escape and Enter for the review as well. While a follow-up instruction is dictated, they drop the follow-up and keep the review.
_Avoid_: Abort key, escape shortcut

**Pause Shortcut**:
An optional Global Shortcut that pauses the Dictation Session in progress and, pressed again, resumes it. Unbound until the user sets one, and like the Cancel Shortcut it acts only during a session and may be a bare key where the desktop allows. The two together are the session shortcuts.
_Avoid_: Hold key, mute shortcut

**Update Channel**:
The stream of releases an installed Speecher follows: Stable or Nightly. A per-user setting, defaulting to Stable.
_Avoid_: Track, branch, ring

**Stable Release**:
A hand-tested version published deliberately for general use.
_Avoid_: Official release, production build

**Nightly Build**:
The untested prerelease republished automatically from every push to master. Despite the name, it follows pushes, not the calendar.
_Avoid_: Dev build, edge, snapshot

**What's New Page**:
The view of About, in the Settings dialog, shown after an upgrade, containing the release notes and real settings introduced since the previous run.
_Avoid_: Changelog page, update summary

**Last-run Version**:
The Speecher version recorded the last time the application started, used as the beginning of the next What's New range.
_Avoid_: Previous release, installed version

**Since Version**:
The first Stable Release in which a setting appears, used to include that setting on the What's New Page after an upgrade.
_Avoid_: Added version, introduced version

**CLI Proxy API Account**:
One OAuth login (claude or codex) stored as a JSON file in CLI Proxy API's auth directory. ChatGPT, when its sign-in is CLI Proxy API, and Claude Voice use the selected local account file. Cleanup through a CLI Proxy API server uses the server URL and API key. Without a server, ChatGPT cleanup uses the ChatGPT sign-in. Claude Code handles its own sign-in for local cleanup.
_Avoid_: Proxy token, cliproxy key

**ChatGPT Sign-in**:
The one sign-in every ChatGPT model uses (GPT-6.3 Astra, GPT Live Transcribe, plan text cleanup and `speecher live`), by one of three ways: Your browser (Speecher's own login), the Codex CLI's login, or a CLI Proxy API Account. How text cleanup is billed is a separate choice.
_Avoid_: Codex dictation sign-in, auth mode

**Service**:
Something that turns speech into text or cleans text up: ChatGPT (GPT-6.3 Astra and GPT Live Transcribe for speech), Claude, Quick cleanup, This computer (a Local Model for speech, a Local Runner for refinement), a Cloud Speech Service, or one of Your servers. Services that need an account or connection are set up in their panel on the Models page.
_Avoid_: Provider (in the UI), backend, engine

**Service Order**:
The services Speecher tries for one job, speech or refinement, first to last. The first is the main service; the others stand in when it is unavailable. Each entry carries its own model. ChatGPT and Claude have thinking and speed for refinement. A Local Runner or OpenAI-compatible Server has thinking too. A later speech entry can have its own Spoken Language. When Astra handles speech and refinement in one request, it uses the speech entry's speed and the refinement entry's thinking. An entry keeps its choices while it is out of the order. Refinement's order runs only while Clean up my words is on.
_Avoid_: Fallback chain, primary and fallbacks, fallbacks

**Clean up my words**:
The switch that turns refinement on or off for every dictation. Off, no refinement service runs, a Writing Profile's own included, and the words are pasted as spoken; the Service Order waits for it to come back on. Distinct from a Writing Profile's Cleanup Level None, which skips cleanup for that profile but still translates into its output language.
_Avoid_: None (as a refinement service)

**Run Overrides**:
What one Dictation Session, Transcribe batch or headless `transcribe`/`listen` run changes for itself, never saved: whether it is a Silent Dictation, its Writing Profile, Cleanup Level, Tone, Spoken Language, first speech and refinement Services with their models, output format, and vocabulary (terms it adds, or none of the saved ones). A run's Cleanup Level drops the profile's switches for built-in Rules, as choosing a level does. A run that names a refinement Service refines even with Clean up my words off; one that names none refines nothing.
_Avoid_: Session overrides, run choices, batch options

**Layers**:
Where a setting's value comes from, widest first: the setting's own page (Defaults), the App Type, the App, the Writing Profile, then the Run Overrides. Each narrower place that can change a value starts with "Same as <wider place> (<value>)", and one resolver settles every run the same way and says which layer each value came from. An App sets a Writing Profile and Pasting, never a Service. A Writing Profile can set its own Cleanup Level over the default one, along with its Tone, output language, Rules and first Services.
_Avoid_: Inheritance chain, overrides (for saved settings)

**Local Model**:
A speech-to-text model file Speecher downloads and runs on the user's own machine through transcribe.cpp, or for the one that reads lips, Speecher's own code on the same ggml, managed in This computer's panel on Models, beside the Local Runner.
_Avoid_: Offline model, on-device model, embedded model

**Local Runner**:
A separately installed program that serves cleanup language models over HTTP on the user's machine: Ollama, LM Studio or llama-server. Speecher detects it and sends text to it for refinement.
_Avoid_: Local LLM, inference server, backend

**Quick Cleanup**:
An English refinement Service that runs a downloaded tagger inside Speecher. It punctuates and capitalizes, follows the fillers and digits Rules, and protects Vocabulary spellings and replacement placeholders. Translation and selection editing pass to the next service in the Service Order.
_Avoid_: Local Runner, local LLM

**Cloud Speech Service**:
A named speech-to-text service the user reaches with their own API key, such as Groq, Deepgram or the OpenAI API: one of fifteen, each with its own key, model and, for Azure, server address. It is added once it has a key or is in the speech Service Order, and only then shows on Models and in setup. Speech only; it sends text after you stop.
_Avoid_: Cloud provider (in the UI), vendor, BYOK provider

**Server**:
One of Your servers: a user-supplied URL that serves one job, one for speech (OpenAI's audio transcriptions API) and one for refinement (OpenAI Chat Completions or Anthropic Messages). Its model is its entry's in that job's Service Order. The refinement server can be pointed at the CLI Proxy API server, and then sends that server's key.
_Avoid_: Custom Endpoint (retired), BYO endpoint, self-hosted provider

**Hardware Tier**:
The class Speecher assigns a machine from its detected GPU memory, RAM and CPU, used to label each Local Model fits, tight or too large and to pick a suggestion.
_Avoid_: Device class, performance level

**Speed Test**:
A short bundled clip transcribed with a downloaded Local Model on the user's machine; its measured time replaces the estimated speed label.
_Avoid_: Benchmark, calibration
