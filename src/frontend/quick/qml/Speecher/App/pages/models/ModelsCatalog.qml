pragma Singleton
import QtQuick
import Speecher.Backend
import Speecher.Wording

// The Models page's own view model: each group's catalog rows and state,
// what a panel says each job uses, the Order row's summary, what search
// finds on the page, a cloud service's panel lookups, and the page's words.
// What other pages and setup read about Models stays in ModelText.
QtObject {
    // The groups a job's view lists: those that do the job, and CLI Proxy
    // API's sign-in, which serves both.
    function viewGroups(role) { return ModelText.groups.filter(g => !!g[role] || !!g.account) }

    // A group's models for a job, as its catalog lists them: [{ key,
    // service, model, name, note, bars, languages, sizeBytes, local }],
    // local being a Local Model's catalog entry and pull the cleanup model
    // Ollama would download. key is where a search for the model lands.
    // Ratings, languages and sizes are at the grain the Backend has them:
    // per Local Model, per service for ChatGPT's and Claude's speech, and
    // for a cleanup model only where it is the one rated.
    function catalogRows(role, groupId) {
        const g = ModelText.group(groupId)
        const id = g ? g[role] : ""
        if (!id) return []
        const source = ModelText.modelSource(role, id)
        const row = (model, name, more) => Object.assign({
            key: "model:" + role + "/" + id + (model ? "/" + model : ""), service: id, model: model, name: name,
            note: "", bars: null, languages: [], languagesText: "", sizeBytes: 0, local: null, pull: false }, more || {})
        // A model typed for the entry that no list has stays listed, so the
        // entry has its row; a server's even with none typed, which runs
        // the server's default.
        const withEntry = rows => {
            const model = ModelText.entryModel(role, id)
            const listed = !ModelText.order(role).includes(id) || rows.some(r => r.model === model) || !model && g.panel !== "servers"
            return listed ? rows : rows.concat([row(model, model || ModelText.entryName(role, id))])
        }
        if (source === "localModel")
            return ModelText.localSpeech ? Models.catalog.map(m => row(m.id, m.name, { note: m.bestFor, bars: ModelText.bars(m),
                                                                                         languages: m.languages,
                                                                                         sizeBytes: m.sizeBytes, local: m })) : []
        if (g.panel === "cloud") {
            // The service's rating is its default model's, a bar for each
            // measure it has a value for; other models have none.
            const s = ModelText.cloud(id)
            const rated = (s.bars || []).filter(b => b.value !== null && b.value !== undefined)
            return withEntry(ModelText.cloudModels(s).map(m => row(m.id, m.label, {
                bars: m.default && rated.length ? ModelText.bars({ bars: rated }) : null, languages: s.languages,
                languagesText: s.languages.length ? "" : cloudText.anyLanguage })))
        }
        if (source === "fixed") {
            const s = ModelText.service(id)
            return (s.models || []).slice(0, 1).map(m => row("", m.name, { note: m.note, bars: ModelText.bars(Models.speechRatings[id]),
                                                                           languages: s.languages || [] }))
        }
        // A server's, as its check lists them or as typed.
        if (role === "speech") return withEntry(ModelText.modelChoices(role, id).map(m => row(m.id, m.label)))
        const rated = Models.refinementRatings[id]
        const rows = ModelText.modelChoices(role, id).map(m => row(m.id, m.label, {
            bars: rated && ModelText.entry(role, id).model === m.id ? ModelText.bars(rated) : null }))
        const s = Models.cleanupSuggestion
        const offered = id === "local" && Models.offerPull && s.tag && !rows.some(r => r.model === s.tag)
        return withEntry(offered ? rows.concat([row(s.tag, s.name || s.tag, { sizeBytes: s.sizeBytes, pull: true,
                                                                              note: ModelText.suggested })]) : rows)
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
    // order; warning tone only while the order holds the service. { text,
    // tone, busy }.
    function groupState(role, groupId) {
        const g = ModelText.group(groupId)
        if (!g) return { text: "", tone: "neutral", busy: false }
        const id = g[role]
        const inOrder = !!id && ModelText.order(role).includes(id)
        const account = g.account ? Accounts.services.find(s => s.id === g.account) : null
        if (inOrder && !account) {
            const p = ModelText.serviceOf(role, id)
            return { text: ModelText.status(p), tone: States.tone(p.state), busy: false }
        }
        if (account) {
            const proxy = g.panel === "cliproxy"
            const unused = !inOrder && !(proxy && account.inUse)
            return { text: proxy && !account.inUse ? words.notInUse : Words.signInStates[account.state] || "",
                     tone: unused ? "neutral" : States.tone(account.state), busy: States.busy(account.state) }
        }
        if (g.panel === "computer") return { text: words.noAccount, tone: "neutral", busy: false }
        const p = ModelText.serviceOf(role, id)
        return { text: p.state === "noServer" && g.panel === "servers" ? words.notSetUp : ModelText.status(p),
                 tone: "neutral", busy: false }
    }
    // What a job's order says of a group's service in its panel: "Speech to
    // text: Parakeet 0.6B, in use", or that none of its models is used.
    function usedFor(role, groupId) {
        const id = ModelText.group(groupId)[role]
        const place = ModelText.order(role).indexOf(id)
        const job = ModelText.viewLabel(role)
        if (place < 0) return words.unused(job)
        const run = ModelText.running(role)
        const where = run && run.id === id ? ModelText.inUse : place === 0 ? words.cantRunShort : words.backup(place)
        return job + ": " + ModelText.entryName(role, id) + ", " + where.toLowerCase()
    }
    // What a search finds on Models: each service by name, opening its
    // panel, a cloud service even before it is added, and each model of the
    // catalog, landing on its row.
    function searchEntries() {
        const services = ModelText.everyGroup.map(g => ({
            type: "service", id: "service:" + g.id, page: "models", label: g.label,
            keywords: "service account sign in " + (g.panel === "cloud" ? "cloud speech API key " + ModelText.cloud(g.id).searchWords
                                                    : g.speech ? ModelText.serviceOf("speech", g.speech).label : "") }))
        const models = []
        for (const v of ModelText.views)
            for (const g of ModelText.groups)
                for (const r of catalogRows(v.id, g.id))
                    models.push({ type: "model", id: r.key, page: "models", section: g.label, label: r.name,
                                  keywords: v.label + " model " + r.model + " " + r.note })
        return services.concat(models)
    }

    // Cloud speech services -------------------------------------------------------

    // Those not yet added, as Add a service offers them, by name.
    readonly property var otherClouds: Models.cloudServices.filter(s => !s.added).sort((a, b) => a.label.localeCompare(b.label))
    // A cloud service's model by id, by its label where the service lists it.
    function cloudModelLabel(s, model) { return (ModelText.cloudModels(s).find(m => m.id === model) || { label: model }).label }
    // A cloud service's Test connection as StatusText shows it, a failure
    // in words.
    function cloudCheck(s) {
        const shown = ModelText.endpointCheck(s.check)
        return s.check.failure ? Object.assign(shown, { text: cloudCheckFailure(s) }) : shown
    }
    // What a failed check found, and what to try.
    function cloudCheckFailure(s) {
        const name = s.label
        const http = " (HTTP " + s.check.httpStatus + ")."
        if (s.check.failure === "keyRefused") return name + " refused the API key. Check the key, or make a new one."
        if (s.check.failure === "unreachable") return "Speecher couldn't reach " + name + ". Check your internet connection and the server address."
        if (s.check.httpStatus === 404) return name + " has nothing at this address" + http + " Check the server address."
        if (s.check.httpStatus === 429) return name + " is getting too many requests" + http + " Try again in a minute."
        if (s.check.httpStatus >= 500) return name + " had a problem on its side" + http + " Try again later."
        return name + " answered with an error" + http + " Try again later."
    }
    // Whether its panel or Fix sheet opens with the cursor in the key
    // field: no key is saved, and the keyring has answered.
    function wantsKey(s) { return !s.keySaved && s.state !== "unknown" }
    // Words for a cloud service, on its panel, its group and Add a service.
    readonly property var cloudText: ({
        moreTitle: "More speech services",
        moreLine: "Cloud services you use with your own API key.",
        add: "Add a service",
        ownServer: "Your own server",
        apiKey: "API key",
        getKey: "Get a key",
        saving: "Saving…",
        keyAdds: "Saving a key adds this service to Models.",
        address: "Server address",
        addressHelp: "Your resource's address, from its page in the Azure portal.",
        addressPlaceholder: "https://your-resource.cognitiveservices.azure.com",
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

    // The page's words, and ModelChoice's toasts. A group's empty names
    // the one it says while it lists no models.
    readonly property var words: ({
        orderLabel: "Order",
        editOrder: "Edit order",
        done: "Done",
        nothingInOrder: "Nothing in the order yet. Pick a model below.",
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
        cliproxyLine: "Signs in to ChatGPT and Claude through a CLI Proxy API server. Their models stay listed under them.",
        setUp: "Set up",
        // A row's action and its state.
        use: "Use",
        downloadAndUse: "Download and use",
        checkAndUse: "Check sign-in and use",
        firstInOrder: "First in order",
        cantRunShort: "Can't run",
        backup: n => "Backup " + n,
        // A row's menu.
        addBackup: "Add as backup",
        removeBackup: "Remove from backups",
        useAsModel: service => "Use as " + service + "'s model",
        download: "Download",
        cancelDownload: "Cancel download",
        deleteDownload: "Delete download",
        // What a change to an order says, in its toast.
        nowInUse: name => name + " is in use.",
        isFirst: name => name + " is first.",
        leftOrder: (first, old) => first + " " + old + " left the order.",
        keepAsBackup: "Keep as backup",
        isFirstBackup: name => name + " is the first backup.",
        isBackup: name => name + " is a backup.",
        leftBackups: name => name + " left the backups.",
        isModelOf: (name, service) => name + " is " + service + "'s model.",
        reordered: "The backups are in a new order.",
        restored: "The order is back as it was.",
        notDownloaded: (name, why) => name + " didn't download" + (why ? ": " + why.replace(/\.$/, "") : "") + ".",
        notReady: (service, why) => service + " can't run yet: " + why.charAt(0).toLowerCase() + why.slice(1) + "."
    })
}
