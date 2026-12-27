# Speecher Quick front end

A Qt Quick (QML) front end for every platform, replacing the Qt Widgets, SwiftUI
and WinUI front ends. The daemon shows it in its own process
(`docs/adr/0009-one-quick-ui-inside-the-daemon.md`) on Linux, macOS and
Windows. It reads and writes the real settings, and every area runs on core's
data.

## Layout

| Path | What lives there |
|---|---|
| `qml/Speecher/Theme/Theme.qml` | Every colour, size, font and motion value |
| `qml/Speecher/Controls/` | The design system: buttons, switches, rows, cards, pages |
| `qml/Speecher/App/` | The window, sidebar, Settings dialog, search palette and pages; `ThemeSetting`, which makes Theme follow General's Look settings, `ColorSchemes`, the colour schemes the Colors setting offers, and the singletons pages share (`ModelText`, `ModelChoice`, `DictationStatus`, `CleanupLevel`, `Microphones`), and `ModelsCatalog`, the Models page's own view model |
| `qml/Speecher/App/pages/` | One file per page, local parts in `pages/<area>/` |
| `qml/Speecher/Popup/` | The dictation popup |
| `qml/Speecher/Wording/` | The UI's wording: `Schema` (pages and settings rows, from `schema/*.js`) and `Words` (shared words and the shell's) |
| `qml/Speecher/Backend/` | `Library.qml`, the one QML type of `Speecher.Backend`, which words the C++ `LibraryLists` |
| `host/` | The app's side (C++): `QuickFrontEnd`, which loads the windows in the daemon, `QuickPopupWindow`, which carries the popup in `PopupWindowBase`, and the real `Settings`, `Dictation`, `DictationState`, `Navigation`, `Updates`, `Transcription`, `System`, `Phone`, `Removal`, `Models`, `Insights`, `History`, `Recording`, `Accounts`, `Apps`, `Audio`, `Appearance` and `LibraryLists`; also Controls' two C++ types: `ShownOrder`, which stacks a long list's rows in the order it shows them, and `Reuse`, which sets aside and shows again a row the list reuses |
| `assets/` | Atkinson Hyperlegible Next, the Lucide icon font (company marks, ChatGPT's, Claude's and each cloud speech service's company's, are path data in `qml/Speecher/Controls/brands.js`), and the circle-flags language flags `Flag` draws |

`cmake/QuickUi.cmake` builds each directory under `qml/` (the Backend with
`host/`'s C++) into a QML module compiled into the binary; each directory's
qmldir names its singletons.

## Wiring plan

Pages import `Speecher.Backend` and read only its singletons for data. The
Backend is the C++ types in `host/` plus `Library.qml`.

- Wired: `Settings` (`host/QuickSettings`),
  `Dictation` and `DictationState` (`host/QuickDictation`), `Updates`
  (`host/QuickUpdates`), `Transcription` (`host/QuickTranscription`),
  `System` (`host/QuickSystem`), `Phone` (`host/QuickPhone`), `Removal`
  (`host/QuickRemoval`), `Models` (`host/QuickModels`), `Insights`
  (`host/QuickInsights`), `History` (`host/QuickHistory`), `Recording`
  (`host/QuickRecording`), `Accounts` (`host/QuickAccounts`), `Apps`
  (`host/QuickApps`), `Audio`
  (`host/QuickAudio`), `Appearance` (`host/QuickAppearance`) and `Library`
  (`Library.qml` over `host/QuickLibrary`). No placeholders are left.
- `Appearance` is what the desktop offers the look: `systemColors`, the
  desktop's colour scheme as roles `{ window, text, accent, negative }` (the
  platform's `DesktopColors`, on Plasma read from kdeglobals and followed as
  it changes; elsewhere only the platform's accent), `installedSchemes` (`{ id, name, colors }`, KDE's
  `.colors` files in the XDG data dirs, read by core's `ColorSchemes`),
  `canBlur`, and `setBlurBehind(window, area, radius, dark)`, which asks the
  platform's `WindowBackdrop` (Wayland's `ext_background_effect`, or KWin's
  older `org_kde_kwin_blur`; macOS's `NSVisualEffectView`; Windows 11's Mica)
  to blur behind a window.
- `System.checks` are `{id, state, reason, fix, needed, failures}`; `Health`
  (health.js) words each by id and reason, and a failed fix by its steps.
  Each check has a schema row of the same id, which places it and names it.
  Bindings look a check up with `Health.find(System.checks, id)`, so they
  follow the checks. `System.fix(id)` runs the fix, in the setup assistant
  as anywhere. The virtual keyboard turns on only after its typing test
  (`VirtualKeyboardTest`) puts core's test text in the field.
  `System.deliverySteps` is each step, in the order core tries them
  (insert, press, keep), with whether it is on, whether it can run here,
  what it relies on here by need id (`output/DeliveryNeeds`, which says it
  per OS) and which of those are missing (`Schema.pasting.needs` words
  them, as "<need>: <state>"); `stepsPlan(steps)` is the same list for
  some other steps (an App's own, say), from which
  `Schema.pasting.pastingResult` says what they do here;
  and `pastingOutcome` is where the words end up: `delivers`,
  `clipboard` or `nothing`. All of them read the settings as `Settings`
  shows them (`QuickSettings::shown`), so setup's draft shows in them as
  in the rows. `Phone`'s code lives from `Phone.start()` to `Phone.stop()`,
  and `QrCode` draws it through the host's `image://qr` provider.
  `Removal.start(keepSettings)` reports in `Removal.report` by part and
  outcome, and `RemovalReport` words it: under About's Remove Speecher row,
  and alone in Main once the settings are deleted. The delivery steps are Settings rows
  (`insertThroughAccessibility`, `pressPasteKeys`, `keepOnClipboard`), and
  core keeps one on. An App or App Type may have steps of its own, the same
  three switches, and its own paste keys; Pasting lists those that do,
  read-only, by what their steps do here, each opening its row on Writing,
  whose editor shows its own steps as the same `DeliveryStepRow`s (`ownSteps`,
  read through `stepsPlan(steps)`) with the keys on Press paste keys.
  Every step row shows each need it has here, one status line apiece, and
  every other page that needs accessibility says what of it needs it in
  one line linking to Home's row (`AccessibilityNotice`).
- `Models` is what core knows about the providers and running models here,
  as data: speech services and refinement providers with a `state` and
  core's `problem` sentence, their ratings as `{ measure, value }` bars, the
  Local Model catalog with fits, speeds, downloads and Speed Tests, the
  hardware, the Local Runners and the Ollama pull, and both servers'
  checks. `cloudServices` lists every named cloud speech service (Groq,
  Deepgram and the rest), added or not: a service is added once it has a
  key (`Accounts.saveCloudKey`, write-only) or is in the speech order, and
  only then joins `speechServices`; `keySaved` says whether a key is saved,
  `state` is `noKey` without one, and `check` is its last Test connection
  (`testCloudService`), blank again once the key or address changes.
  `removeCloudService` deletes the key and address and takes it out of the
  order. ModelText asks this list (`ModelText.cloud(id)`) and never names
  a cloud service's id: its company's mark (`mark`), what its address looks
  like (`addressExample`), what its check sends (`checkSendsAudio`) and what
  else search finds it by (`searchWords`) come from core's table too, so a
  service added there needs no QML beyond its mark in `brands.js`. It reads the settings as `Settings` shows them
  (`QuickSettings::shown`), as System does, so setup's draft shows in the
  services' states and the Spoken Language warning. Each speech service and Local Model
  carries the language codes it listens for, from core's lists
  (`SpokenLanguages`, the catalog). `QuickModels.h` documents each field.
  `ModelText` (in Speecher.App) words all of it and looks entries up by id, so
  pages read `ModelText.service(id)` or `ModelText.catalogModel(id)` rather
  than Models' lists. `ModelText.onePass` checks whether both jobs use Astra or the same Gemini model.
  `cleansInSpeech` checks the speech service a dictation starts with and the
  first enabled cleanup service. The Models page's own view model is
  `ModelsCatalog` (Speecher.App, `pages/models/`): `catalogRows(role, group)`
  is the page's catalog. `rowTags(role, entry)` gives each model's badges in
  order, including its rating, suggestion, tight fit and backup place where
  they apply. `ModelRow` draws them, wrapping under the name, and
  `ServiceGroup` measures the widest name or badge to decide when the group
  goes narrow.
  `groupState` gives a service's state beside its name,
  `usedFor` what a panel says each job uses, `orderSummary` the Order row's
  help, `searchEntries` what search finds on the page, the cloud panel's
  lookups and words, and the page's words, which ModelChoice's toasts share.
  `ModelText.groups` is the one table of the page's services: each group's
  service in each job (ChatGPT has a second speech service, GPT Live
  Transcribe, in `moreSpeech`; `groupServices(group, role)` lists them all),
  its sign-in, its `panel` (which panel and Fix sheet
  part it has) and where its speech model is kept. `groupOf(id)` and
  `cardOf(id)` read it, an id no group holds has none (never another
  group's name), and `modelSource(role, id)` (`fixed`, `localModel` or
  `entry`) answers every question of what a service's model is, so
  ModelChoice, ServicePanel's loader, FixSheet and ServiceGroup read a
  service's kind from its group, never its id. Only a row that belongs to
  one built-in service names it, such as This computer's Local Model or
  ChatGPT's second pass.
  `ModelChoice` (Speecher.App) saves the Service Orders on Models and in
  setup. Use puts the model first and the old first leaves the order.
  Switching to a Gemini model or Astra for speech puts that model first for
  cleanup and keeps other services as backups. A later cleanup choice
  stays until the person switches speech models again. Undo restores
  the order the choice changed, or both orders if it paired them. Setup
  drafts changes quietly. A choice waiting on a download, an Ollama pull or
  a sign-in check stays in `ModelChoice.pending`, one per job. The
  singleton applies the choice once it is ready, even if the window has
  closed. A page that shows hardware calls
  `Models.checkComputer()` when it opens, which probes the hardware the
  first time; the daemon never loads the speech engine's backends for that
  on its own. The Local Runner rows look for runners when they load, and
  setup's Transcription step rechecks speech sign-ins on each visit.
  `Accounts` checks Antigravity for both jobs. `Models.checkSignIns()`
  checks the other speech services.
- `Insights` carries core's summary of History for Home's period, and the
  latest dictation (this run's, else History's newest while it keeps
  text); `pages/home/words.js` words it.
- `History` is core's `HistoryStore` as the History page shows it:
  writing `query` ({ text, kind, app, profile, when }) searches once
  typing pauses, and `results`, a list model with `entry` and `day`
  roles, come a page at a time (`fetchMore()` adds rows), newest first,
  each match in `<b>` over HTML-escaped text, so dictated markup shows as
  typed; a search first takes each Recording's lines from its file again
  where that was edited. The page lists them as `Page`'s list, each day's
  rows on `CardSlice`s. `entry(id)` reads one whole;
  `copy`, `pasteAgain`, `play` and `remove`/`undo` act on one; `countIn`
  and `clear` take a span (hour, today, 7d, all), which History's Clear…
  and Privacy & data's Clear history both ask about through `ClearConfirm`, which
  names the audio files a clear couldn't delete and offers Try again. What
  History keeps is the `historyKeeps` row; `pages/history/HistoryWords.js`
  words all of it. A dictation opens in place (`EntryDetail`); a file or a
  Recording, both long transcripts, opens in `EntryReader` in the list's
  place (`recording:<id>` lands there), with one row of actions worded the
  same for both (Play with Stop and the position, Copy, Open transcript,
  Show in folder, Delete), a file's paragraphs or a Recording's lines in a
  `TranscriptReader` (Find, words that can be selected, play from a line),
  which Meetings' live view shares. A Recording's `ending` is worded as
  what it missed; `exportEntry` writes it as md, txt or JSON and
  `removeRecording(id, withFiles)` deletes it at once, after its own
  question, or returns the files that wouldn't go and keeps it. A file
  shows its name and where its audio is, adds Transcribe again, or Locate…
  once its audio has moved, and its Delete goes at once with Undo, leaving
  its files. `historyKind:<kind>` lands filtered to a kind. `recent(kind,
  limit)` is the newest of a kind whatever the query, which Recent
  recordings lists in History's rows.
  `refineAgain(id, profile)` refines an entry's Raw Transcript again, as a
  dictation into no app (core's `planDictation` with an empty Target),
  answering with `refined` or `refineFailed`; `keepRefined` keeps it.
  An `unfinished` dictation has no words, only its audio and `problem`;
  `tryAgain(id)` transcribes it, `transcribing` while it does.
  `cleanUp(id)` cleans up a finished meeting's lines, which happens by itself
  while Clean up the transcript is on; each line then has `asSpoken` too, for
  the reader's Refined and As spoken.
- `Recording` is the recording running, however it started (the page, the
  tray, the Recording Shortcut, `speecher meetings`): `state` (off,
  starting, recording, stopping), its name, file and `elapsedMs`, each
  stream's state and its `levels`, its `lines` as it started and
  `lineAdded` after, core's echo and write problems, `problem` (why the
  last start failed) and `refusal` (why Record can't start now), and
  `plan`, what Record would run with (core's `planRecording`: the
  model chosen for meetings, which nothing stands in for, the sources, the
  folder, the format and the Writing Profile). `start(title, room)`, `goOn(id)`, `paused` and `stop()` act;
  `running` is the plan the recording running started with, which later
  changes leave alone; `stop()` while starting cancels it.
  Transcribe files and Meetings share `SaveTranscripts` (where, the folder,
  the file format) in `pages/transcripts/`; `RunWith` there is Transcribe's
  (the Writing Profile, "Same as your settings (…)", then what the run
  changes of it in a fold, saying what its rows follow, then each
  service's status with its Fix). Record names each thing in its way with its own fix
  (the microphone, a speech service that can record); it doesn't wait for
  the rest of setup.
  `pages/meetings/MeetingWords.js` words it. The popup's pill and Home's row read it too.
- Who speaks in a meeting has one look: a `SpeakerLane` each, the last minute
  sliding by while it runs (`SpeakerLanes`) and the whole of it after
  (`MeetingLanes`, where a press goes to that moment), over the
  `TranscriptReader`. A `SpeakerName` anywhere opens the `SpeakerPopover`:
  a name typed or picked from those said in the meeting, the same person as
  someone else, or one line given to another. A finished meeting has a button
  for everyone without a name ("Name Speaker 1") and everyone Speecher named
  by itself ("Is this Priya?"), which opens it too. `Voices` is who Speecher
  knows by voice: a guess shows as "Tomas?" everywhere the name would, and the
  popover asks Yes or No first.
- What a finished meeting still needs is a card over it: the second pass, how
  far it is, that it waits for a download or failed, then the same for the
  cleanup (`SecondPassCard`), and
  on Meetings the one Speecher closed during (`Interrupted`), with Finish it
  and Keep recording.
- `Apps` is core's Apps and App Types (`core/Apps`) as Writing's Your apps
  shows them: each App with what it sets (its type, profile, steps, paste keys and
  History choice), what core makes of it (`effective`) and
  what each value would be without its own (`inherited`, with where from,
  from core's `inheritedFor`, for the app as it reports itself: its
  matches and, for one picked by id, the installed or dictated-into app's
  name),
  so the editor's "Same as …" options agree with dictation; the App Types,
  Other apps' profile always set; the installed apps the platform's
  `InstalledApps` lists, scanned off the UI thread once a session
  (`refresh()`); and the apps dictated into lately (core's `SeenApps`,
  kept only while History keeps stats). `add`, `update`, `updateType` and
  `remove`/`undo` save through core's `AppEdits`; `update` also changes an
  App's name and matches. `captureNext(seconds)` is Switch to it, which
  captures the app in front as dictation does, and `testNext(seconds)` is
  Test, which answers `tested` with every App that matches it and where each
  value comes from. Both wait for the app through the host's `AppCapture`
  (countdown, another app in front, its window settled); Apps decides what
  the captured app becomes. Launchers of one program list as one installed app. Icons
  come from the host's `image://appicon` provider. `schema/apps.js` words
  all of it and holds the App Types' list.
- `Settings.values.speechServices` and `refinementServices` are the two
  Service Orders, `[{ service, model, language, effort, speed }]` first
  to last, and `refinementEnabled` is Clean up my words; saving an order
  with an entry that leaves a field out keeps that field's saved value.
  `ModelText` (`entries`, `order`, `entry`, `mainSpeech`, `mainRefiner`,
  `refiners`, `withFirst`) is how pages read them; nothing else names a
  first service. Models' catalog shows each model's ratings (`RatingBars`,
  from `Models`), and setup's orders show them as a line
  (`ModelText.ratingLine`). `Settings.act("useCliproxyServer")` points the refinement
  server at the CLI Proxy API server a sign-in names.
- `Accounts` shows the daemon's `Accounts` (`app/Accounts`), which runs
  each service's sign-in check on a worker and queues secret writes; a
  secret row is write-only: `Accounts.saveSecret` and `clearSecret` go
  through the daemon's `SecretStore`, and QML sees only whether a key is
  saved and why a save or clear failed. Each service's `inUse`, core's
  `signInInUse`, says whether the settings sign in through it. The speech
  providers' sign-ins (ChatGPT, Claude) have one owner, core's
  `ProviderAvailability`:
  `Models` shows them, setup checks them, and renewing a sign-in in a
  service's panel on Models checks them again.
- `Settings.values[id]` and `Settings.set(id, value)` are the settings store,
  keyed by the schema's row ids. One table in `QuickSettings.cpp` maps each id
  to its `AppSettings` field, and `set` saves through the daemon's
  `SettingsStore`, so the CLI and the daemon see the same values. Every
  schema row with a value has its entry in the table; a row only some
  computers have names a `System` capability in `needs`, as `launchAtLogin`
  does (`System.canLaunchAtLogin`). The
  shortcut rows go to the controller, which binds and keeps them, and show
  the keys the controller displays. While one records,
  `Settings.startRecordingShortcut(id)` and `stopRecordingShortcut(id)` make
  the bound shortcuts let go of their keys, and `Settings.lastKeyAlone()`
  names the physical key just pressed or let go (Right Alt, not Alt), which
  a modifier let go on its own records. `Settings.takesKeyAlone(id, keys)`
  refuses Shift and Left Ctrl on their own, which typing presses all the
  time: the row says why in `errors` and keeps listening. Where the desktop
  picks the keys (`Settings.desktopPicksKeys(id)`, the portal), the row
  records nothing and `Settings.act(id)` opens the desktop's chooser.
- While the setup assistant is open, the rows its steps choose (the two
  Service Orders, Clean up my words, the Spoken Language and the delivery
  steps) are drafted: `Settings.startDraft(ids)` opens the draft, and
  `set` keeps those rows' edits in it, in order, as one `SettingsEdit`
  rather than saving them. `values` shows the draft over the saved
  settings, on every page, and a save from anywhere else shows under it.
  `saveDraft()` saves it in one go (Finish, Skip setup) and
  `dropDraft()` drops it (the host, when setup closes). `Settings.drafting`
  is true while a draft is open, and `ModelChoice` drops a pending choice
  then, so a choice still waiting on a download or a sign-in never lands
  in the draft. Every other row,
  the microphone, the shortcuts and whatever a Fix sheet changes, saves at
  once, so the microphone test, the bound keys and the sign-in and server
  checks test what was chosen.
- `Settings.errors[id]` says why a row's last save was refused, such as a
  shortcut another app owns. SchemaRow shows it in place of its help; a page
  that gives a shortcut row its own help sets `note`, not `help`.
- `Library` is `Library.qml` over `LibraryLists` (`host/QuickLibrary`): the
  Writing Profiles (as choices: `profileOptions`, with the built-in
  `cleanupLevels` and `tones`; each profile carries its rule
  switches and its count of changed built-in rules), the person's rules
  (`rules`), the built-in rules (`builtInRules`, worded by id in
  `ruleWords`), and the Vocabulary (`vocabulary`: spellings,
  replacements and Learned Corrections as one list, each with the profiles
  and apps it is limited to), read from and saved through the daemon's
  `SettingsStore`.
  `add(list, item)` and `update(list, key, patch)` (a key is the entry's id)
  return why core refused the entry (`blank`, `taken`,
  `incomplete`, `missing`, `builtIn`), empty when saved, and
  `Library.refusalText(list, reason)` words it for the form. `remove(list,
  key)` returns a token for `undo(token)`, or -1 when nothing went;
  removing a rule takes every profile's switch for it, and the undo puts
  them back. `setProfileRule(profile, rule, on)` switches a rule for a
  profile, and `resetRules(profile)` drops its built-in switches.
  `importVocabulary` takes the file the page's FileDialog chose, CSV
  spellings or JSON snippets. Library.qml words the lists, and says what an
  entry is limited to (`limitText`, `limitedTo`, `appName`), so Vocabulary
  and Writing count and filter them alike.
- `Settings.values.cleanupLevel` is the default Cleanup Level (Light,
  Medium, High), which every Writing Profile follows unless it sets its
  own. A profile's `cleanup` is its own level, empty while it follows the
  default, and `cleanupLevel` the level it resolves to; read that one to
  show or word a level. Its `rules` and `changedRules` are at that level,
  and core drops a profile's built-in rule switches when the level it
  resolves to changes. `refinementEnabled` false (Off) is no cleanup for any
  profile, which is not the level None. `CleanupLevel` (Speecher.App) is the
  one place that writes the two as one choice, Off or a level, for
  Writing's level cards and Home's Your setup: a new default that drops
  rule switches says so in a toast whose Undo puts back the level and the
  switches.
- `Settings.act(id)` runs an action row (`runSetup`), and
  `Settings.completeSetup()` records that the setup assistant finished.
- `Navigation` is which page Main shows (`current`), which page the
  Settings dialog shows over it (`dialogPage`, empty while it is closed) and
  the row a page lands on (`pendingRow`); `go(pageId)` and
  `goToRow(pageId, rowId)` ask for them. A dialog page opens the dialog and
  leaves `current` alone; a main page closes the dialog. `openSettings()`
  opens the dialog on the page it showed last, General at first. A link
  from one page to another (Open Models, Change on Writing, a fix) calls
  `follow(pageId, rowId)` instead, which remembers where it came from in
  `returnTo` until the person goes anywhere else, so the page it opens
  offers the way back (`goBack()`); a link into the dialog remembers
  nothing, since closing the dialog is the way back. A link in the setup
  assistant follows from `"setup"`, which opens Main and leads back to the
  assistant. The host holds it and opens Main on a page through it.
  Old page ids (`dictation`, `services`, `apps`, …) still arrive from saved
  links, and `canonicalPage` maps them to the page that took their place,
  through the one alias table, `aliases()` in `QuickNavigation.cpp`. The
  UI's own QML names only pages that exist.
- `Updates` is the updater as `QuickUpdates.h` documents it: the running
  `version`, its state
  (checking through restarting, with check and install failures apart), the
  offered version, progress, why a step failed, and what a restart waits
  for. `attention` says the update needs the person, which the popup's
  update chip and the sidebar's link follow; `later()` puts a waiting
  restart off until another version. What's New is `whatsNew` (a nightly's
  commits with their links and GitHub's comparison, and the releases
  crossed, from core's `whatsNew`), fixed for the
  run, and `whatsNewPending` until About's What's new fold is built, which
  the popup's What's New chip offers and the Settings dialog opens on after
  an update. New
  settings are the rows whose `Schema.since` comes after the version run
  before (`Updates.newSince`).
- `Audio` is the microphones the platform sees, `devices` ({ id, label,
  isDefault }), relisted as they come and go, and the microphone test on the
  saved Input device: `testState`, `level`, `heard` (input since it started),
  `testError` (core's message) and `canToggleTest` (not while dictating).
  A page holds the test while it shows it (`holdTest`, `releaseTest`,
  `testHolders`); it runs while anything holds it, starting again after a
  dictation, and moves to a newly chosen device. `Microphones`
  (Speecher.App) words them: the device choices, a saved microphone that
  has gone, and what the test says.
- `Dictation` is the session as the popup shows it: `state` (the popup's
  phase: idle, starting, listening, paused, transcribing, refining,
  delivering, delivered, review, error), `level`, `elapsed`, `words`,
  `refined`, `notice` (a backup took over, or it is only being recorded, which
  a chip over the capsule shows), `notHearing` (only silence comes in, which
  the same chip says first), and `receipt`, `review` and `error`, whose fields
  `QuickDictation.h` documents. A receipt and an error are core's message
  split at its " • " into a title and a detail, with the settings page that
  fixes it; the popup words that page's button. A saved dictation's error and
  a cancel's receipt have an `action` instead (`tryAgain`, `undo`), and `saved`
  says History has all of it. Its `*Requested` signals go to the controller (start, stop, cancel, follow-up) and the session (pause,
  replace); the fix opens Main on that page. An error dismisses itself after
  core's `popupErrorDismissMs` (`error.dismissMs`), with Dismiss and a
  countdown that waits while the pointer rests on the popup
  (`errorHoldRequested`). `renewing` says a sign-in is renewing. `DictationState` is the same type with
  nothing behind it, for a page's demo popup.
- `Transcription` is core's `TranscribeQueue`: the files listed for the next
  batch, its `options` (the batch's Run Overrides, each empty while it is
  the same as the profile or the settings, never saved), its `plan` (core's
  `planDictation`: what the batch runs with and, in `sources`, which layer
  each value came from) and `inherited` (the plan without the batch's own
  changes, which each "Same as …" names), the batch as it started (`batch`),
  its progress and its `results`, whose fields `QuickTranscription.h`
  documents. Its choice lists come from their owners (`Models`, `Library`,
  the `spokenLanguage` row), and its wording is the page's
  (`TranscribeWords`). Choosing files and folders and
  exporting open the desktop's file dialogs, titled by the page; a start,
  retry or export that fails says why in `problem`.
- `Schema` is the UI's own: pages and rows with label, help, kind and
  options. Option ids are the values core stores. Pages place rows by id with
  `SchemaRow { rowId: "…" }`.
- Area singletons (`Insights`, `Audio`, `Library`, `Models`, …) hold the lists
  and state pages show. Keep their properties plain (strings, numbers, arrays
  of objects).
  Each list has one owner (speech services and refinement providers in `Models`, profiles, tones, levels and
  rules in `Library`, microphones in `Audio`, Apps and App Types in
  `Apps`, built-in App Types' names in the apps schema, custom names in `Apps`); every other place
  derives from it with the same ids.
- The host (`QuickFrontEnd`) opens Main and the setup assistant when the
  daemon asks, at most one of each, and hides a window when it is closed.
  It creates `ThemeSetting` before any window, so every window follows the
  Theme, Colors, Layout, Translucent sidebar and Rounded corners settings.
- The popup has its own window (`host/QuickPopupWindow`), made with the
  engine and placed by the platform's `PopupPositioner`: an overlay
  layer-shell surface anchored to the bottom of the active screen on
  Wayland, never focused or activated. It shows when the session asks
  (`popupShowRequested(generation)`), answers `popupPresented(generation)`
  after the first frame of that dictation (a later show or a hide drops the
  answer), and hides itself once `PopupWindow.empty`, faded out, so the
  popup works whether or not Main was ever opened. While a recording runs
  and Show the meeting popup (Meeting settings) is on, it shows
  too, for the recording pill (`RecordingPill`), which the capsule holds
  while no dictation is up: the time, who is talking and
  the end of what was last written, with Stop, and opened upward the last
  three lines with Copy path and Pause. Its eye hides it until the next
  recording. Once stopped it says Saved with
  Copy path and Open for eight seconds, longer while the pointer rests on it.
  During a dictation `OfferChips` carries a chip with the time and Stop
  instead. The pill opens Main through `Navigation.openInMain`.
- The popup window is larger than the capsule, so only the capsule (with the
  figure over it, and the offers while they show) may take the pointer: the host sets the window's input region to
  `PopupWindow.inputRegion` (`QWindow::setMask`, which is the surface's
  input region on Wayland; on X11 the input shape alone, since a mask
  would clip the shadow) whenever it changes, frame by frame as the
  capsule morphs.
  `SPEECHER_POPUP_CAPTURE_DIR=<dir>` saves the popup's frames while it is up.
- Popup style (`popupStyle`) is one of core's `popupStyles`. Ridges and Level
  bars show the voice in the capsule. The Cut, Exposure, Hot Echo and Trace
  are figures: `VoiceFigure` (`host/`, C++ and a shader each, sharing
  `shaders/voicefigure.glsl`) draws one over the capsule, which then has the
  time, Pause and Cancel for the whole dictation, over the live words while
  there are any. With Show status pill (`showStatusPill`) off, it has only the
  live words, and the time and the buttons take their place while the pointer
  rests on the popup, the dictation is paused, a sign-in renews or the words
  it showed go while they are worked on; before it has words there is no
  capsule until the pointer, a pause or a message brings it. A figure keeps
  moving for as long as the words are worked on, and its ending says the text
  is out, so a plain receipt doesn't show; one with more to say does, as do
  errors and reviews, in the capsule. The software renderer draws no figures, and shows
  the ridges. The gallery on the Popup page (`pages/popup/StyleGallery`) is
  the real popup in each style playing one demo, so it follows the settings
  below it. A new style is an id in `popupStyles`, an option in the schema row
  and, for a figure, a `FigureMotion::Style` and its shader.
- Everything the popup says has one look, `PopupBox`: the capsule in every
  style and phase, and the offers over it. While the capsule has something to
  say it stays up and changes size and content in place: a message or a
  review comes in it as the figure closes, and a recorded call's pill gives
  it to a dictation and takes it back after. It goes when it has nothing to
  say. What leaves keeps its words until it is gone. The offers stand over
  the figure, or over the capsule when there is none, and fade out and in
  between the two. A closing figure fades at once when what comes grows up
  over it.
- Wording belongs to the UI. It comes from the schema row, `Words` (shared
  words such as Cancel, Save and Copied, and the shell's: `Words.shell`,
  `Words.results(count)`, and `Words.clock(ms)`, the one m:ss / h:mm:ss
  clock) or the page, kept short and in one place per page.
  A C++ Backend type carries data, not wording. The popup words itself
  (`DictationPopup.t`) and Home words the dictation's state; the
  messages core writes (receipts, errors, a review's summary) come through
  as they are.

## Look and motion

The look comes from a stenographer's pad, the notebook dictation was taken
in: pale green-grey paper, dark ink, and a blue pencil for marks you can act
on. Settings sit in grouped rows on raised cards, a shade lighter than the
page, so each group reads as one sheet.

Palette (all in `Theme`; never write a hex value in a page):

| Token | Light | Use |
|---|---|---|
| `paper` | `#E4E8DF` | Window and sidebar |
| `sheet` | `#EEF1EA` | The page |
| `text` | `#1D2320` | Ink: text; primary buttons are filled with it |
| `raised` | `#FBFCF9` | Raised cards that hold grouped rows, buttons, menus |
| `rule` | blue-grey, 16% | Dividers between rows |
| `accent` | `#2B54C9` | Blue pencil: switches, selection, links, added text |
| `negative` | `#D23F34` | The margin's red: live sound, failures, the popup's margin rule, and words a proof strikes out |
| `warning` | `#9A6A12` | Something to set up or fix that isn't a failure: a step still open, the chosen service not signed in (an unchosen card says its state in plain ink) |
| `positive` | `#2E7D4F` | A check that passed, such as a sign-in or a delivered dictation |

The pad is Steno, the first of the colour schemes (Colors, on General). A
scheme is six roles, in light and dark: `paper`, `sheet`, `raised`, `text`,
`accent` and `negative`, and a `rule` if it wants its own. Every other
colour (hover, borders, fills, the quieter inks, ink on the accent, key
caps) derives from those in `Theme`, so a scheme picks six colours and
nothing else.

- Speecher's own schemes are `Theme.presets`: Steno, Blueprint, Lagoon,
  Lilac, Rose and Sand. Each tints its paper with its accent's hue, so the
  whole window takes the colour, not only the switches. A new preset gives
  both variants, the cards a step lighter than the page.
- A desktop scheme (System, or one installed) comes in as roles, and
  `Theme.schemeOf` maps them, in one place: as light or dark as the theme,
  its window colour is the paper and its text the ink; the other way round,
  its hue tints our own paper and ink. The page and cards are steps lighter
  than the paper. Its text must reach 7:1 on the page, the cards and the
  translucent sidebar over any desktop; where the text can go no further,
  the paper gives way.
- Every scheme's inks are pushed until they read wherever they are laid:
  text at 7:1, secondary text at 4.5:1 and tertiary at 3:1 on the page,
  cards and sidebar, the accent at 4.5:1 on the page and cards, failures,
  warnings and passes at 4.5:1 everywhere. Ink on
  the accent takes white or the accent's deep shade, whichever reads better.
  `test_quick_appearance` checks every preset and a few garish schemes,
  opaque and translucent.
- Light, Dark and System work with every scheme; `ColorSchemes.source(id)`
  is what `Theme.colorSource` takes, and a scheme that has gone is Steno.
  General's Colors is one `Select`: System, Speecher's schemes, then the
  installed desktop schemes.

Translucency: with Translucent sidebar on and `Appearance.canBlur`,
`Theme.translucent` makes the window's paper (`Theme.sidePaper`) let 15%
(light) or 16% (dark) of the desktop through, and `ClientWindow` asks the
compositor to blur behind its frame. The sidebar's inks are checked against
that paper over a black and a white desktop. The page and cards stay
opaque; search lays its blurred copy of the window on opaque paper. On
Windows, whose Mica fills the whole window, the window drops its drawn
shadow margin and corners for DWM's. With Rounded corners off (General),
the window's corners are square, its own or DWM's. Where
the platform cannot blur (no KWin blur, X11, Reduce transparency,
Transparency effects off, high contrast) it stays opaque, and the row says
why. Never make paper translucent without the blur: text over a sharp
wallpaper does not read.

Layout (General): Framed puts the page on a `Sheet` inset under the title
strip; Split runs it edge to edge beside the sidebar, divided by a rule,
with the page's content starting under the strip. `Sheet` eases between
the two over `Theme.page` (at once under reduced motion), and setup
follows the same setting.

- Type is Atkinson Hyperlegible Next, one family, through `Txt { variant;
  tone; strong }`. Headings are bold; nothing is set in capitals or
  letter-spaced. Use a variant (`labelSmall` for buttons and chips, `code`
  for commands, `transcript` for dictated words, `lead` for a large sample)
  or `strong` for emphasis rather than setting `font.*` in a page. A
  TextEdit, which can't be a Txt, takes `Theme.textFont(variant, strong)`.
- Red means sound is live (the record dot, the level meter) or something
  failed. Blue pencil means you can act. Everything else is ink on paper.
- A page is its title, a line of explanation, then Sections: a heading and
  caption above a raised card of rows with inset dividers. Keep pages dense:
  use the width, put short related things side by side, no empty heroes.
- Radius follows hierarchy: the page sheet is softest, cards and controls
  are firm, rows inside a card have none.
- Icons only where they help find something: the sidebar, a file type, an
  action. No tinted icon squares, no icon on every row.
- No gradients, glows, coloured shadows or decorative washes.
  The popup's voice animations are the one exception: the reflected range and
  the figures of the other popup styles are light and glow. Popup style: Level
  bars shows plain level bars.

## Consistency rules

One thing looks and behaves one way everywhere. Fix a difference in the
shared control or Theme, not in a page.

Choosing:

- Models shows each job's Service Order as one row (`OrderCard`): what
  runs, what comes after it, a Fix while the first can't run, and Edit
  order, which opens the entries in place to drag and remove. Its catalog
  lists every model that can do the job, grouped by service, each with one
  action (`ModelRow`), and choosing writes the order through `ModelChoice`.
  What runs is the row's title, a size up beside a quiet label for its job
  (`SettingRow { label }`).
  Each model in the order shows its choices under its note in a compact
  `ServiceChoiceRow`. Gemini, ChatGPT and Claude use the catalog for model
  selection. Their panels show a compact row only when the job has other
  controls. This computer's cleanup row is compact too.
  Each added cloud service is a group of its own, by name, between This
  computer and Your server; directly before Your server, More speech
  services (`AddServiceCard`) offers those not added, by name, then Your
  own server, and choosing one opens its panel, where saving a key adds it.
  Setup's steps put services in order with `ServiceOrderList`: each service
  first to last with its status, its own choices under it
  (`ServiceChoiceRow`) and a Fix while it can't run. Its Add a service
  offers every cloud service too, by name after the rest, and one added
  without a key opens its Fix sheet on the key field.
- A row's button offers what its model needs before it can run: Download,
  Sign in, Check sign-in or Set up, and only then Use. Every download shows
  Cancel beside its progress (`DownloadProgress`, or a Notice's button).
- A Local Model is listed once, as its row on Models. Details in the row's
  menu opens its facts, pros and cons and speed test under it
  (`ModelDetails`); This computer's panel has only the hardware, the runner
  and storage.
- A model with no job to choose it for (Quick cleanup's, and the two under
  Who's speaking that Meetings runs by itself) is a `DownloadRow`: what it is,
  Download, Cancel, and Delete download, never Use.
- A speech model has three jobs to take, so its action is Use for… with
  Dictation, Meetings during the call and Meetings after the call, and a line
  under its name says those it has. `MeetingModels` holds the two for
  meetings, `MeetingModelRows` shows them under dictation's, and nowhere else
  sets them: Meetings says in one line what runs and whether a call's audio
  leaves the computer, with Change to get here.
- A value a narrower place may change (an App's or App Type's, a Writing
  Profile's first services, one Transcribe batch's) is an `InheritSelect`
  whose first option is the wider place's value, "Same as <place>
  (<value>)" (`Words.sameAs`), and choosing it hands the value back. The
  places, widest first, are the setting's page, the App Type, the App, the
  Writing Profile and the run; core's `planDictation` resolves them and says
  where each value came from, so the "Same as …" text and the run agree. A
  run changes its profile through the profile editor in run mode
  (`ProfileEditor { runMode }`), the same rows worded the same way.
- A service is signed in to or set up once, in its panel on Models, a
  cloud service's API key and address too (`CloudServiceRows`).
  Elsewhere a service that can't run shows its status and a Fix
  (`ServiceStatus`, or a row's Fix in the order), which opens the part of
  that panel that fixes it in a `FixSheet` over the page; nothing else
  copies a sign-in control.
- A provider company has one name everywhere, "ChatGPT" or "Claude", with
  its mark (`Icon { name: "openai" }`, `"claude"`); how it signs in is help
  or its panel's business, never part of the name. A cloud speech service
  shows its company's mark the same way, one size and colour for all,
  through `ModelText.cloudIcon(id)`, which reads the service's `mark`.
- A check means a committed choice. The editor that is open (a profile's
  card on Writing, whose panel is open) is marked `selected`, with no
  check.
- Two to four short options are segments; more, or a list that grows, is a
  `Select` (SchemaRow picks for you), except
  a language: the Spoken language is a `LanguageSelect`, with flags and a
  search, wherever it is chosen. `Chip`s are for choosing several at once or
  inserting a snippet; a schema row of kind `multi` is a chip per option,
  and its value the ids that are on.
- A count of languages a service or Local Model listens for is a link
  (`LinkedText`, or `helpLink` on SettingRow) that opens
  `LanguageList`, the same popover showing only those languages. Following
  it never chooses or opens the card it sits on.
- Languages are named once, in the `spokenLanguage` row's options (English,
  then the language's own name), which cover every code core knows; lists
  of codes take those names (`ModelText.languageOptions`).
- An app is chosen from the apps picker (`AppPicker`: installed apps, apps
  dictated into, Switch to it, or a name or window title), or from the apps
  an App Type's editor lists as Speecher putting there, never by typing its
  id; Writing adds an App for it. A Vocabulary Entry limited to apps names
  those Apps.
- Writing's Your apps is one list: the person's Apps, each with the profile
  it writes with on its row, then the Apps matched only by window title,
  which follow no one type, then the App Types folded into one row, Other
  apps last. Each App has one row (`appentry:<id>`, a type `apptype:<id>`),
  which opens in place to its editor, one at a time.
- A link to what is limited to a profile or an App (the Vocabulary entries)
  lands on that page filtered to it (`vocabularyFor:profile/<id>`,
  `vocabularyFor:app/<id>`), and a search for one entry opens it
  (`vocab:<id>`).
- Every choice about what Speecher keeps or shares has one home, and
  Privacy & data, in the Settings dialog, gathers them: it edits What
  Speecher Keeps, its days and Clear history itself, lists the Apps and App
  Types whose History choice keeps less (`AppsGroup`, read-only, each
  opening its row on Writing, where the editor's History row changes it, as
  Pasting lists the apps that paste differently), and links to Meetings,
  the last dictation, what cleanup sees (Writing) and learning from edits
  (Vocabulary), each saying how it is set there. A link row never copies
  the control it leads to.
- Home's Your setup is the exception, on purpose: quick copies of the
  settings people change most (the dictation shortcut, the microphone, the
  Spoken language, Clean up my words), each writing the same setting with
  the same choices as its home page (a choice its page shows as cards,
  such as Writing's cleanup levels, is segments here), and the speech
  model, which opens Models. Its rows have no `SearchLanding`, so a search lands on the
  setting's home.
- Search (`SearchPalette`, opened from the title strip's `SearchTrigger`
  or Ctrl+K) finds pages, a dialog page's folds, schema rows (by label,
  keywords, section, options and help, `Schema.search`), the person's Apps
  and App Types (`appentry:<id>`, `apptype:<id>`), Writing Profiles and the
  person's rules (`profile:<id>`, `rule:<id>`, which open the profile in its
  panel or the rule to edit), Vocabulary entries (`vocab:<id>`), and on
  Models each service (`service:<group>`, opening its panel) and each model
  of the catalog (landing on its row). Its trail says where a result is:
  "Writing", "Models › ChatGPT", "Settings › Audio › Microphone timing". A
  `SearchLanding`'s `landed` names the row it landed for. While History
  keeps text, its last result is Search History for the words, which
  opens History with them in its search (`historyFind:<words>`). A result
  lands through `Navigation.goToRow`, so every id it offers is a schema
  row, one of those prefixes, or a page.
- `SettingRow` for settings, `ListRow` for data. Rows start their content
  `Theme.rowInset` in from the card and end it the same distance from the
  right.

Press, hover, selection:

- Hover and press are colour changes over `Theme.fast`: `fill` under the
  pointer, `fillStrong` while pressed (`surfaceHover`/`surfacePressed` on
  raised buttons and fields). Nothing grows under the pointer.
- Only a button or a whole-card choice shrinks when pressed: text buttons
  and chips to 0.965, icon buttons to 0.92, `ChoiceCard`s (`OptionCards`,
  Writing's level cards) to 0.98, over `Theme.fast` springy.
  Rows, menus, segments, fields and the header of a card that opens never
  shrink.
- A card that opens is a `Card` whose header has the row wash and a chevron
  that turns over `Theme.base`; its body slides open. Opening never selects
  it. `SettingRow { clickable }` and `Disclosure` work this way.
- A selection glides to the new item over `Theme.slow` springy. A selected
  card keeps its 1 px border and changes its colour and check.
- A control that is disabled fades to `Theme.disabledOpacity`, easing. The
  control owns the fade; a row fades its title and icon, not its help,
  which says why it is off, and the control in it fades itself, so nothing
  fades twice. Something inactive but still
  editable stays legible and says why in its help; it is not dimmed.
- The focus ring shows for keyboard focus only: `visualFocus` on Templates
  controls, `FocusVisible` on custom ones. A text field shows its soft
  focus halo while it is being edited. A custom control that acts has Tab,
  Return and Space, and the right `Accessible.role`.
- Exceptions, named by role: a slider's handle grows while held, a dragged
  order row lifts to 1.02, a switch's knob stretches toward where it is
  going while held and on a flip, and can be dragged, the popup's round
  buttons never take focus. Do not copy them elsewhere.

Shape:

- Radii: `radiusSmall` 4 for small shapes, `radius` 6 for controls,
  `radiusLarge` 8 for cards, panels and menus, `radiusPanel` 12 for the
  sheet. The popup's capsule is one pill, half its bar's height round, and keeps that
  radius as it grows. A shape set concentrically inside another takes the
  outer radius less the gap: a row's wash sits `Theme.washInset` inside its
  card with `Theme.washRadius`; a menu's items are 4 inside an 8 panel; a
  segment's thumb is 3 inside a 6 track. Circles take half their size.
- Borders are 1 px: `sheetBorder` on the shell, `border` on cards and
  controls, `borderStrong` under the pointer and on floating panels, `rule`
  between rows, `accent` for a selection. Focus rings are 2 px.
- Surfaces: `Card` holds a group, `Surface` floats (menus, palettes,
  toasts), `Plate` is recessed under a picture, `Sheet` is the shell's page.
  Do not put a raised card inside a raised card; a form inside a card is a
  `fill` wash.

Layout:

- A form: `FormField` label to control 6, fields and columns 16 apart,
  actions 8 apart. Settings save as they change; an `InlineForm` that adds
  or edits an entry has Save and Cancel.
- Page commands go in `Page.headerActions` at the default 32 px size; list
  and group commands go in `Section.actions` at `size: "small"`. Adding to a
  list goes beside the list's heading and is not primary; primary is for the
  one task that commits work, such as Transcribe.
- An empty list is `EmptyState { compact: true }` on a card (a line on the
  row inset) or a centred `EmptyState` for a page's list and search results.
  List controls never draw their own.
- Deleting something a person made either asks first with `InlineConfirm`
  (a question, what it costs, Cancel and the action) or happens at once
  with an Undo in its toast. Removing a service from an order is
  immediate.
- The title strip is `Theme.titleBarHeight` 52. `Brand` puts the mark 12 in
  from the window's top and left and the window buttons sit 12 in from the
  top and right, in the main window and setup alike. On macOS the buttons
  are traffic lights 20 in from the left (`ClientWindow`'s), and the brand
  starts after them. Framed, the sheet
  starts under the strip; split, the page's surface reaches the top and the
  strip lies over it; the 14 px shadow room around a framed window goes when it is
  maximized and is not padding.
- The sidebar is one flat list with no headings and no subpages: Home,
  History, Transcribe files and Meetings, the pages for what was said,
  then a small gap and Writing, Vocabulary and Models, the pages that set
  dictation up (`NavList`, `gapAfter: "meetings"`). At its foot are the
  update note while an update waits, the speech model in use with its state
  line (`DictationStatus`), which opens what fixes it (`fixPage`, `fixRow`,
  a service's panel on Models when a service is the problem), and Settings,
  marked while a setting there stops dictation.
- Main builds each sidebar page once and keeps it. The page that goes fades
  out behind a `PointerShield` and is then put away, out of the window, so
  nothing reaches it and it draws nothing; it comes back as the person left
  it, scrolled where they left it, its folds and fields as they were. A
  page is built when the person first opens it: built ahead between frames,
  pages froze the window as it opened and laid out wrong.
- Settings opens a dialog over the window (`SettingsDialog`), an item in
  the window rather than a popup, so search and toasts draw over it. Its
  list holds General, Shortcuts, Popup, Audio, Pasting, Privacy & data and
  About (`dialog: true` in `schema/pages.js`); each page is built while it
  shows and destroyed when it goes, so General's phone code and Audio's
  microphone test stop with it. A dialog page is a `Page { inDialog: true }`:
  the dialog's header names it, so it starts with its line of explanation.
  Escape, the close button and a press on the scrim close it, and focus
  goes back where it was.
- A fold holds rows few people change, as its own view of a dialog page:
  Shortcuts' Commands for your own keybindings, Audio's Microphone timing
  and About's What's new (`folds` in `schema/pages.js`, rows in one carry
  `fold`). Its `FoldRow` sits at the foot of its page; pressing it, or
  landing on a row in it, shows the fold in the page's place under a way
  back, and the dialog's heading becomes the fold's title. Escape and the
  way back return to the page; Settings reopens the fold it showed last.
  The dialog host does this once for every fold.
- Something to look at or edit beside a page, such as a service's panel on
  Models or a profile on Writing, opens in a `SidePanel` in the page's
  `overlay`: it slides in over the right of the page, a scrim covers the
  rest, Tab stays inside (`FocusTrap`, which the dialog uses too), and
  Escape, its close button and the scrim close it; while it slides out,
  presses, hover and the wheel go to the page, even where it still lies. One is open at a time,
  and a search or link for a row in it opens the panel and lands on the
  row.
- A long page with several sections, such as Writing, names them in
  `Page.jumps`, and Page draws a `JumpBar` under its heading: a link per
  section, the one in view lit, scrolling its section to the top when
  pressed, and kept at the top once the page scrolls past it.
- A page keeps its id and its rows keep theirs wherever they move, so links
  and searches still land; an old page id lands on the page that took its
  place (see `Navigation`).
- A check (`System.checks`) shows on the page of what it gates, as a
  `HealthRow` with its fix: microphone access on Audio, global shortcuts on
  Shortcuts, accessibility and the virtual keyboard on Pasting, as the
  needs of the delivery steps, and Screen Recording (macOS, while
  screenshots are on) on Writing, under What cleanup sees. Home's session card lists
  the checks that apply in its `Readiness` card (`pages/home`), grouped as
  what dictation needs (a check marked
  `needed`, a microphone, a working speech service, a way to deliver the
  words) and what it works without, each row opening its page: a speech
  service that can't run opens its panel on Models and has a Fix that
  opens the part of the panel that fixes it in a `FixSheet`. Each permission the
  delivery steps rely on is a row of its own, saying what it turns on, with
  its own fix: accessibility always, the virtual keyboard while a step that
  is on relies on it, both among what dictation needs while nothing else
  delivers. Pasting is a row only for a missing tool, which has no check,
  or for words that stay on the clipboard by choice. While all pass the
  card is one line; Run setup again shows either way.
- Setup writes the same settings as the pages, in steps, through parts the
  pages share or once shared. After Welcome: the speech order and Spoken
  language (`ServiceOrderSection`, `SpokenLanguageSection`), Audio's
  microphone test and Input device (`MicCheck`, `MicrophoneInput`),
  Pasting's steps (`DeliverySteps`), a cleanup sample, Clean up my words
  and the cleanup order (`ServiceOrderSection`), and the dictation
  shortcut, big, with what pressing it does; Ready shows Home's `Readiness` card over the draft,
  where a row with a step of its own goes back to that step. A part a page
  shares lives in `pages/<area>/` (or `App/` when two areas share it); the
  cleanup sample and the big shortcut, which only setup shows, live in their
  steps. Each keeps its objectName. What the steps choose waits in `Settings`'
  draft until Finish or Skip setup saves it, so setup, the pages and Home's
  readiness read one set of values. Speech, the microphone and a delivery
  that gets the words somewhere are needed; Finish is always there and
  names what is missing, and no button rewrites a setting to get past a
  step.

Things to avoid, because they read as generated:

- A big number with a small label and a coloured trend arrow as the default
  way to show a statistic. Say it in a sentence or a plain table unless the
  number really is the point.
- Labels above content that repeat what the content says, ALL-CAPS eyebrows,
  "A · B · C" meta strings (use commas or separate elements), "→" on links
  and buttons, a single accented word in a heading.
- A badge or pill for every state. Use plain status text; a coloured dot is
  enough for state that needs attention.
- Sparkle icons for AI. Refinement is copy editing: use pencil marks.
- Copy that sells or narrates ("Morning talker", "Your dictation, at a
  glance"). Say what something is or does.

Motion: everything that changes, moves. Nothing appears or vanishes in one
frame. The rules, after Emil Kowalski's "Great animations" and Benji
Taylor's "Family Values":

- Most motion is under 300 ms and eases out (`Theme.easeOut`). Springy
  overshoot (`Theme.springy`) is for things that land: knobs, thumbs,
  selections. Animate position, scale and opacity, not layout, except for
  height on things that open and close.
- Things fly rather than teleport. Tabs (`Switcher`) slide toward the side
  that was picked; pages slide in the direction the sidebar moved; menus and
  popovers grow from what opened them; selections glide to the new item.
- Things that appear or disappear change height and opacity together:
  `Reveal { open }` for blocks (`sideways` for a control in a row),
  `SettingRow { shown }` for rows, `RowList` for lists. Never toggle
  `visible` on something the person can see.
- A page that has just loaded is simply there: sizes snap on the first
  layout and ease after it (`Grow`), and a list's first rows do not fade
  in.
- When text or a number changes, keep what stays the same still and animate
  only what changed.
- Every animation can be interrupted: drive it from Behaviors and bound
  targets so a new change retargets it, not from one-shot sequences.
- Actions done from the keyboard many times a day (search, shortcuts) get
  the fastest motion or none.
- Delight goes to rare moments (finishing setup, a milestone, sending
  settings to the phone), not to things seen every day.
- Reduced motion keeps the fades and drops the travel: multiply every offset
  by `Theme.movement`, and pass every scale through `Theme.motionScale(s)`.

Every animation is an `Ease` (numbers) or `EaseColor` (colours), never a
bare `NumberAnimation` or `ColorAnimation`, which fall back to Qt's linear
curve: `Behavior on opacity { Ease {} }`, `Ease { duration: Theme.slow;
curve: Theme.springy }`. A height or width that opens, closes or follows
its content uses `Grow on implicitHeight {}`, which takes the values its
item loads with at once; `Reveal` and `Switcher` snap until their window's
first frame. Durations come from `Theme.fast`, `Theme.base`,
`Theme.slow`, `Theme.page` or `Theme.ms(n)`, except a countdown's, which is
the real time it counts (the popup error's `error.dismissMs`); curves from
`Theme.easeOut` (the default), `Theme.easeInOut`, `Theme.springy`,
`Theme.easeIn`, `Theme.breathe` (loops that pulse) or `Theme.steady` (motion
that never settles, such as a sweep, and a countdown draining). Timer
intervals use `Theme.ms(n)` too.

The shared controls already move; use them rather than animating by hand:

| Change | Use |
|---|---|
| Tabs, or any one-of-several views | `Switcher { currentIndex }` beside a `SegmentedControl` |
| A block that appears on demand | `Reveal { open }` (and `Disclosure`, `InlineForm`, `InlineConfirm`, which open through it) |
| A control that folds away in a row | `Reveal { sideways; open }` |
| A settings row that comes and goes | `SettingRow { shown }` (SchemaRow's `hiddenWhen` does it for you) |
| Rows added, removed, reordered | `RowList { values; keyOf }`: replacing the array moves rows instead of rebuilding them. A page's long list takes a `KeyedRows` as its `listModel` |
| A number, word or note that changes in place | `MorphText` (`wrap` for text over several lines); `Section` titles and captions, `StatusText` and `Button` labels already use it |
| A mode of a proof sample | `DiffText { mode }` cross-fades and eases its height |
| Something finished out of sight | `Toaster.show(text, { icon, tone, actionText, action })`, or `actions: [{ text, action }, …]` for two buttons |

## Component catalogue

Every control below is in `Speecher.Controls`.

Controls never import `Speecher.Backend`: the page reads the singletons and
hands the control plain values and options, and its wording too, since
controls have no words of their own (`Words` has the shared ones). Choice
controls show `currentId` and ask for a change through their signal; the
caller sets `currentId`, from the store or from its own state. A disabled
control fades to `Theme.disabledOpacity`.


Layout and rows:

- `Page { title; subtitle; headerActions; overlay; jumps; afterList; inDialog; backText; backPicked(); showing; opened(); putAway() }`: a scrolling page. `showing` says whether the person has it open: Main shows and puts away the sidebar's pages, and a page nothing puts away, as in the Settings dialog, shows from when it is built. `Component.onCompleted` only sets a page up; what a page, or a part inside it, does because the person opened it, such as landing on `Navigation.pendingRow` or checking sign-ins, goes in `onOpened`, which comes each time the page shows, and the reverse in `onPutAway`. With no title the page brings its own heading. `backText` is the way back above the title, which Main sets from `Navigation.returnTo`. `inDialog` leaves out the title and the way back, for a page whose dialog names it. `overlay` holds what lies over the page without scrolling with it, such as a `SidePanel`; what lies there takes the presses, hover and wheel over it with a `PointerShield`, as SidePanel's scrim and the jump bar do, because Qt 6 still shows a press an item accepted to the pointer handlers under it. `jumps` (`[{ label, target }]`) names a long page's sections for its `JumpBar`. A page with more rows than it should build at once sets `listModel`, `listDelegate` and `listSection`: it then scrolls as a ListView (`list`), its content the list's header, and builds only the rows near the view. A row spans the list and centres its content `columnWidth` wide. The list keeps a row that scrolled away to reuse for another, and stacks what it has built in the order it shows it (`ShownOrder { list }`, in `host/`), so Tab goes from the content down through the rows to `afterList`. A row calls `Reuse.pooled(row)` on `ListView.onPooled`, which hides it so Tab passes it by, and `Reuse.reused(row)` on `ListView.onReused`, which shows it again and puts each `Reveal` in it, and each eased value, such as an app badge's colour, straight to its state, with no animation; a row resets the rest of its own state there. The row holding keyboard focus is the list's current row, which stays built while it scrolls away, so a row is a `FocusScope`. What a key moves focus to in the list, such as Tab, comes into view, and something in the content above the rows or in `afterList` comes into view with the rows next to it: far from them the list only estimates where its ends are, so the page first places the list at that end; a row that keeps focus while the person scrolls stays where they scroll it, and focus that comes back to the list from a popup, the Settings dialog or another window, to a row or to the content above the rows, leaves the list where it is. Tab out of a row goes to the row after it by index, and Shift+Tab to the row before, wherever the wheel has left the view: `rowAt(index)` builds a row the list has not and scrolls to it, as History's Down also uses. A list given other entries, as by a new search, takes focus off its rows. Rows that go with the one at the top of the view, as when History clears its newest entries while scrolled far, leave the row after them at the top. With a `KeyedRows` as `listModel`, the list keeps its place as entries change, and the rows it has built move as RowList's do; a new scope (`scopeOf`), such as a filter or a search, lists the rows afresh without motion, as animating most rows away would cost a keystroke more than it shows. Another model changes its rows without motion: History's rows come from its C++ model and simply appear; they move only with the content above them, as History's header eases shut once a cleared search takes away its count of matches. What goes under the rows, such as a section after a long list, goes in `afterList`, right under the last row; a card the rows sit on goes on through `CardSlice`s, as Vocabulary's does. A list's positions start at its `originY`, not 0, so scroll through `flickable` and `reveal(item)` rather than setting `contentY` to 0.
- `CardSlice { first; last }`: one row's stretch of a card, for a list row; stacked, slices read as one card.
- `Section { title; caption; actions; plain; cardPadding }`: a heading over a raised card. Two side by side line up with `minimumHeaderHeight`/`minimumCardHeight` set from each other's `naturalHeaderHeight`/`naturalCardHeight`. Sections stacked outside a Page (in a Reveal or a Switcher view) go in a `Column { spacing: Theme.sectionGap }`.
- `Card`: the raised card on its own. `Surface`: a floating panel (menus, palettes). `Plate`: the recessed panel a page's or setup step's picture sits on.
- `SettingRow { title; help; helpLink; iconName; stacked; clickable; trailingText; shown; first; highlight() }`: one setting with its control on the right; `helpLink` makes that part of the help a link (`helpLinkActivated(at)`).
- `SchemaRow { rowId }` (in Speecher.App): a SettingRow built from the schema.
- `ListRow { title; detail; iconName; titleVariant; titleTone; wrapTitle; detailLines; first; clickable; selected; trailing; actions }`: a data row, not a setting. `trailing` always shows (a value, a status); `actions` are buttons that show on hover or focus. Rows that need more lay out their own content in the default slot. Return and Space with Ctrl, Alt or Meta held are left to the row's user, as History's rows use Ctrl+Return to paste again.
- `RowList { values; keyOf; entry(key); first }`: a non-scrolling list of rows that animates adds, removes and moves. Delegates take `required property string key`, read `list.entry(key)` (still there while a row fades out) and set `first: index === 0 && list.first`.
- `KeyedRows { values; keyOf; scopeOf; entry(key) }`: the model under a RowList, and under a page's long list: a new `values` array inserts, removes and moves rows by key instead of resetting them, and a new scope lists them afresh. `RowMotion` holds the motion both lists give their rows.
- `Disclosure { title; help; trailingText; open; highlight() }`: a row that opens to more rows.
- `Reveal { open; sideways }`: content that opens and closes in place. It takes its state at once until its window has laid it out once, so one built open, as a long list's row for an open entry, shows whole, and again while it is out of the window, as on a page put away. Rows inside draw their divider unless the Reveal starts its card, so no `first: false` is needed.
- `Switcher { currentIndex }`: one of several views, sliding between them. Its size and its view are simply there until its window has laid it out once, and while it is out of the window, as a Reveal's are. `width: implicitWidth` sizes it to the current view, for buttons that swap in a row.
- `FormField { label; help }`: a label and help around one input in a form.
- `SidePanel { title; status; statusTone; iconName; closeText; headerActions; open(); close(); reveal(item); closed() }`: a panel over the right of a page, in `Page.overlay`, with its own scrolling content. `open()` moves focus into it; closing gives focus back. `reveal(item)` scrolls to an item in it and follows it until it, and what holds it, have stopped growing, as a question does.
- `JumpBar { labels; currentIndex; picked(index) }`: links to a long page's sections, the one in view lit; the page scrolls and follows the scroll. Tab reaches it once; Left and Right move within.
- `FocusTrap`: keeps Tab inside something modal that is an item in the window (the Settings dialog, a SidePanel).
- `PointerShield { color; around; takesHover; takesWheel; closeRequested() }`: a rectangle that takes every press, hover and wheel turn over it, leaving a press to the control on it that grabbed it: the scrim under the Settings dialog, the search palette, a fix sheet and a SidePanel, the pinned jump bar's strip, and a page leaving Main as it fades, which stays enabled so its controls don't dim. A left tap on it beside `around`, the card it lies around, says `closeRequested()`. The pinned jump bar's strip sets `takesWheel: false` and stops short of the scroll bar, so the page still scrolls under the pointer. A fix sheet, a `T.Popup` whose own modal handling already keeps hover and the wheel from the page, sets both `takesHover` and `takesWheel` to false.
- `InlineForm { open; title; saveText; canSave; error; note }`: an add or edit form in place, instead of a dialog; `error` says why a save was refused, and `note` when its changes save (`Words.savesOnPress(saveText)`). An editor that saves each change at once says `Words.savesAsYouGo` instead.
- `InlineConfirm { open; text; detail; confirmText; variant; leading }`: the question before an action that can't be undone: always a question and what it costs; leading (a check box) goes under them.
- `EmptyState { iconName; title; text; compact }`: what an empty list says. compact on a card, centred elsewhere.

Choosing:

- `Switch`, `CheckBox`, `Slider { format }`.
- `SegmentedControl { options; currentId; activated(id) }`: two to four short choices in a row.
- `Select { options; currentId; placeholder; emptyText; chosen(id) }`: a dropdown. Its menu, like every menu, is as wide as its widest option (up to `Theme.menuMaxWidth`, past which a label elides before the check); with no options it says `emptyText`.
- `InheritSelect { inheritedText; choices; currentId; chosen(id) }`: the Select for a value a narrower place may change. Its first option, id "", is `inheritedText`, the wider place's value as `Words.sameAs(place, value)` words it, marked with a link; `choices` follow. Without `inheritedText` it is a plain Select, for the widest place.
- `LanguageSelect { options; currentId; shownId; placeholder; searchText; clearText; emptyText; chosen(id) }`: the current language's flag and name, opening a `LanguagePopover` to choose from. `shownId` is what the button shows when the checked option stands for another language, as a later speech service's "Same as Spoken language" does.
- `LanguagePopover { languages; currentId; choosing; searchText; clearText; emptyText; align; openFrom(item); chosen(id) }`: languages with their flags under a search field that filters by English name, own name or code; arrows, Return and Escape. `choosing` checks `currentId` and picks; without it the list only shows. It grows from what opened it, as menus do. An option's `icon` stands in for the flag (Automatic).
- `OptionCards { options; currentId; activated(id) }`: a few choices as cards with help, as tall as the tallest, each with its icon if it has one, and with a `sample` (what the choice makes of the same words) under a rule if it has one, as Writing's cleanup levels do. `ChoiceCard` is its card.
- `Chip { text; iconName; checkable }`: small choices or snippet buttons in a Flow.
- `OrderedList { ids; options; statusOf; rowControl; rowDetail; minCount; addLabel; allAddedText; emptyText }`: an ordered list to drag, reorder, add to and remove from; `rowControl` puts a control at each row's end, such as a Fix, and `rowDetail` a line of choices under its name; `minCount` rows always stay. An option's `help` shows under it in the add choices; once every option is listed, the add row says `allAddedText` instead.

Input:

- `TextField { iconName; variant; secret; trailing }`, `SearchField`, `SuggestField { suggestions; committed }`, `TextArea { mono; minHeight }`: all draw `InputFrame`. `variant: "title"` sets a name edited where a title would be. Fields default to `Theme.fieldWidth`, and `Select`, `SuggestField` and `ShortcutField` to `Theme.selectWidth`, so choosers line up in a column of rows; leave them at that in settings rows.
- `ShortcutField { keys; size; emptyText; listeningText; clearText; escapeRecords; keyAlone; takesAlone; recorded(keys) }` (`size: "large"` for a page's picture of its shortcut), and `KeyCombo { keys; size; pressed; lit }` / `KeyCap { text; size }` to show keys.

Actions and menus:

- `Button { variant; size; iconName; trailingIcon; trailing; busy; tooltip }`, `IconButton { iconName; tooltip }`, `TextLink { text; iconName; variant; quiet; maximumWidth }` for a link in a line of text; `quiet` is secondary ink rather than pencil, for a page's path in its title, and past `maximumWidth` the text wraps beside the icon. `LinkedText { plainText; link; activated() }` is a Txt with one part of it a link (Tab reaches it, and a click goes no further than the link). `trailing` ends the button with an item, such as the `KeyCombo { size: "small" }` of its key.
- `CopyButton { text; tooltip; copiedText; copied() }`: icon-only without text; the caller copies on `copied`.
- `Menu { items; currentId; minWidth; picked(id) }`: a menu declared inside what opens it, as wide as its items need and at least `minWidth`. It closes when the item it is declared in is hidden, as a long list's row is when the list sets it aside for another entry, and when the person scrolls the page or panel that item lies in, as desktop menus do; the page moving by itself, as a list's header changes height or the page brings a row into view, leaves it open. A wheel turned over an open menu scrolls its list, never the page; turned anywhere else it scrolls the page, which closes the menu. A Select's menu and a LanguagePopover do the same. Each builds its rows, and measures them, when it first opens. `MenuButton { label; items; confirm(text) }` is a Button with one. `MenuItem` (an icon or a language's `flagCode`) and `MenuPopup` are their parts, shared with Select and LanguagePopover.

Status and feedback:

- `StatusText { text; tone; busy; indicator; maximumWidth }`: a state in words, with a dot or spinner; past `maximumWidth` it wraps, as a check's error beside its button does. `tone: "live"` is sound being heard (a pulsing red dot, the text stays secondary); `tone: "tertiary"` is a state waiting its turn.
- `Notice { text; tone; indicator: dot|icon|none; inset; actionText }`: why something needs attention, and its fix.
- `Badge { text; tone; dot }`: a short outlined word, for menu entries and small labels, not for every state.
- `StatusDot { color; pulse }`, `Spinner`, `ProgressBar { value; indeterminate }`. What moves on its own, as these and `Waveform` and Transcribe's caret do, moves only while it is in a window, so a page put away costs no frames.
- `Tip { text; detail }` for a control's tooltip, which goes when the person scrolls the page under the control, as a menu does, or `HoverTip { text; detail; shown; delay }`, which builds it the first time it shows, in a control a long list may hold many of, `PointTip { text; detail; shown; pointX; pointY }` for a chart's, both drawing `TipBody`.
- `Toast` (one in the window) shows what `Toaster.show(...)` posts.
- `MorphText { text; wrap; maximumLineCount; elide }`: text that animates only its changed characters, or fades when it runs over several lines.

Pictures of speech:

- `Waveform { level; active; fitWidth; compress; threshold; fadeOlder }`: live input level.
- `RatingBars { bars; appearance: compact|wide }`: ratings out of ten.
- `StepNode { number; title; detail; stage }`: one stop in a run of steps; wrappers lay them out and draw the lines.
- `DiffText { segments; mode: marked|spoken|result }`: an edit marked like a proof; also `html(segments, mode)` for the same marks elsewhere.
- `AppIcon { name; iconName; source }` (an installed app's icon from `image://appicon`, the initial until it loads or where there is none), `Icon { name }` (a Lucide name, or a company's mark from `brands.js`: ChatGPT's, Claude's and the cloud speech services' companies'), `Flag { code; size }` (a language's round flag, one per code, from the bundled circle-flags SVGs, the same on every platform).

Helpers:

- `Grow on implicitHeight {}`: a size that eases after its item loads; `snapping` takes values at once.
- `Deferred { when; sourceComponent }`: content hidden at rest, such as a folded editor, what a closed side panel holds or a view not chosen, built the first time `when` holds and kept from then on, so a page builds only what shows.
- `ScrollWatch { item; active; scrolled() }`: says when the person scrolls a view item lies in while active, as that view's `WheelScroll` says: the page, a side panel, any Flickable holding item with a WheelScroll, but not a list that only lays out rows, such as a `RowList`. It closes a menu or tip opened from item.
- `PageWatch { item; active; putAway() }`: says when Main starts to put away the page item lies on while active. A `MenuPopup` and a fix sheet close on it, so nothing stays open over the next page or opens again when the page comes back.
- `WheelScroll { scrolled() }`: wheel and touchpad scrolling for the Flickable it is declared in, once a view inside that one has no further to go, with a glide per wheel notch and a coast after a touchpad flick, which go on as far as the turn takes them while what lies above the view changes height, as a list's header easing open or shut moves the view with it. A press anywhere in the view stops either where it is and goes on to what it pressed, and while it is held the wheel leaves the view there. `scrolled()` says the person scrolled the view: the wheel, a touchpad, its scroll bar or a touch drag, and each frame of the glide or coast after, never code placing it.
- `ScrollBar`: `T.ScrollBar.vertical` on a scrolling view. It is in view whenever the view holds more than it shows, at rest too, so a long page or list says it runs on, and it darkens under the pointer. The rows of a `Select` or `Menu` list end its `gutter` before it.
- `RichText.escape(s)`: text made safe to put in rich text, before adding markup.

In Speecher.App, besides SchemaRow:

- `SettingsDialog`: the Settings dialog, its list and the page or fold it shows (see Consistency rules). `FoldRow { foldId }` is a fold's row at the foot of its page.
- `Sidebar` and `NavList { pages; currentId; gapAfter; activated(id) }`: the flat list of pages, which the dialog's list shares.
- `DictationStatus`: whether a dictation can start as set and with which speech model, as plain values (`speechState`, `stateLine`, `problems`, `warns`, `fixPage`, `fixRow`, `next` for a pending choice), which the sidebar's foot, Home's readiness and Your setup read.
- `ModelChoice` saves both orders and handles pending choices and Undo (see Wiring plan).
- `CleanupLevel { current; off; options; choose(id) }`: Clean up my words as one choice, Off or a level, with the toast whose Undo puts back dropped rule switches. `options` is Off, then the levels, each with its label and help, which Home's segments and Writing's cards both show; `off` is whether cleanup is off.
- `SearchLanding { rowIds; target; landed() }`: where a search for schema rows lands when no SchemaRow stands for them (a custom row, a Disclosure, a card or a section). Once the page it is on shows, it scrolls to target and emits landed so the target can flash or open. It opens nothing that hides target: a section folded away until a choice makes it apply opens for a search only where its page says so, as Writing's Custom system prompt does when a search lands in it.
- `AccessibilityNotice { what; shown }`: one line at the top of a card whose rows need desktop accessibility, while it is off, saying what of the card needs it and linking to Home's row for it.
- `HealthRow { rowId; checkId }`: a schema row showing one of `System.checks` with its fix; items inside follow the fix button. `AccessibilityMenu` is the desktopAccessibility row's menu that stops keeping it on. `StateText { stateId }` words a sign-in or check state, and `States` (states.js) maps states to tones: a state to sign in to, turn on or set up is `warning`, one that failed or can't be used `negative`.
- `ServiceOrderList { role }`: a job's Service Order, speech or refinement, on an `OrderedList`: each service with its status and a Fix while it can't run, its `ServiceChoiceRow` under it, saving as it changes.
- `ServiceChoiceRow` shows the model and a later speech service's Spoken language with "Same as Spoken language" first. ChatGPT and Claude offer Thinking and Speed where supported. A Local Runner and an OpenAI-compatible server offer Thinking from None to High. When Astra handles both jobs in one request, cleanup sets Thinking and speech sets Speed. In `compact` mode it shows only the controls for Thinking, Speed and language and the notes about their values.
- `ServiceOrderSection { role }`: a ServiceOrderList under the order row's label and help, as setup's speech and cleanup steps show it.
- `ModelText.hasFix(service, signInInDoubt)`: whether a Fix for the service has a panel on Models to open, which ServiceStatus, ServiceOrderList and Home's readiness ask alike.
- `AppsGroup { rowId; entries; detailOf; changeActivated() }` (pages/apps): the Apps and App Types a dialog page lists under a row's label (Pasting's apps that paste differently, Privacy & data's apps that keep less), each an `AppLinkRow` opening its row on Writing, or one quiet line and a link to Writing when there are none; `Schema.apps.typeLink` and `appLink` make its entries.
- `ServiceStatus { role; serviceId }`: under Run with (Transcribe files and Meetings), what a service the batch runs with still needs and how to sign in, with Check again and Fix; folded away while it is ready and before the first check answers.
- `FixSheet { openFor(role, serviceId) }`: the part of a service's panel on Models that fixes it (Gemini's, ChatGPT's or Claude's sign-in, This computer's part for the job, or the job's server) in a modal sheet over the page, with Open Models (Open This computer for its part), which opens the panel and leads back to setup when opened from there.
- `ShortcutRecorder { rowId }`: a shortcut setting's ShortcutField wired to Settings, for the shortcut rows on Shortcuts, Home's Your setup and setup's hero.
- `Usable.usable(spec)`: whether a row can be used now, by its schema `usableWhen` (blur, accessibility, automaticDownloads, screenshotReader). `Usable.turnedOn(spec, GraphicsInfo.api)`: whether a greyed row's condition holds, its `enabledWhen` and, with `needsShaders`, a window that can draw the popup's figures; the saved value still shows. SchemaRow and search read both; a page doesn't disable a row by its own logic.
- `CommandChip { command }`: a command in code type with a copy button.
- `StartCommandRow`: the `startCommand` row, the command that starts one dictation with a copy button, wherever the desktop gives no shortcut.
- `CommandsRow { rowId }`: a schema row's `commands`, each with a copy button: the commands that finish, cancel and toggle a dictation and those that record a call, beside the start command in Shortcuts' Commands fold (on the page itself where the desktop gives no shortcuts) and setup's Shortcut step.
- `Sheet { side }`: the page a window shows beside its side column, framed or split as `Theme.split` says.
- `Brand { title; detail; detailTip }`: the mark and the window's name in the title strip, for the main window and setup.
- `LanguageList { show(at, codes) }`: a LanguagePopover that only shows the languages a service or model listens for, named and worded.

## Building pages

- `Page { title; subtitle; headerActions: [...] }` holds `Section`s. Its
  title is `Schema.page(id).title`, and a Section holding schema rows takes
  `Schema.row(id).section`, so a page never retypes a title.
- `Section { title; caption; actions: [...] }` puts its title above and its
  children on a raised card; `plain: true` drops the card for content with
  its own surface. Custom rows inside a card keep the `Theme.rowInset`
  inset SettingRow and ListRow use.
- Lists that change: give the data to a `RowList` as `values`, with
  `ListRow` delegates, or, for a page's long list, to a `KeyedRows`. Don't clear and refill a ListModel, and don't toggle
  `visible` on rows or empty states; use `Reveal` or `SettingRow.shown`.
- A custom row that stands for a schema row gets a `SearchLanding`, so a
  search for it lands somewhere.
- `SchemaRow { rowId }` renders a schema row with the right control.
  `SettingRow { title; help; iconName }` with a custom control inside covers
  anything the schema can't describe.
- Add the page's rows to `qml/Speecher/Wording/schema/<area>.js`, and their
  value rows to the table in `host/QuickSettings.cpp`. Row fields
  are documented at the top of `Schema.qml`. Give rows good `keywords`; search
  depends on them. A row in a fold carries `fold`, and a row on Models its
  `view` and `panel`, so a landing opens them first.
- A new page goes in `schema/pages.js` and in `QuickNavigation`'s
  `mainPages()` or `dialogPages()`, in the same order; a page that takes
  another's place adds the old id to `QuickNavigation::aliases()`.
- Templates controls (`QtQuick.Templates`) have no implicit size: set
  `implicitWidth`/`implicitHeight`. Do not import `QtQuick.Controls` (it
  brings a platform style) or Kirigami.
- Don't name an id after a built-in property (`palette`, `data`, `state`,
  `parent`, `children`, `font`).

## Checking

`ctest -R speecher_quick_pages` opens Main, the setup assistant and the popup
as the daemon does, over the real Backend, in light and dark, and visits every
page, a few searches, every setup step and every popup state. Any warning the
QML engine reports fails it; fix all of them. `ctest -R speecher_qmllint` runs
qmllint over the UI's modules, and `.qmllint.ini` makes any lint warning fail
it. A page is done when you have looked at it in both themes yourself.

With `SPEECHER_GRAB_MAIN_WINDOW=<file.png>` set, the daemon saves the real main
window a moment after each time it shows it, since a headless compositor lets
no other client take a screenshot. `packaging/verify-appimage.sh` uses it to
check that the packaged UI opens.

With `SPEECHER_UI_CAPTURE_DIR=<dir>` set, `everyPageAndSearchLoads` and
`everySetupStepLoads` save a PNG of the window after each step, the window
grown to show the whole page, for UX review: every page and dialog page
(and the end of each), each fold, a landing on a row of each kind, a few
searches, Models' two views, Edit order, a model's menu, each service's
panel and a narrow window, Writing's sections, a profile panel, an app's
editor and the App Types, and the sidebar's foot warning. A new view gets a
step there. `.github/workflows/ui-capture.yml`
does the same on macOS and Windows for a push to `ui-capture/<name>`.
