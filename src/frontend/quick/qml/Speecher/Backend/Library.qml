pragma Singleton
import QtQuick
import Speecher.Wording

// What the Text pages show. Writing Profiles, rules and the Vocabulary are
// LibraryLists (host/QuickLibrary); this words them and derives what the
// pages show from them. Each list has one owner: speech services, refinement
// providers and runners are Models', and the Apps and App Types that pick a
// profile are Apps'.
LibraryLists {
    id: library

    // Refinement ---------------------------------------------------------

    // A refinement provider's model by its name in the provider's list, or
    // as given.
    function modelLabel(providerId, model) {
        const models = providerId === "gemini-ai" ? Models.geminiModels
                     : providerId === "openai" ? Models.openAiModels
                     : providerId === "anthropic" ? Models.anthropicModels : []
        return (models.find(m => m.id === model) || { label: model || "" }).label
    }
    // "Heard by Claude, cleaned up by Claude Sonnet 5.5": who hears a
    // dictation and who cleans it up, from a speech service, a refinement
    // provider id and the model it runs.
    function pipelineCaption(service, refiner, refinerModel) {
        const provider = Models.refinementProviders.find(p => p.id === refiner)
        const model = refiner !== "none" ? modelLabel(refiner, refinerModel) || (provider ? provider.label : refiner) : ""
        return "Heard by " + Models.service(service).label + (model ? ", cleaned up by " + model : "")
    }

    // Writing Profiles ---------------------------------------------------

    readonly property var cleanupLevels: [
        { id: "none", label: "None", help: "Pastes your words as spoken, unless the profile translates." },
        { id: "light_cleanup", label: "Light", help: "Fixes punctuation, capitals and clear mistakes, and keeps your wording." },
        { id: "balanced", label: "Medium", help: "Also removes filler words and false starts, and adds paragraphs." },
        { id: "strong_polish", label: "High", help: "Also rewrites for clarity, flow and organization, keeping the facts." }
    ]
    // The same sentence at each built-in level, for the profile editor's preview.
    readonly property var cleanupSamples: ({
        none: "so um can you send me the the numbers from last quarter before friday thanks",
        light_cleanup: "So, um, can you send me the numbers from last quarter before Friday? Thanks.",
        balanced: "Can you send me the numbers from last quarter before Friday? Thanks.",
        strong_polish: "Could you send me last quarter's numbers by Friday? Thank you."
    })
    readonly property var tones: [
        { id: "none", label: "No tone", help: "Keeps the tone you spoke in." },
        { id: "formal", label: "Formal", help: "Professional and polished." },
        { id: "casual", label: "Casual", help: "Relaxed and friendly." },
        { id: "very_casual", label: "Very casual", help: "Loose and conversational, like a text to a friend." },
        { id: "excited", label: "Excited", help: "Upbeat and enthusiastic." },
        { id: "gen_z", label: "Gen Z", help: "Gen Z slang and phrasing." }
    ]
    // The profiles as one choice each, with their icons.
    readonly property var profileOptions: profiles.map(p => ({ id: p.id, label: p.name, icon: profileIcon(p.id) }))
    function levelLabel(id) { const l = cleanupLevels.find(o => o.id === id); return l ? l.label : "Medium" }
    function toneLabel(id) { const t = tones.find(o => o.id === id); return t ? t.label : "No tone" }
    // Languages a profile's output language suggests.
    readonly property var outputLanguages: ["Spanish", "French", "German", "Portuguese", "Italian", "Japanese", "Chinese"]
    // A profile's icon: a built-in's own, a pen for one you added.
    readonly property var _profileIcons: ({ work: "briefcase", email: "mail", personal: "message-circle", ai_coding: "bot", meeting: "users", other: "shapes" })
    function profileIcon(id) { return _profileIcons[id] || "pen-line" }
    // base, or base and 2, 3 and on while a profile goes by that name.
    function _freeName(base) {
        const taken = name => profiles.some(p => p.name.toLowerCase() === name.toLowerCase())
        let name = base
        for (let n = 2; taken(name); ++n) name = base + " " + n
        return name
    }
    // "New profile", or "New profile 2" and on while that name is taken.
    function newProfileName() { return _freeName(profilesText.newProfile) }
    // Adds a custom copy of profile p, "Work copy" (then "Work copy 2"),
    // with its level, tone, language, rule switches and first services,
    // used by no app yet. A first service no longer offered can't be
    // copied, so it is left out then. Returns the copy's id, or "" when
    // refused.
    function duplicateProfile(p) {
        const id = newId("custom_profile")
        const copy = { id: id, name: _freeName(p.name + " copy"), cleanup: p.cleanup, tone: p.tone, language: p.language,
                       speech: p.speech, speechModel: p.speechModel, refinement: p.refinement, refinementModel: p.refinementModel,
                       rules: p.rules }
        let refused = add("profiles", copy)
        if (refused === "missing")
            refused = add("profiles", Object.assign(copy, { speech: "", speechModel: "", refinement: "", refinementModel: "" }))
        return refused ? "" : id
    }
    function profileName(id) { const p = profiles.find(o => o.id === id); return p ? p.name : id }
    // App Type `id` as the apps schema words it, the person's own types
    // included: { id, label, one, icon, custom }.
    function appType(id) { return Schema.apps.type(id, Apps.types) }
    // The words a search finds a profile by: "Medium cleanup, Casual,
    // Spanish", or "No cleanup". Its card and panel word it with
    // WritingWords.profileLine.
    function profileSummary(p) {
        if (p.cleanupLevel === "none" && !p.language) return "No cleanup"
        return [levelLabel(p.cleanupLevel) + " cleanup", p.tone === "none" ? "" : toneLabel(p.tone), p.language].filter(s => s).join(", ")
    }
    // The profile Other apps writes with, which every app without one of
    // its own falls back to.
    function otherAppsProfile() { return (Apps.types.find(o => o.id === "general") || { profile: "" }).profile }
    // The Apps and App Types that write with a profile, for its "Used in":
    // App Types whose own profile it is (Other apps' profile always counts), then
    // Apps that write with it now, and meetings. Each lands on its row on
    // Writing, meetings on Meeting settings.
    function profileUsers(id) {
        const types = Apps.types.filter(o => o.profile === id).map(o => ({
            id: "apptype:" + o.id, name: appType(o.id).label, icon: "", typeIcon: appType(o.id).icon }))
        const apps = Apps.entries.filter(e => e.effective.profile === id).map(e => ({
            id: "appentry:" + e.id, name: e.name, icon: e.icon, typeIcon: "" }))
        const meetings = Recording.plan.profile === id ? [{ id: "recordingProfile", name: Schema.page("meetings").title, icon: "", typeIcon: "users" }] : []
        return types.concat(apps, meetings)
    }
    // Rules -----------------------------------------------------------------

    // Each built-in rule's label and help, by core's id. A test checks every
    // id core has is worded here.
    readonly property var ruleWords: ({
        fillers: { label: "Remove filler words and false starts", help: "Um, uh, you know, repeated words and restarts." },
        smoothing: { label: "Smooth clumsy phrasing", help: "Rewords a clumsy phrase where the meaning is clear." },
        structure: { label: "Add paragraphs and lists", help: "A new paragraph where the topic changes, a list where you list." },
        rewrite: { label: "Rewrite for clarity and flow", help: "Merges points that overlap and reorders sentences." },
        headings: { label: "Add short headings", help: "Where they help the reader of a long text." },
        digits: { label: "Write numbers, times and dates as digits", help: "4:30, $2,345, March 3." },
        markdown: { label: "Use light Markdown", help: "Bullets and backticks where they fit. Off writes plain text." },
        noEmDashes: { label: "Avoid em dashes", help: "A comma, colon or full stop in their place." },
        codingAgent: { label: "Write as a prompt for a coding agent", help: "Keeps your request, its limits and every name exact." },
        britishSpelling: { label: "Use British spelling", help: "Colour, organise, travelled." },
        lowercase: { label: "Write in lowercase", help: "Everything but code, paths and other literals." }
    })
    // The editor's rule lists, in order: the built-in groups, then yours.
    readonly property var ruleGroups: [
        { id: "cleanup", label: "Cleanup" },
        { id: "formatting", label: "Formatting" },
        { id: "more", label: "More" },
        { id: "yours", label: "Yours" }
    ]
    readonly property var rulesText: ({
        addRule: "Add rule",
        newRule: "New rule",
        editRule: "Edit rule",
        namePlaceholder: "Sign off with my name",
        instruction: "Instruction",
        instructionHelp: "What refinement is told. Leave it empty and it is told the name.",
        instructionPlaceholder: "End every email with Thanks and my first name, on a line of its own.",
        onEverywhere: "On in every profile",
        onEverywhereHelp: "Off, it is on only in the profiles that turn it on.",
        onlyIn: profile => "Off, it is on in " + profile + " and in the profiles that turn it on.",
        noRules: "No rules of your own",
        rulesEmpty: "Write down something refinement should always do, such as how you sign off, then turn it on in the profiles that need it.",
        skipped: "Cleanup None skips refinement, so rules have no effect.",
        customPrompt: "Your custom system prompt on Writing replaces the built-in rules. Tone and your rules still apply.",
        quickCleanup: "Quick cleanup follows two of these rules, filler words and digits, and skips the rest.",
        reset: "Reset"
    })
    // The cleanup line of a profile that changed built-in rules, ending in
    // the link that resets them: "2 rules changed from Medium. Another
    // level resets them. Reset".
    function levelChanged(level, changed) {
        return Words.count(changed, "rule", "rules") + " changed from " + level + ". Another level resets them. " + rulesText.reset
    }

    // The question before deleting a profile, and what deleting it changes.
    function profileDeleteQuestion(name) { return "Delete " + name + "?" }
    function profileDeleteDetail(users) {
        return users.length ? users.map(u => u.name).join(", ") + " will follow their type's profile, or " + Schema.apps.otherAppsProfile + "."
                            : "No app or app type uses it."
    }

    // The Writing Profiles page's fixed wording, its forms' and the profile
    // editor's.
    readonly property var profilesText: ({
        duplicate: "Duplicate",
        newProfile: "New profile",
        unused: "No app or app type uses it yet.",
        name: "Name",
        toneSkipped: "Cleanup None skips refinement, so tone has no effect.",
        languageHelp: "Writes in this language, whatever you speak. Pick one or type any language, regional varieties too.",
        noRefiner: "Cleanup is off on Writing, so this profile's cleanup and output language have no effect.",
        everyProfile: "As for every profile.",
        // The services disclosure's trailing text: what it changes, or what
        // it is the same as.
        change: "change",
        changes: "changes",
        sameAsOrders: "Same as every profile",
        sameAs: place => "Same as " + place,
        // A model nobody chose: the one the service picks.
        serviceDefault: "its default",
        custom: "Custom",
        speech: "Speech",
        ownSpeechHelp: "Tried first, then the speech order on Models.",
        defaultSpeechHelp: "The speech order on Models, first to last.",
        speechModel: "Speech model",
        refinement: "Refinement",
        refinementSkipped: "Cleanup None skips refinement for this profile.",
        defaultRefinementHelp: "The cleanup order on Models, first to last.",
        refinementModel: "Refinement model"
    })
    // Cleanup None with an output language still translates, which takes
    // Light cleanup from the profile's provider.
    function translatesAtLight(provider) { return "None still translates, at Light cleanup, with " + provider + "." }
    // Why a dictation with the profile skips its own speech service, by
    // Library.profiles' speechSkipped.
    function skippedSpeechHelp(reason, service, language) {
        return (reason === "unavailable" ? service + " isn't in this build of Speecher" : service + " can't listen for " + language)
             + ", so this profile uses the speech order on Models."
    }
    // A profile's own refinement service, whose thinking and speed are its
    // entry's in the cleanup order on Models.
    function ownRefinementHelp(provider) { return "Thinking and speed are " + provider + "'s, as the cleanup order on Models sets them." }

    // Vocabulary ---------------------------------------------------------

    readonly property var spellings: vocabulary.filter(e => e.kind === "spelling")
    // "3 of 100 key terms go to Claude. Refinement uses all 7 spellings."
    readonly property string keyTermsText: {
        const service = Models.service(((Settings.values.speechServices || [])[0] || { service: "" }).service).label
        const speech = speechTakesKeyTerms ? keyTermsSent + " of " + keyTermLimit + " key terms go to " + service + "."
                                           : service + " takes no key terms."
        const n = spellings.length
        const refinement = n > refinementTermLimit ? "Refinement uses the first " + Words.num(refinementTermLimit) + "."
                         : n === 1 ? "Refinement uses your one spelling."
                         : "Refinement uses all " + Words.num(n) + " spellings."
        return speech + " " + refinement
    }
    // Vocabulary's row on Models' Speech to text view, which the speech service reads too.
    readonly property string speechVocabularyText: spellings.length ? keyTermsText
        : "Names and words you say often. Key terms go to the speech service as hints, so it hears them."
    readonly property string openVocabulary: "Open Vocabulary"

    // An app an entry is limited to, by name: an App's own, else the
    // installed or recently dictated-into app with that id, else the id.
    function appName(limit) {
        if (limit.startsWith("app:")) return (Apps.entries.find(e => e.id === limit) || { name: Schema.vocabulary.t.aRemovedApp }).name
        const id = limit.toLowerCase()
        const named = Apps.entries.find(e => e.ids.some(i => i.toLowerCase() === id))
            || Apps.installed.find(a => a.ids.some(i => i.toLowerCase() === id))
            || Apps.recent.find(a => a.appId.toLowerCase() === id)
        return named ? named.name : limit
    }
    // Whether the entry is limited to App `app` (an entry of Apps.entries):
    // by its id, or by an id it is recognized by, as a correction learned in
    // it is.
    function limitedToApp(entry, app) {
        return entry.apps.some(a => a === app.id || app.ids.some(i => i.toLowerCase() === a.toLowerCase()))
    }
    // Whether the entry is limited to what a filter names: "profile/<id>" or
    // "app/<an App's id or an app id>"; "" is any.
    function limitedTo(entry, limit) {
        if (!limit) return true
        if (limit.startsWith("profile/")) return entry.profiles.includes(limit.slice(8))
        const id = limit.slice(4)
        const app = Apps.entries.find(e => e.id === id)
        return app ? limitedToApp(entry, app) : entry.apps.some(a => a.toLowerCase() === id.toLowerCase())
    }
    function limitedCount(limit) { return vocabulary.filter(e => limitedTo(e, limit)).length }
    // The filters "Limited to" offers: each profile and app some entry is
    // limited to, an app as the App that recognizes it where there is one,
    // and `also`, the one a link asked for. [{ id, label }]
    function limitChoices(also) {
        const profiles = new Set()
        const apps = new Set()
        for (const e of vocabulary) {
            e.profiles.forEach(p => profiles.add(p))
            e.apps.forEach(a => apps.add(a.startsWith("app:") ? a
                : (Apps.entries.find(app => app.ids.some(i => i.toLowerCase() === a.toLowerCase())) || { id: a }).id))
        }
        const choices = [...profiles].map(p => ({ id: "profile/" + p, label: profileName(p) + " profile", icon: profileIcon(p) }))
            .concat([...apps].map(a => ({ id: "app/" + a, label: appName(a), icon: "app-window" })))
        if (also && !choices.some(c => c.id === also))
            choices.push(also.startsWith("profile/") ? { id: also, label: profileName(also.slice(8)) + " profile", icon: profileIcon(also.slice(8)) }
                                                     : { id: also, label: appName(also.slice(4)), icon: "app-window" })
        return choices
    }
    // "Only with Work and Email", "Only in Slack", "Only with Work, in
    // Slack": the entry's limits, profiles and apps in one form, or nothing
    // for one that applies everywhere.
    function limitText(entry) {
        const profiles = entry.profiles.length ? "with " + Words.list(entry.profiles.map(profileName)) : ""
        const apps = entry.apps.length ? "in " + Words.list(entry.apps.map(appName)) : ""
        const limits = [profiles, apps].filter(s => s).join(", ")
        return limits ? "Only " + limits : ""
    }
    // A spelling's context, then where it came from: "Our dashboards.
    // Imported.", with nothing said for one you added.
    function entryDetail(entry) {
        const context = entry.context && !/[.!?]$/.test(entry.context) ? entry.context + "." : entry.context
        const source = entry.learned ? Schema.vocabulary.evidenceText(entry)
                     : entry.source === "csv" || entry.source === "import" ? "Imported." : ""
        return [context, source].filter(s => s).join(" ")
    }

    // Refused edits ---------------------------------------------------------

    // Why LibraryLists refused a form's save, for the list it edits: the
    // reason add or update returned. Empty for none.
    readonly property var _refusals: ({
        profiles: { blank: "Give the profile a name.", taken: "Another profile has that name." },
        rules: { blank: "Give the rule a name.", taken: "Another of your rules has that name." },
        vocabulary: { blank: "Type the words. A phrase to replace needs a letter or a number.",
                      taken: "That's in the list already, with the same limits.",
                      incomplete: "A learned replacement needs something to write.",
                      missing: "It, or an app it's limited to, was removed meanwhile." },
        any: { missing: "It, or something it uses, was deleted meanwhile.", builtIn: "Built-in profiles keep their names.",
               invalid: "Speecher couldn't save this." }
    })
    function refusalText(list, reason) {
        return reason ? (_refusals[list] || {})[reason] || _refusals.any[reason] || "" : ""
    }
}
