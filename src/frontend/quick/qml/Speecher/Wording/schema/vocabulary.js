.pragma library

// The Vocabulary page's rows and wording. The list itself lives in Library;
// these rows give it labels, help and search terms, and land a search on
// the list with the filter that shows them.
var rows = [
    { id: "vocabularyEntries", page: "vocabulary", section: "Your vocabulary", kind: "custom",
      label: "Spellings",
      help: "Names and words to spell your way. Key terms go to the speech service as hints, and refinement reads every spelling.",
      keywords: "words names spelling jargon dictionary terms custom vocabulary add import csv" },
    { id: "bindingRules", page: "vocabulary", section: "Your vocabulary", kind: "custom",
      label: "Replacements & snippets",
      help: "Say a phrase, get exact text, including several lines. {date} and {time} become today's date and the time.",
      keywords: "replacement snippet text expansion shortcut phrase template date time import json" },
    { id: "learnedCorrections", page: "vocabulary", section: "Your vocabulary", kind: "custom",
      label: "Learned corrections",
      help: "Spellings and replacements Speecher learned from your edits.",
      keywords: "corrections fixes heard corrected learned undo confidence edits" },
    { id: "vocabularyKeyTerm", page: "vocabulary", section: "Your vocabulary", kind: "custom",
      label: "Key term", help: "Sent to the speech service as a hint, so it hears the term. Refinement uses every spelling either way.",
      keywords: "hint speech service keyterm boost" },
    { id: "vocabularyContext", page: "vocabulary", section: "Your vocabulary", kind: "custom",
      label: "Context", help: "Refinement reads this to decide when the words you said mean this term.",
      placeholder: "The container platform, when I talk about clusters or deploys",
      keywords: "meaning when applies" },
    { id: "vocabularyProfiles", page: "vocabulary", section: "Your vocabulary", kind: "custom",
      label: "Limit to",
      help: "Under any other writing profile, or in any other app, neither the speech service nor refinement gets it.",
      keywords: "writing profile app only these limit scope per-app" },
    { id: "vocabularyLimit", page: "vocabulary", section: "Your vocabulary", kind: "custom",
      label: "Key term limit", help: "Claude takes up to 100 key terms; refinement uses the first 1000 spellings.",
      keywords: "limit maximum count how many" },

    { id: "correctionLearningControl", page: "vocabulary", section: "Learning from your edits", kind: "choice",
      label: "Learn from my edits",
      options: [
          { id: "off", label: "Off", help: "Keep existing entries and stop learning new ones." },
          { id: "accessibility", label: "Accessibility", help: "After pasting, Speecher reads your edits through desktop accessibility." },
          { id: "screen", label: "Screen + AI", needs: "hasScreenLearning",
            help: "After pasting, Speecher looks for spelling changes in the window or monitor you share." }
      ],
      keywords: "learn automatic fix edits watch corrections" },
    screenRow("screenLearningProvider", "Vision provider",
              "Changing providers disconnects sharing. Your cleanup settings stay the same.",
              "cloud local server ChatGPT Claude"),
    screenRow("screenLearningModel", "Vision model", "Choose a model that can read images or enter its ID.", "AI screenshots"),
    screenRow("screenLearningEffort", "Thinking", "", "reasoning effort"),
    screenRow("screenLearningSeconds", "Watch after pasting", "How long to watch for edits after each paste.", "time duration",
              { kind: "slider", min: 5, max: 120, unit: "s" }),
    screenRow("screenLearningExcludedApps", "Excluded apps", "Skip screen learning when you dictate into these apps.", "exclude ignore private"),
    screenRow("screenLearningSource", "Screen sharing", "", "share window monitor privacy disconnect")
];

function screenRow(id, label, help, keywords, extra) {
    return Object.assign({ id, label, help, keywords, page: "vocabulary", section: "Learning from your edits",
                           kind: "custom", needs: "hasScreenLearning", hiddenWhen: { id: "correctionLearningControl", notEquals: "screen" } }, extra)
}

// What each filter shows, and the row a search for it lands on.
var filters = [
    { id: "all", label: "All", row: "vocabularyEntries" },
    { id: "spelling", label: "Spellings", row: "vocabularyEntries" },
    { id: "replacement", label: "Replacements", row: "bindingRules" },
    { id: "learned", label: "Learned", row: "learnedCorrections" }
];
function filterFor(rowId) { return (filters.find(f => f.row === rowId && f.id !== "all") || {}).id || "" }
function shows(filter, entry) {
    return filter === "spelling" ? entry.kind === "spelling"
         : filter === "replacement" ? entry.kind === "replacement" && !entry.learned
         : filter === "learned" ? entry.learned
         : true
}

// The page's words: its list, editor, import and learning.
var t = {
    yourVocabulary: "Your vocabulary",
    add: "Add",
    import_: "Import",
    importTitle: "Import spellings from CSV, or snippets from JSON",
    importFiles: ["Vocabulary files (*.csv *.json)", "CSV spellings (*.csv)", "JSON snippets (*.json)", "All files (*)"],
    nothingNew: "That file has nothing you don't have.",
    search: "Search",
    limitedTo: "Limited to",
    anyLimit: "Any limit",
    newEntry: "New entry",
    editEntry: "Edit entry",
    whenYouSay: "When you say",
    write: "Write instead",
    writeHelp: "Leave it empty to keep the words spelled as you typed them. Several lines are fine. {date} and {time} become today's date and the time.",
    replacementPlaceholder: "Sent on {date} at {time}",
    everyProfile: "Every profile",
    everyApp: "Every app",
    addApp: "Add app",
    // Add app adds the App it picks to Apps at once, unlike the limit.
    addAppSaves: "Add app adds a new app to Apps right away; the limit saves with the entry.",
    removeApp: name => "Remove " + name,
    use: "Use it",
    useHelp: "Off, Speecher keeps it here and doesn't use it.",
    keyTermTip: "Key term: sent to the speech service as a hint.",
    off: "Off",
    noEntries: "No vocabulary yet",
    noEntriesHelp: "Add a name you say often, a phrase that becomes exact text, or import a list.",
    noMatch: "Nothing matches",
    noMatchHelp: "Try another spelling or filter, or add it as a new entry.",
    noLimited: "Nothing is limited to it yet",
    noLimitedHelp: "Add an entry and limit it here, or widen the filter.",
    undoCorrection: "Undo last correction",
    learningHelp: "New spellings apply in every app. Find them under Learned to edit or remove them.",
    screenUnavailable: "Screen learning is unavailable on this desktop.",
    shareWindow: "Share window",
    shareMonitor: "Share monitor",
    disconnect: "Disconnect",
    connected: "Speecher pauses capture between dictations. Sharing ends when you disconnect or quit.",
    chooseSource: "For a shared window, Speecher checks for your pasted text on this computer first.",
    installReader: "Install Tesseract with English data to share a single window.",
    monitorPrivacy: "Sharing a monitor includes anything over the active window, even notifications from excluded apps.",
    consent: destination => "By sharing, you let Speecher send your transcript, vocabulary hints and images of the shared area to " + destination + " after each paste.",
    cloud: name => name + " in the cloud",
    local: "the local runner on this computer",
    endpoint: url => url || "your configured server",
    proxy: (name, url) => name + " through " + url,
    aRemovedApp: "a removed app"
};

// "Imported 2 entries.", or that nothing was new.
function importedText(added) {
    return added ? "Imported " + added + (added === 1 ? " entry." : " entries.") : t.nothingNew
}
function importFailedText(error) { return "Nothing imported. " + error }
// "Learned from 4 edits, 92% sure."
function evidenceText(entry) {
    if (!entry.evidence) return "Learned from your edits."
    return "Learned from " + (entry.evidence === 1 ? "1 edit" : entry.evidence + " edits") + ", "
        + Math.round(entry.confidence * 100) + "% sure."
}
function usesText(uses) { return uses === 1 ? "1 use" : uses + " uses" }
// "2 entries are limited to this profile.", the line beside a link to them.
function limitedHere(count, place) {
    return count === 0 ? "No vocabulary entries are limited to this " + place + "."
         : (count === 1 ? "1 vocabulary entry is" : count + " vocabulary entries are") + " limited to this " + place + "."
}
var showThem = "Show in Vocabulary";
