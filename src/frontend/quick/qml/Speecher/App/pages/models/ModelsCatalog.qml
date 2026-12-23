pragma Singleton
import QtQuick
import Speecher.Backend
import Speecher.Wording

// The Models page's own view model: each group's catalog rows and state,
// what a panel says each job uses, the Order row's summary, what search
// finds on the page, and the page's words.
// What other pages and setup read about Models stays in ModelText.
QtObject {
    // The groups a job's view lists: those that do the job, and CLI Proxy
    // API's sign-in, which serves both.
    function viewGroups(role) { return ModelText.groups.filter(g => !!g[role] || !!g.account) }

    // A group's models for a job, as its catalog lists them: [{ key,
    // service, model, name, note, bars, languages, sizeBytes, local,
    // download }], local being a Local Model's catalog entry, download the
    // id of the file it downloads (a Local Model's or Quick cleanup's) and
    // pull the cleanup model Ollama would download. key is where a search
    // for the model lands.
    // Ratings, languages and sizes are at the grain the Backend has them:
    // per Local Model, per service for ChatGPT's and Claude's speech, per
    // cloud service for its default model, Astra's wherever Astra is listed,
    // and for a cleanup model only where it is the one rated.
    function catalogRows(role, groupId) {
        const g = ModelText.group(groupId)
        return g ? ModelText.groupServices(g, role).reduce((rows, id) => rows.concat(_serviceRows(role, g, id)), []) : []
    }
    function _serviceRows(role, g, id) {
        const source = ModelText.modelSource(role, id)
        // Astra rates the same wherever it is listed.
        const astraBars = ModelText.bars(Models.speechRatings["chatgpt-astra"])
        const row = (model, name, more) => Object.assign({
            key: "model:" + role + "/" + id + (model ? "/" + model : ""), service: id, model: model, name: name,
            note: "", bars: null, languages: [], languagesText: "", sizeBytes: 0, local: null, download: "", pull: false }, more || {})
        // A model typed for the entry that no list has stays listed, so the
        // entry has its row; a server's even with none typed, which runs
        // the server's default.
        const withEntry = rows => {
            const model = ModelText.entryModel(role, id)
            const listed = !ModelText.order(role).includes(id) || rows.some(r => r.model === model) || !model && g.panel !== "servers"
            return listed ? rows : rows.concat([row(model, model || ModelText.entryName(role, id),
                                                    ModelText.astraSpeech(id, model) ? { bars: astraBars } : {})])
        }
        if (source === "localModel")
            return ModelText.localSpeech ? Models.catalog.map(m => row(m.id, m.name, { note: m.bestFor, bars: ModelText.bars(m),
                                                                                         languages: m.languages,
                                                                                         sizeBytes: m.sizeBytes, local: m, download: m.id })) : []
        if (g.panel === "cloud") {
            // The service's rating is its default model's, a bar for each
            // measure it has a value for; Astra has its own, and other
            // models have none.
            const s = ModelText.cloud(id)
            const rated = (s.bars || []).filter(b => b.value !== null && b.value !== undefined)
            return withEntry(ModelText.cloudModels(s).map(m => {
                const astra = ModelText.astraSpeech(id, m.id)
                return row(m.id, m.label, {
                    note: astra ? ModelText.astraSpeechHelp(id) : "",
                    bars: astra ? astraBars : m.default && rated.length ? ModelText.bars({ bars: rated }) : null,
                    languages: s.languages,
                    languagesText: s.languages.length ? "" : cloudText.anyLanguage })
            }))
        }
        // Quick cleanup's one model, which listens for English only. Orders
        // name the service, not its model.
        if (g.panel === "quickcleanup")
            return [row("", quickCleanupText.model, { note: quickCleanupText.note, bars: ModelText.bars(Models.refinementRatings[id]),
                                                      languages: ["en"], sizeBytes: Models.quickCleanup.sizeBytes,
                                                      download: Models.quickCleanup.id })]
        if (source === "fixed") {
            const s = ModelText.service(id)
            return (s.models || []).slice(0, 1).map(m => row("", m.name, { note: m.note, bars: ModelText.bars(Models.speechRatings[id]),
                                                                           languages: s.languages || [] }))
        }
        // A server's, as its check lists them or as typed.
        if (role === "speech") return withEntry(ModelText.modelChoices(role, id).map(m => row(m.id, m.label)))
        const rated = Models.refinementRatings[id]
        const rows = ModelText.modelChoices(role, id).map(m => row(m.id, m.label, {
            note: id === "openai" && Models.isAstraModel(m.id) ? ModelText.astraPairing : "",
            bars: rated && ModelText.entry(role, id).model === m.id ? ModelText.bars(rated) : null }))
        const s = Models.cleanupSuggestion
        const offered = id === "local" && Models.offerPull && s.tag && !rows.some(r => r.model === s.tag)
        return withEntry(offered ? rows.concat([row(s.tag, s.name || s.tag, { sizeBytes: s.sizeBytes, pull: true })]) : rows)
    }

    // The line under what runs: what comes after it, or why it can't run and
    // what takes over.
    function orderNote(role) {
        const ids = ModelText.order(role)
        if (!ids.length) return words.nothingInOrder
        const rest = ids.slice(1).map(id => ModelText.entryName(role, id))
        if (!ModelText.firstCantRun(role)) return rest.length ? words.then(rest) : words.noBackups
        const run = ModelText.running(role)
        const problem = ModelText.status(ModelText.serviceOf(role, ids[0]))
        return run ? words.standsIn(problem, ModelText.entryName(role, run.id)) : problem + "."
    }
    // The Order row's help: what runs, and what comes after it.
    function orderSummary(role) {
        const ids = ModelText.order(role)
        if (!ids.length) return words.nothingInOrder
        const names = ids.map(id => ModelText.entryName(role, id))
        const run = ModelText.running(role)
        if (!ModelText.firstCantRun(role))
            return words.inUseThen(names[0], names.slice(1))
        const problem = ModelText.status(ModelText.serviceOf(role, ids[0]))
        return run ? words.takesOver(names[0], problem, ModelText.entryName(role, run.id))
                   : words.cantRun(names[0], problem)
    }
    // A group's state in words, beside its name: the sign-in's for ChatGPT,
    // Claude and CLI Proxy API, the service's for a group in the job's
    // order; warning tone only while the order holds the service. A
    // server whose check failed says so in a few words, as a cloud service
    // does; its panel's Connection row says why. { text, tone, busy }.
    function groupState(role, groupId) {
        const g = ModelText.group(groupId)
        if (!g) return { text: "", tone: "neutral", busy: false }
        const id = g[role]
        const inOrder = ModelText.groupServices(g, role).some(s => ModelText.order(role).includes(s))
        if (ModelText.usesChatGpt(id)) {
            const chat = Accounts.chatGpt
            const state = chat.busy ? "checking" : chat.signedIn ? "signedIn" : "missing"
            return { text: Words.signInStates[state], tone: inOrder ? States.tone(state) : "neutral", busy: chat.busy }
        }
        // A cleanup key or proxy can be ready without a plan sign-in.
        if (g.id === "chatgpt" || role === "speech" && g.panel === "account") {
            const service = ModelText.serviceOf(role, id)
            return { text: ModelText.status(service), tone: inOrder ? States.tone(service.state) : "neutral",
                     busy: ModelText.checkingSignIn(role, service) }
        }
        const account = g.account ? Accounts.services.find(s => s.id === g.account) : null
        if (inOrder && !account) {
            const p = ModelText.serviceOf(role, id)
            return { text: _stateWords(g, p), tone: States.tone(p.state), busy: false }
        }
        if (account) {
            const proxy = g.panel === "cliproxy"
            const unused = !inOrder && !(proxy && account.inUse)
            return { text: proxy && !account.inUse ? words.notInUse : Words.signInStates[account.state] || "",
                     tone: unused ? "neutral" : States.tone(account.state), busy: States.busy(account.state) }
        }
        if (g.panel === "computer" || g.panel === "quickcleanup") return { text: words.noAccount, tone: "neutral", busy: false }
        const p = ModelText.serviceOf(role, id)
        return { text: p.state === "noServer" && g.panel === "servers" ? words.notSetUp : _stateWords(g, p),
                 tone: "neutral", busy: false }
    }
    function _stateWords(g, p) {
        return g.panel === "servers" && p.state === "checkFailed" ? ModelText.connectionFailed : ModelText.status(p)
    }
    // The badges beside a model's name, in the order ModelRow draws them
    // and ServiceGroup measures them.
    function rowTags(role, entry) {
        const tags = []
        const local = entry.local
        if (local && local.rating) {
            const tone = local.rating === "recommended" ? "accent" : local.rating === "notRecommended" ? "negative" : "neutral"
            tags.push({ text: ModelText.ratingLabel(local), tone: tone })
        } else if (role === "refinement" && ModelText.suggestedModels(entry.service)[0]?.id === entry.model) {
            tags.push({ text: ModelText.recommended, tone: "accent" })
        }
        if (local && Models.suggestedModel === entry.model || entry.pull)
            tags.push({ text: ModelText.suggested, tone: "accent" })
        if (local && local.fit === "tight")
            tags.push({ text: ModelText.tightFit, tone: "warning" })
        const place = ModelText.order(role).indexOf(entry.service)
        if (place > 0 && ModelText.entryModel(role, entry.service) === entry.model)
            tags.push({ text: words.backup(place), tone: "neutral" })
        return tags
    }
    // What a job's order says of a group's services in its panel: "Speech to
    // text: Parakeet 0.6B, in use", a line for each in the order, or that
    // none of its models is used (Quick cleanup, one model, that it is not
    // in the order).
    function usedFor(role, groupId) {
        const group = ModelText.group(groupId)
        const job = ModelText.viewLabel(role)
        const used = ModelText.groupServices(group, role).filter(id => ModelText.order(role).includes(id))
        if (!used.length) return group.panel === "quickcleanup" ? quickCleanupText.notInOrder : words.unused(job)
        return used.map(id => _usedLine(role, id)).join("\n")
    }
    function _usedLine(role, id) {
        const place = ModelText.order(role).indexOf(id)
        const job = ModelText.viewLabel(role)
        const run = ModelText.running(role)
        const where = ModelText.signInNeeded(role, id) ? words.signInNeeded
                    : run && run.id === id ? ModelText.inUse : place === 0 ? words.cantRunShort : words.backup(place)
        return job + ": " + ModelText.entryName(role, id) + ", " + where.toLowerCase()
    }
    // What a search finds on Models: each service by name, opening its
    // panel, a cloud service even before it is added, and each model of the
    // catalog, landing on its row; each shows its service's mark.
    function searchEntries() {
        const services = ModelText.everyGroup.map(g => ({
            type: "service", id: "service:" + g.id, page: "models", label: g.label, icon: g.icon,
            keywords: "service account sign in " + (g.panel === "cloud" ? "cloud speech API key " + ModelText.cloud(g.id).searchWords
                                                    : g.id === "chatgpt" ? "login browser OpenAI plan speech cleanup Codex streaming dictation GPT Live Transcribe " + ModelText.astraName
                                                    : g.speech ? ModelText.serviceOf("speech", g.speech).label
                                                    : g.panel === "quickcleanup" ? quickCleanupText.searchWords : "") }))
        const models = []
        for (const v of ModelText.views)
            for (const g of ModelText.groups)
                for (const r of catalogRows(v.id, g.id))
                    models.push({ type: "model", id: r.key, page: "models", section: g.label, label: r.name, icon: g.icon,
                                  keywords: v.label + " model " + r.model + " " + r.note })
        const speakers = Models.speakerModels.map(m => ({
            type: "model", id: speakerRow(m.id), page: "models", section: speakerText.title, label: m.name, icon: "users",
            keywords: speakerText.searchWords + " " + speakerText.notes[m.id] }))
        const lips = Models.lipModels.map(m => ({
            type: "model", id: lipRow(m.id), page: "models", section: lipText.title, label: m.name, icon: "video",
            keywords: lipText.searchWords + " " + lipText.notes[m.id] }))
        return services.concat(models, speakers, lips)
    }

    // The models that know who is speaking in a meeting.
    function speakerRow(id) { return "model:speech/speakers/" + id }
    readonly property var speakerText: ({
        title: "Who's speaking",
        caption: "Meetings use these by themselves, always on this computer.",
        notes: {
            "nemotron-diarization": "Tells the people in a meeting apart.",
            "nemotron-diarization-neural-engine": "Tells them apart on the Neural Engine, which leaves the graphics card free.",
            "campplus-voices": "Tells more than eight people apart, and recognizes people you name in later meetings."
        },
        searchWords: "speakers people voices diarization fingerprint meetings model"
    })

    // The model that reads lips.
    function lipRow(id) { return "model:speech/lips/" + id }
    readonly property var lipText: ({
        title: Schema.row("silentShortcut").label,
        caption: "Reads your lips on this computer. The video isn't saved or sent anywhere.",
        notes: { "flare-large": "English only. Start it with its own shortcut in Settings › Shortcuts." },
        searchWords: "silent lip reading camera mouth model"
    })

    // Cloud speech services -------------------------------------------------------

    // A cloud service's model by id, by its label where the service lists it.
    function cloudModelLabel(s, model) { return (ModelText.cloudModels(s).find(m => m.id === model) || { label: model }).label }
    // Words for a cloud service, on its panel, its group and Add a service.
    readonly property var cloudText: ({
        moreTitle: "More speech services",
        moreLine: "Use GPT-6.3 Astra or other models with a separately billed API key.",
        add: "Add a service",
        ownServer: "Your own server",
        apiKey: "API key",
        getKey: "Get a key",
        saving: "Saving…",
        keyAdds: "Saving a key adds this service to Models.",
        address: "Server address",
        addressHelp: "Your resource's address, from its page on the service's website.",
        otherAddress: "Use another server address",
        otherAddressHelp: "For a regional host. Leave empty for the service's own.",
        connection: "Connection",
        test: "Test connection",
        sendsAudio: "Sends a moment of silence to check the key.",
        remove: "Remove service",
        removeQuestion: name => "Remove " + name + "?",
        removeBody: "Its saved API key is deleted and it leaves the speech order.",
        removeAfterSetup: "You can remove this service once setup is closed.",
        anyLanguage: "Any language"
    })

    // Quick cleanup's panel: what it cleans up and leaves alone, where it
    // runs, its download and its credit; searchWords is what else search
    // finds it by.
    readonly property var quickCleanupText: ({
        model: "Cleanup Tagger 3.1",
        note: "Removes filler words and fixes punctuation. Can't rewrite or follow your own rules.",
        whatItDoes: "What it does",
        cleansUp: "Cleans up",
        cleansUpHelp: "Removes filler words, stutters, false starts and corrections such as “Thursday, no wait, Friday”. Fixes punctuation and capitals, and writes numbers, times and email addresses as digits.",
        leavesAlone: "Leaves alone",
        leavesAloneHelp: "It can't rewrite, change your tone, translate, add paragraphs or lists, or follow your own rules. At High it cleans up as at Medium.",
        language: "Language",
        whereItRuns: "Where it runs",
        whereItRunsHelp: "On this computer, in about 10 ms. No account, and nothing leaves this computer.",
        downloadTitle: "Download",
        deleteBlocked: {
            firstInOrder: "Quick cleanup is first in the cleanup order.",
            firstInProfile: "Quick cleanup is first in a writing profile."
        },
        notInOrder: "Not in the cleanup order.",
        credit: "Cleanup Tagger 3.1 by Hex, MIT licence.",
        searchWords: "cleanup filler words punctuation offline on this computer English Hex Cleanup Tagger"
    })

    // The page's words, and ModelChoice's toasts. A group's empty names
    // the one it says while it lists no models.
    readonly property var words: ({
        editOrder: "Edit order",
        done: "Done",
        nothingInOrder: "Nothing in the order yet. Pick a model below.",
        noBackups: "No backups",
        then: rest => "Then " + Words.list(rest),
        standsIn: (problem, other) => problem.replace(/\.$/, "") + ". " + other + " takes over.",
        inUseThen: (first, rest) => first + " in use. " + (rest.length ? "Then " + Words.list(rest) + "." : "No backups."),
        takesOver: (first, problem, other) => first + ": " + problem.charAt(0).toLowerCase() + problem.slice(1) + ". " + other + " takes over.",
        cantRun: (first, problem) => first + " can't run: " + problem.charAt(0).toLowerCase() + problem.slice(1) + ".",
        // While a choice waits for its model to be ready.
        next: (name, how) => "Next: " + name + ", " + how,
        nextBackup: (name, how) => "Adding " + name + " as a backup, " + how,
        nextModel: (name, how) => "Getting " + name + ", " + how,
        checkingSignIn: "checking sign-in…",
        cancelNext: "Don't switch",
        cleanupOff: "Clean up my words is off, so cleanup uses none of these.",
        turnOn: "Turn it on",
        catalogTitle: { speech: "All speech models", refinement: "All cleanup models" },
        catalogCaption: "Press a service's name for its account and options.",
        noAccount: "No account needed",
        notSetUp: "Not set up",
        notInUse: "Not in use",
        unused: job => "None of its models is used for " + job.toLowerCase() + ".",
        noModels: "No models listed for this job yet.",
        serverEmpty: "Add your server's address and test it, and Speecher lists its models here.",
        cliproxyLine: "Optional server for text cleanup and local accounts for ChatGPT and Claude Voice.",
        setUp: "Set up",
        // A row's action and its state.
        use: "Use",
        downloadAndUse: "Download and use",
        checkAndUse: "Check sign-in and use",
        signInAndUse: "Sign in and use",
        signIn: "Sign in",
        checkSignIn: "Check sign-in",
        signInNeeded: "Sign-in required",
        firstInOrder: "First in order",
        cantRunShort: "Can't run",
        backup: n => "Backup " + n,
        // A row's menu.
        addBackup: "Add as backup",
        removeBackup: "Remove from backups",
        useAsModel: service => "Use as " + service + "'s model",
        download: "Download",
        deleteDownload: "Delete download",
        details: "Details",
        hideDetails: "Hide details",
        downloadSize: bytes => ModelText.size(bytes) + " download.",
        downloaded: bytes => ModelText.size(bytes) + ", on this computer.",
        downloading: fraction => "Downloading, " + Words.percent(fraction),
        // What a change to an order says, in its toast.
        nowInUse: name => name + " is in use.",
        paired: name => name + " is in use for speech and cleanup.",
        leftOrder: (first, old) => first + " " + old + " left the order.",
        keepAsBackup: "Keep as backup",
        isFirstBackup: name => name + " is the first backup.",
        isBackup: name => name + " is a backup.",
        leftBackups: name => name + " left the backups.",
        isModelOf: (name, service) => name + " is " + service + "'s model.",
        reordered: "The backups are in a new order.",
        restored: "The order is back as it was.",
        notDownloaded: (name, why) => name + " didn't download" + (why ? ": " + why.replace(/\.$/, "") : "") + ".",
        notDeleted: name => "Couldn't delete the download for " + name + ".",
        notReady: (service, why) => service + " can't run yet: " + why.charAt(0).toLowerCase() + why.slice(1) + "."
    })
}
