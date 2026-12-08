// The Writing page's wording: the jump bar, the cleanup level cards, the
// profile cards, Your apps and Your rules. Names, levels and tones come in
// already worded (Library, the apps schema); this only puts them together.
.pragma library

var text = {
    jump: { level: "Level", profiles: "Profiles", apps: "Apps", rules: "Rules", context: "What cleanup sees" },

    cleanupLevel: "Cleanup level",
    levelCaption: "The level every writing profile follows unless it sets its own. Off turns cleanup off in every app.",
    offCaption: "Cleanup is off in every app, so your words are pasted as spoken. Pick a level to turn it on.",
    youSay: "You say:",
    off: "Off",
    offHelp: "Pastes your words as spoken in every app, with no cleanup or translation.",
    change: "Change",

    profiles: "Writing profiles",
    newProfile: "New profile",
    newProfileHelp: "Follows the cleanup level above.",
    everyOtherApp: "Every other app",
    cleanupOff: "Cleanup off",
    duplicate: "Duplicate",

    findApp: "Find an app",
    test: "Test",
    noAppFound: query => "No app called “" + query + "” yet. Apps Speecher doesn't recognize write with Other apps' profile.",
    openOtherApps: "Open Other apps",

    promptCaption: "A custom system prompt. Most people keep the built-in rules.",
    customPrompt: "Custom prompt",
    contextCaption: "Context helps it spell names and match what you're writing. Nothing is kept after the dictation."
};

// "Cleaned up by ChatGPT with GPT-6 Luna.", or why nothing cleans up.
// provider is ModelText.provider's, status ModelText.status of it.
function cleanedUpBy(provider, model, status) {
    if (provider.id === "none") return "No service is set to clean up, so your words are pasted as spoken."
    if (provider.state !== "ready") return provider.label + ": " + status + "."
    return "Cleaned up by " + provider.label + (model ? " with " + model : "") + "."
}

// The toast after a new default level dropped the rule changes of the
// profiles that follow it.
function rulesReset(level, profiles) {
    return "Cleanup level is " + level + ". " + (profiles === 1 ? "1 profile's" : profiles + " profiles'")
         + " rule changes went with the old level."
}

// A profile card's line: "Medium (the default), casual, Spanish", or
// "Cleanup off" while cleanup is off everywhere.
function profileLine(profile, levelLabel, toneLabel, cleansUp) {
    if (!cleansUp) return text.cleanupOff
    const level = levelLabel + (profile.cleanup ? "" : " (the default)")
    return [level, toneLabel.toLowerCase(), profile.language].filter(s => s).join(", ")
}

// "Used in A, B and 3 more": the first `shown` names, the rest counted.
function usedIn(names, shown) {
    if (!names.length) return "Used in no app yet"
    if (shown >= names.length) return "Used in " + list(names)
    return "Used in " + names.slice(0, shown).join(", ") + " and " + (names.length - shown) + " more"
}

// "Work copy", then "Work copy 2" while that is taken.
function copyName(name, taken) {
    let copy = name + " copy"
    for (let n = 2; taken(copy); ++n) copy = name + " copy " + n
    return copy
}

// Where one of your rules is on, by profile name: "On in every profile",
// "On in Work and Email", "On in Work, Email and 2 more" or "Off".
function ruleWhere(names, every) {
    if (every) return "On in every profile"
    if (!names.length) return "Off"
    return "On in " + (names.length <= 3 ? list(names) : names.slice(0, 2).join(", ") + " and " + (names.length - 2) + " more")
}

// "7 App Types: Terminals, Browsers, …".
function typesFold(names) { return names.length + " App Types: " + names.join(", ") }

function list(names) { return names.length < 2 ? names.join("") : names.slice(0, -1).join(", ") + " and " + names[names.length - 1] }
