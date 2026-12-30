# Vocabulary

The user keeps a list of words Speecher should spell their way, phrases that become exact text, and corrections it learned from their edits. The Vocabulary page lists every entry with its use count, and an Add form takes "When you say", an optional "Write instead", a Key term switch, context and limits. The same list takes terms from the command line.

## Sub-features

- `cli-add`: `speecher vocabulary add <terms...>`.
- `cli-duplicate`: a term already in the list, in any case, is skipped and named.
- `ui-add`: the page's Add form.
- `import`: Import from a file.
- `filter`: All, Spellings, Replacements, Learned, and search.

## How to get to it (user POV)

- Sidebar: Vocabulary.
- CLI: `speecher vocabulary add <terms...>` (with no running app it writes the settings directly).

## Driving it

Preconditions: baseline. Works on all three platforms, Windows included, because it needs no provider.

| Action | Command | Proof |
| --- | --- | --- |
| Add from the CLI | `$S cli vocabulary add Zyxwordle "Speecher CLI"` (`& $W cli vocabulary add Zyxwordle "Speecher CLI"`) | exit 0 and no output |
| Read back on Linux | `$S conf \| grep -A1 "^\[vocabulary\]"` | The saved entries include both terms with source `manual`. |
| Duplicate | `$S cli vocabulary add zyxwordle` | stdout or stderr says `Already in the vocabulary: zyxwordle`, exit 0 |
| Open the page | Linux desktop: click the AT-SPI `page tab` `Vocabulary`. macOS: click the `AXRadioButton` `Vocabulary`. Windows: click the sidebar row by pixel. | the page lists `Speecher CLI` and `Zyxwordle`, each `0 uses`, without a restart |
| Add from the page | click `Add` (macOS id `...vocabularyAdd`), type `Qorbitel` into "When you say" (macOS id `...vocabularySay`; on Linux and Windows it has focus after Add), scroll down, click the form's `Add` beside Cancel | `Qorbitel` heads the list; the summary reads `Cleanup uses all 3 spellings` |
| Edit from the page | click an entry, type in "When you say", press Escape, clear what you typed, press Escape | the form opens in the row's place with focus; the first Escape says `Save or cancel this first.`; the second closes it and the row has the focus ring |
| Side effect | Linux: `grep -o 'term[^,}]*' /tmp/spe-verify/config/io.github.firemonster612/speecher-verify.conf`. macOS: `defaults export com.io-github-firemonster612.speecher-verify - \| python3 -c 'import plistlib,sys,json;print([e["term"] for e in json.loads(plistlib.loads(sys.stdin.buffer.read())["vocabulary.entries"])])'`. Windows: `reg query "HKU\<admin SID>\Software\io.github.firemonster612\speecher-verify\vocabulary" /v entries` | all three terms, `"source":"manual"` |

## Gotchas

- This CLI only supports `vocabulary add`. `vocabulary list` exits 2. Read back through the Vocabulary page or the saved settings.
- Enter in "When you say" doesn't save. The form's Add button sits below the fold at 1280x720 and 1280x800; scroll to it.
- On macOS the form's Add button enters the accessibility tree only once it is scrolled into view; re-read the tree after scrolling.
- On Linux desktop, AT-SPI reports the focused element as a "layered pane". Typed text still lands in the field; check with a screenshot.
- The summary line names the speech service's key-term budget: "E2E stub takes no key terms" with the stub, "2 of 100 key terms go to Claude" on the Windows release build.
