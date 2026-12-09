# Settings in a dialog, and three pages for what people change

Status: accepted, 2026-12-08. Amends
[0010](0010-apps-service-order-and-history.md): the Apps page and Services
are gone, and their parts live on Writing and Models. Amends
[0011](0011-refinement-rules.md): a Writing Profile may follow a default
Cleanup Level, and changing that default drops the built-in rule switches of
every profile that follows it.

## Context

The sidebar had eleven top-level pages and their subpages, in the order a
dictation goes: Dictation with Microphone and Popup & sounds under it,
Speech to text, Refinement with Writing profiles, Apps, Pasting, Services
with This computer, and General with Privacy & data, Appearance and Updates.
Settings a person changes once sat beside settings they change every week,
one group open at a time.

- A model was chosen in three places. Speech to text and Refinement each
  held a Service Order, Services held the sign-ins and servers, and This
  computer held the Local Models. Choosing a model meant reading three
  pages and comparing services by a line of ratings.
- How words come out was spread over Refinement (the level, the service
  order, what cleanup sees), Writing profiles (the profiles and their
  rules) and Apps (which app writes with which profile).
- Every profile stored its own Cleanup Level, so "clean up a bit more
  everywhere" meant editing each profile.

## Decision

**A flat sidebar.** Home, History, Transcribe files and Recordings, the
pages for what was said, then Writing, Vocabulary and Models, the pages
that set dictation up. No subpages. At its foot, the speech model in use
with its state, which opens what fixes it, and Settings.

**Settings in a dialog.** Settings opens a dialog over the window with its
own list: General (with the look), Shortcuts, Popup, Audio, Pasting,
Privacy & data, About (with updates). Rows few people change sit in folds,
views of their page: Shortcuts' commands for your own keybindings, Audio's
microphone timing, About's What's new.

**Models** replaces Speech to text, Services and This computer. It shows
each job's Service Order as one row and every model that can do the job,
grouped by service, with its ratings, languages and size and one action.
Use puts a model first and the old first leaves the order, with Keep as
backup and Undo in its toast. A service's sign-in, server and options live
in its side panel.

**Writing** replaces Refinement, Writing profiles and Apps: the Cleanup
Level, the profiles (each opening in a side panel), the person's Apps and
App Types with the profile each writes with on its row, the rules, and what
cleanup sees. The cleanup Service Order moved to Models.

**A default Cleanup Level.** `cleanupLevel` is the default (Light, Medium
or High), and a profile follows it unless it sets its own (`cleanup` empty).
Writing's level cards and Home's Your setup set it. Changing it drops the
built-in rule switches of the profiles that follow it, and the toast's Undo
puts them back. On first start every profile at the Other profile's level
follows the new default, so nobody's resolved level changes.

**Old ids keep working.** Page ids `dictation`, `feedback`, `microphone`,
`appearance`, `updates`, `speech`, `services`, `refinement`, `profiles` and
`apps` map to the page that took their place, for saved links and anything
that still sends them. Row ids did not change.

## Consequences

- An app's profile, pasting and History choice are set on Writing; Pasting
  and Privacy & data list the apps that differ, read-only, each opening its
  row there.
- Services and their sign-ins live once, in their panels on Models;
  elsewhere a service that can't run shows its status and a Fix sheet with
  the same parts.
- Some parts only the setup assistant shows now (`ShortcutHero`,
  `RefinementSample`, `ServiceOrderSection`). They keep their places and
  objectNames.
- The UI's own QML names only real page ids; a test fails on an old one.
