pragma Singleton
import QtQuick
import Speecher.Backend
import Speecher.Wording

// What the pages and setup say about Models' data: each speech service's and
// refinement provider's icon, help and status, ratings with their labels, a
// Local Model's facts in words, the hardware line, the endpoint checks and
// the runners. Lookups by id read Models' lists, so bindings follow them.
QtObject {
    id: text

    // Service Orders --------------------------------------------------------------

    // The setting that holds a job's order.
    function orderRow(role) { return role === "speech" ? "speechServices" : "refinementServices" }
    // Each job's order as Settings holds it, [{ service, model, language,
    // effort, speed }], the first service first, and its services by id.
    function entries(role) { return Settings.values[orderRow(role)] || [] }
    function order(role) { return entries(role).map(e => e.service) }
    // The services a dictation tries for refinement: none while Clean up my
    // words is off.
    readonly property var refiners: Settings.values.refinementEnabled === false ? [] : order("refinement")
    // The first speech service, and the first refinement service, or none.
    readonly property string mainSpeech: order("speech")[0] || ""
    readonly property string mainRefiner: refiners[0] || "none"
    // A service's entry in its job's order, or one naming only it.
    function entry(role, id) { return entries(role).find(e => e.service === id) || { service: id } }
    // A service in either job, by role, with its wording.
    function serviceOf(role, id) { return role === "speech" ? service(id) : provider(id) }
    // The group on Models a service belongs to, in either job, or null for
    // one no group holds (the test stub); its id names the panel that fixes
    // the service, or "" for none.
    function groupOf(id) { return !id ? null : _everyGroup.find(g => g.speech === id || g.refinement === id) || null }
    function cardOf(id) { return (groupOf(id) || { id: "" }).id }
    // A service's name for the choices about it: its group's, else its own.
    function groupLabel(role, id) { return (groupOf(id) || serviceOf(role, id)).label }
    // The row a link to that panel lands on, for a role's service; a cloud
    // service's panel itself.
    function servicesRow(role, id) {
        if ((groupOf(id) || {}).panel === "cloud") return "service:" + id
        return ({ chatgpt: "openAiAuthMode", claude: "anthropicAuthMode",
                  computer: role === "speech" ? "speechLocalModel" : "localRunner",
                  servers: role === "speech" ? "speechEndpointUrl" : "refinementEndpointUrl" })[cardOf(id)] || ""
    }

    // Cloud speech services -------------------------------------------------------

    // A named cloud speech service as Models lists it, added or not, or null
    // for any other id. Every question about one asks this, so a service
    // added to the host's table needs nothing here.
    function cloud(id) { return Models.cloudServices.find(s => s.id === id) || null }
    function isCloud(id) { return !!cloud(id) }
    // A cloud service's icon: its company's mark (Controls/brands.js), or
    // the cloud glyph for one without a mark here.
    readonly property var _cloudMarks: ({
        "openai-api": "openai", "azure-openai": "azure", "azure-speech": "azure", groq: "groq",
        deepgram: "deepgram", assemblyai: "assemblyai", elevenlabs: "elevenlabs", openrouter: "openrouter",
        mistral: "mistral", xai: "xai", gemini: "gemini", cohere: "cohere", together: "together",
        deepinfra: "deepinfra", speechmatics: "speechmatics"
    })
    function cloudIcon(id) { return _cloudMarks[id] || "cloud" }
    // Those the person has added, and those not yet added, as Add a
    // service offers them, each by name.
    readonly property var addedClouds: Models.cloudServices.filter(s => s.added).sort(_byLabel)
    readonly property var otherClouds: Models.cloudServices.filter(s => !s.added).sort(_byLabel)
    function _byLabel(a, b) { return a.label.localeCompare(b.label) }
    // A cloud service's models, or for one that runs a single unnamed
    // model (AssemblyAI) one row under the service's name.
    function cloudModels(s) { return s.models.length ? s.models : [{ id: "", label: s.label, default: true }] }
    // A cloud service's model by id, by its label where the service lists it.
    function cloudModelLabel(s, model) { return (cloudModels(s).find(m => m.id === model) || { label: model }).label }
    // A cloud service's Test connection as StatusText shows it, a failure
    // in words.
    function cloudCheck(s) {
        const shown = endpointCheck(s.check)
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
        keyAdds: "Saving a key adds this service to Models.",
        address: "Server address",
        addressHelp: "Your resource's address, from its page in the Azure portal.",
        addressPlaceholder: "https://your-resource.cognitiveservices.azure.com",
        otherAddress: "Use another server address",
        otherAddressHelp: "For a regional host. Leave empty for the service's own.",
        connection: "Connection",
        keyRefused: "Key refused",
        connectionFailed: "Connection failed",
        test: "Test connection",
        sendsAudio: "Sends a moment of silence to check the key.",
        remove: "Remove service",
        removeQuestion: name => "Remove " + name + "?",
        removeBody: "Its saved API key is deleted and it leaves the speech order.",
        removeAfterSetup: "You can remove this service once setup is closed.",
        anyLanguage: "Any language"
    })

    // Speech services ----------------------------------------------------------

    // What each service is good at, how to sign in to one that signs in,
    // and how its text arrives; %1 in help is how many languages it listens
    // for. A service this table lacks, such as the test stub, shows its
    // label alone.
    readonly property var _services: ({
        codex: { icon: "openai", help: "Very accurate, %1.",
                 signIn: "Sign in to ChatGPT in the Codex app, then check again.", textShows: "A phrase at a time",
                 models: [{ name: "GPT Live Transcribe", note: "Writes each phrase as you pause." },
                          { name: "GPT Transcribe", note: "Goes over the whole dictation when you stop, while Transcribe again for accuracy is on." }] },
        claude: { icon: "claude", help: "%1, automatic punctuation and numerals.",
                  signIn: "Sign in to Claude Code in its desktop app or with /login in the claude CLI, then check again.", textShows: "Words as you speak",
                  models: [{ name: "Deepgram Nova 3", note: "Writes your words as you speak." }] },
        endpoint: { icon: "server", help: "Your server sets speed, accuracy and languages.",
                    textShows: "Text after you stop", models: [] },
        cloud: { help: "Uses your API key.", textShows: "Text after you stop", models: [] },
        local: { icon: "cpu", help: "Runs on this computer: no account, works offline after a one-time download.", models: [] }
    })
    function _service(id) {
        if (isCloud(id)) return Object.assign({ icon: cloudIcon(id) }, _services.cloud)
        return _services[id] || { icon: "circle", help: "", textShows: "", models: [] }
    }

    // A speech service with its wording: { id, label, icon, help,
    // signIn (how to sign in, for one that signs in), textShows, models,
    // state, problem, languages }, and languageLink, the
    // part of help that says how many languages, where it does.
    function service(id) {
        const known = Models.speechServices.find(s => s.id === id) || cloud(id)
                      || { id: id, label: Models.service(id).label, state: "unknown", problem: "", languages: [] }
        const wording = _service(id)
        const saysCount = wording.help.indexOf("%1") >= 0
        return Object.assign({}, wording, known, { textShows: textShows(id),
                                                   help: wording.help.replace("%1", languageCount(known.languages)),
                                                   languageLink: saysCount ? languageLink(known.languages) : "" })
    }
    // How a service's text arrives; a Local Model's depends on its model.
    function textShows(id) {
        if (modelSource("speech", id) !== "localModel") return _service(id).textShows
        return streams(id) ? "Words as you speak" : "Text after you stop"
    }
    // Whether a service sends text while you speak, so the popup can show it.
    // ChatGPT's and Claude's do; a server's and a cloud service's don't.
    function streams(id) {
        const source = modelSource("speech", id)
        if (source === "localModel") return !!(catalogModel(Models.localModelChoice) || {}).streams
        return source === "fixed" && !isCloud(id)
    }

    // A provider's status beside it: its problem, as core says it, or Ready
    // once nothing stands in its way. One not yet checked says so, or why
    // its sign-in check couldn't reach the service. A Local Model still
    // downloading says how far it is, and one not downloaded what it would
    // fetch.
    function status(provider) {
        if (provider.state === "ready") return "Ready"
        if (provider.state === "noKey") return noKey
        if (provider.state === "noServer" && isCloud(provider.id)) return noAddress
        if (provider.state === "checkFailed" && isCloud(provider.id))
            return cloud(provider.id).check.failure === "keyRefused" ? cloudText.keyRefused : cloudText.connectionFailed
        if (provider.signInChecking) return checking
        if (provider.state === "unknown")
            return (provider.signInCheckFailure || (provider.signsIn ? signInUnknown : notChecked)).replace(/\.$/, "")
        if (provider.id === "local" && provider.state === "noModel" && !provider.refines) {
            const fraction = Models.downloads[Models.localModelChoice]
            if (fraction !== undefined) return "Downloading, " + Words.percent(fraction)
            const m = catalogModel(Models.localModelChoice)
            if (m) return size(m.sizeBytes) + " download"
        }
        return provider.problem.replace(/\.$/, "")
    }
    // What setup says of a service while its sign-in is checked.
    readonly property string checking: "Checking…"
    // Asks for the speech sign-ins, as a page that shows them does when it
    // opens, while one of ids (every service that signs in, by default)
    // is still unknown; Check again asks Models.checkSignIns() itself.
    function checkUnknownSignIns(ids) {
        const unknown = s => s.signsIn && s.state === "unknown" && !s.signInChecking && (!ids || ids.includes(s.id))
        if (Models.speechServices.some(unknown)) Models.checkSignIns()
    }
    readonly property string notChecked: "Not checked yet"
    // A cloud service with no key, or Azure with no address.
    readonly property string noKey: "No API key"
    readonly property string noAddress: "No server address"
    // A sign-in no check has vouched for yet.
    readonly property string signInUnknown: Words.signInStates.unknown
    // What an order says under each service: { text, state }. Whether it
    // can run and its place are two facts: a later service says it stands
    // in only once it is ready, and keeps its own state until then.
    function orderStatus(provider, index) {
        if (index > 0 && provider.state === "ready") return { text: "Ready, used when the ones above are unavailable", state: "ready" }
        return { text: status(provider), state: provider.state }
    }
    // Whether a service's problem is fixed in its panel on Models: a sign-in, a runner
    // or a server, rather than the Spoken Language above the list or a
    // Local Runner's model, which its order row chooses.
    function fixable(provider) {
        return !["ready", "unknown", "language", "offline", ""].includes(provider.state)
            && !(provider.refines && provider.id === "local" && provider.state === "noModel")
    }
    // Whether Fix has something to open for a service: its panel on Models,
    // where it has one, while its problem is fixable there or, with
    // signInInDoubt, while its sign-in may be the problem.
    function hasFix(provider, signInInDoubt) {
        return cardOf(provider.id) !== "" && (fixable(provider) || !!signInInDoubt)
    }
    // A sign-in no check has vouched for: Check again asks, and Fix opens
    // the sign-in in case it is the problem.
    function unchecked(provider) { return provider.state === "unknown" && !!provider.signsIn }
    // Checks a service's sign-in again: speech's through Models, a
    // refinement service's through its Accounts card.
    function checkSignIn(role, id) {
        if (role === "speech") Models.checkSignIns()
        else Accounts.recheck(id)
    }
    function checkingSignIn(role, provider) {
        if (role === "speech") return !!provider.signInChecking
        return (Accounts.services.find(s => s.id === provider.id) || {}).state === "checking"
    }

    // Ratings --------------------------------------------------------------------

    readonly property var _measures: ({ accuracy: "Accuracy", quality: "Quality", speed: "Speed" })
    // A rating's bars as RatingBars draws them, or null for none.
    function bars(rating) { return rating ? rating.bars.map(b => ({ label: _measures[b.measure], value: b.value })) : null }
    // A service's ratings in a line, for the choices that add it to an
    // order, so services can be compared there: "Accuracy 9, Speed 7 out of
    // 10." with what it was rated as; empty for one without ratings.
    function ratingLine(role, id) {
        const rating = (role === "speech" ? Models.speechRatings : Models.refinementRatings)[id]
        const known = rating ? rating.bars.filter(b => b.value !== null && b.value !== undefined) : []
        if (!known.length) return ""
        return known.map(b => _measures[b.measure] + " " + b.value).join(", ") + " out of 10." + ratedAsText(rating)
    }
    // " Rated as Parakeet 0.6B on this computer.", after a role, or nothing.
    function ratedAsText(rating) { return rating && rating.ratedModel ? " Rated as " + rating.ratedModel + " on this computer." : "" }
    // Local Models ---------------------------------------------------------------

    // Whether this build runs Local Models at all: the registry has the
    // service only where transcribe.cpp was built in.
    readonly property bool localSpeech: Models.speechServices.some(s => s.id === "local")
    function catalogModel(id) { return Models.catalog.find(m => m.id === id) || null }
    // Downloaded models as a choice, with what each is best for.
    readonly property var downloadedModels: Models.downloaded.map(id => catalogModel(id) || { id: id, name: id, bestFor: "" })
                                                             .map(m => ({ id: m.id, label: m.name, help: m.bestFor }))

    readonly property var _ratings: ({ recommended: "Recommended", good: "Good", situational: "Situational",
                                       notRecommended: "Not recommended" })
    function ratingLabel(m) { return _ratings[m.rating] }
    readonly property var _fits: ({ fits: "Fits", tight: "Tight fit", tooLarge: "Too large" })
    // "731 MB", "2.4 GB": decimal units, as download sizes are quoted.
    function size(bytes) { return bytes >= 1e9 ? (bytes / 1e9).toFixed(1) + " GB" : Math.round(bytes / 1e6) + " MB" }
    // "0.3 s", never below 0.1 s.
    function seconds(s) { return Math.max(0.1, s).toFixed(1) + " s" }
    // How long 10 s of speech takes here.
    function speedLine(m) {
        if (m.measuredSeconds !== null) return seconds(m.measuredSeconds) + " per 10 s (measured)"
        if (m.estimatedSeconds !== null) return "About " + seconds(m.estimatedSeconds) + " per 10 s (estimated)"
        return Models.hardwareKnown ? "Not measured on a computer like this one yet" : "Checking this computer…"
    }
    function wordErrors(m) { return m.werClear + "% clear, " + m.werEveryday + "% everyday" }
    // "English", or how many languages: what a service or model listens
    // for, by their codes.
    function languageCount(codes) { return codes.length === 1 && codes[0] === "en" ? "English" : codes.length + " languages" }
    // The count as a link to the list, or nothing where there is one.
    function languageLink(codes) { return codes.length > 1 ? languageCount(codes) : "" }
    // The languages by code, as the Spoken language row names them and in
    // its order, for a LanguagePopover.
    function languageOptions(codes) { return Schema.row("spokenLanguage").options.filter(o => codes.indexOf(o.id) >= 0) }
    // The Spoken Languages a speech service can be set to: those it listens
    // for, and Automatic where it detects the language.
    // A cloud service that takes any language lists none.
    function spokenLanguageOptions(s) {
        if (!s.languages.length && isCloud(s.id)) return Schema.row("spokenLanguage").options.filter(o => o.id !== "auto" || s.detects)
        return languageOptions(s.detects ? s.languages.concat(["auto"]) : s.languages)
    }
    // The line under a model's name: languages and how its text arrives.
    function metaLine(m) {
        return languageCount(m.languages) + ", text " + (m.streams ? "as you speak" : "after you stop")
             + (m.fit === "tight" ? ", " + _fits.tight.toLowerCase() : "")
    }
    // Why a model can't run here, or the last download's or test's failure.
    function problem(m) { return m.problem || (m.fit === "tooLarge" ? tooLarge + "." : "") }
    // "AMD Ryzen 9 7950X, 32 threads, NVIDIA GeForce RTX 4070 (CUDA), 64 GB of
    // memory, 12 GB on the graphics card"
    readonly property string computer: {
        const c = Models.computer
        if (!Models.hardwareKnown || !c.chip) return ""
        const gb = bytes => Math.round(bytes / 1e9) + " GB"
        return [c.chip + ", " + c.threads + " threads",
                c.gpu ? c.gpu + " (" + c.gpuBackend + ")" : "no graphics acceleration",
                gb(c.memoryBytes) + " of memory" + (c.gpuMemoryBytes ? ", " + gb(c.gpuMemoryBytes) + " on the graphics card" : "")].join(", ")
    }
    readonly property string modelFolder: Models.modelFolder + ", " + size(Models.modelFolderBytes) + " used"
    readonly property var accelerationOptions: Models.accelerationOptions.map(o => ({
        id: o.id, label: o.available ? o.label : o.label + " (not available)",
        help: o.available ? "" : "No graphics card here reaches this backend." }))
    readonly property var graphicsCards: Models.graphicsCards.map(c => ({ id: c.id, label: c.label || "Missing graphics card" }))

    // The model browser's fixed wording.
    readonly property string useModel: "Use this model"
    readonly property string testSpeed: "Test speed"
    readonly property string inUse: "In use"
    readonly property string suggested: "Suggested for this computer"
    readonly property string tooLarge: "Too large for this computer"
    // What the ratings, speeds and fits beside This computer's models are for.
    readonly property string ratedForLine: computer ? "Ratings, speeds and fits are for this computer: " + computer + "."
                                                    : "Ratings, speeds and fits will match this computer once it has been checked."
    readonly property string compareNote: "Accuracy is measured on clear read speech and on everyday speech. Speed is an estimate until a model is downloaded and tested here."
    readonly property string deleteModel: "Delete model"
    readonly property string deleteBody: "The model file is removed from this computer. You can download it again later."
    function deleteQuestion(name) { return "Delete " + name + "?" }
    function download(bytes) { return "Download " + size(bytes) }
    function progress(m, fraction) { return size(m.sizeBytes * fraction) + " of " + size(m.sizeBytes) }
    // The facts under a card's summary, by key.
    readonly property var factLabels: ({ bestFor: "Best for", wordErrors: "Word errors", speed: "10 s of speech",
                                         languages: "Languages", licence: "Licence", file: "File" })
    // The library's filter: every model, or only those on this computer.
    readonly property var libraryFilters: [{ id: "all", label: "All" }, { id: "downloaded", label: "Downloaded" }]

    // Your servers -----------------------------------------------------------

    // A connection check as StatusText shows it: { text, tone, busy, dot }.
    // A server that answered without a model list is usable, not
    // connected, so its words read as plain information.
    function endpointCheck(check) {
        if (check.checking) return { text: "Checking…", tone: "neutral", busy: true, dot: true }
        if (!check.checked) return { text: "Not tested yet.", tone: "neutral", busy: false, dot: false }
        if (check.noModelList) return { text: check.status, tone: "neutral", busy: false, dot: false }
        return { text: check.status, tone: check.ok ? "positive" : "negative", busy: false, dot: true }
    }

    // Refinement -----------------------------------------------------------------

    // What refinement does to a sentence, for setup's proof: spoken words with refinement's edits, marked as core's
    // CorrectionDiff marks a selection edit. An illustration, not a run.
    readonly property var refinementSample: [
        { kind: "removed", text: "um so" }, { kind: "same", text: " I think we should " },
        { kind: "removed", text: "uh" }, { kind: "same", text: " move the " }, { kind: "removed", text: "the" },
        { kind: "same", text: " standup to " }, { kind: "removed", text: "like ten thirty" }, { kind: "same", text: " " },
        { kind: "added", text: "10:30," }, { kind: "same", text: " because half the team is in Lisbon this week" },
        { kind: "added", text: "." }
    ]

    readonly property var _refiners: ({
        openai: { icon: "openai", help: "Uses your ChatGPT or Codex sign-in.",
                  signIn: "Sign in with the Codex app, or add an OpenAI API key on Models." },
        anthropic: { icon: "claude", help: "Uses your Claude Code sign-in.",
                     signIn: "Sign in to Claude Code in its desktop app or with /login in the claude CLI." },
        local: { icon: "cpu", help: "A model server running on this computer." },
        endpoint: { icon: "server", help: "Your own OpenAI- or Anthropic-compatible server." },
        none: { icon: "circle-off", help: "Keeps your words as spoken." }
    })
    // Every refinement service a dictation may use: the order's, in the
    // order it tries them, then those Writing Profiles pick for themselves.
    // None while Clean up my words is off. Each once. A function, so
    // ModelText reads Library only where something asks.
    function refinersInUse() {
        if (!refiners.length) return []
        return refiners.concat(Library.profiles.map(p => p.refinement))
                       .filter((id, i, all) => id.length > 0 && all.indexOf(id) === i)
    }
    // A refinement service with its wording, or None.
    function provider(id) {
        if (id === "none") return { id: "none", label: "None", icon: _refiners.none.icon, help: _refiners.none.help, state: "", problem: "", refines: true }
        const known = Models.refinementProviders.find(p => p.id === id) || { id: id, label: id, state: "unknown", problem: "" }
        return Object.assign({ icon: "circle", help: "" }, _refiners[id], known, { refines: true })
    }
    // The models ChatGPT and Claude suggest, [{ id, label }]; none for
    // another service, whose model is typed or the runner's or server's.
    function suggestedModels(id) { return id === "openai" ? Models.openAiModels : id === "anthropic" ? Models.anthropicModels : [] }
    // Where a job's service keeps the model it runs: "entry", its entry in
    // the order (every refinement service, a server, a cloud service);
    // "localModel", the Local Model setting (This computer's speech);
    // "fixed", none, as it runs its own (ChatGPT, Claude, a cloud service
    // with one unnamed model, a service no group holds). Every question of
    // what a service's model is asks this.
    function modelSource(role, id) {
        if (role === "refinement") return "entry"
        const g = groupOf(id)
        if (g && g.panel === "cloud") return cloud(id).models.length ? "entry" : "fixed"
        return g ? g.speechModel : "fixed"
    }
    // Whether a job's service runs a model one can choose: all but those
    // that name their own.
    function choosesModel(role, id) { return modelSource(role, id) !== "fixed" }
    // The models a service offers to choose, [{ id, label }]: the Local
    // Models downloaded, a server's or the runner's once checked, ChatGPT's
    // and Claude's. ServiceModelField shows them.
    function modelChoices(role, id) {
        const named = models => models.map(m => ({ id: m, label: m }))
        if (modelSource(role, id) === "localModel") return downloadedModels
        if (isCloud(id)) return cloud(id).models.map(m => ({ id: m.id, label: m.label }))
        if (id === "endpoint") return named((role === "speech" ? Models.speechEndpoint : Models.refinementEndpoint).models || [])
        if (id === "local") return named(chosenRunner ? chosenRunner.models : [])
        return role === "refinement" ? suggestedModels(id) : []
    }
    // The model a refinement service refines with, by its name in the
    // suggestions where it has one.
    function refinementModel(id) {
        const model = entry("refinement", id).model || ""
        return (suggestedModels(id).find(m => m.id === model) || { label: model }).label
    }

    // What the Local Runner row says: looking, what was found, or none.
    readonly property string runnersText: {
        const running = Models.runners.filter(r => r.running)
        return Models.detectingRunners ? "Looking for Ollama, LM Studio and llama-server…"
             : running.length ? "Speecher found " + Words.list(running.map(r => r.label)) + "."
             : Models.runnersChecked ? "None found. Install and start Ollama, LM Studio or llama-server."
             : "Not checked yet."
    }
    // The Local Runner chosen, as Models lists it, or null.
    readonly property var chosenRunner: Models.runners.find(r => r.id === Settings.values.localRunner) || null
    // A chosen runner that has stopped, as the runner menu lists it.
    function stoppedRunner(label) { return label + " (not running)" }
    // How far the Ollama pull has come, 0 to 1.
    readonly property real pullFraction: Models.pull.totalBytes ? Models.pull.completedBytes / Models.pull.totalBytes : 0
    // The Ollama pull of the cleanup model suggested here.
    readonly property string pullText: {
        const s = Models.cleanupSuggestion
        const pull = Models.pull
        if (pull.running) return "Downloading " + (s.name || pull.tag) + " through Ollama: " + size(pull.completedBytes) + " of " + size(pull.totalBytes)
        if (!s.name) return "Cleanup would be slow on this computer. A cloud service or skipping cleanup will feel faster."
        return "Suggested for this computer: " + s.name + ", " + size(s.sizeBytes) + "." + (pull.error ? " " + pull.error : "")
    }

    // The Models page ------------------------------------------------------------

    // The services Models groups its catalog under, in its order, each with
    // its provider id in each job ("" for a job it doesn't do), the Accounts
    // id of the sign-in behind it, its panel (account, computer, servers,
    // cloud or cliproxy), where its speech model is kept (modelSource) and
    // what it says while it lists no models (modelsPage's words).
    readonly property var groups: _firstGroups.concat(addedClouds.map(_cloudGroup), _lastGroups)
    readonly property var _firstGroups: [
        { id: "chatgpt", label: "ChatGPT", icon: "openai", speech: "codex", refinement: "openai", account: "openai",
          panel: "account", speechModel: "fixed", empty: "noModels" },
        { id: "claude", label: "Claude", icon: "claude", speech: "claude", refinement: "anthropic", account: "anthropic",
          panel: "account", speechModel: "fixed", empty: "noModels" },
        { id: "computer", label: "This computer", icon: "cpu", speech: "local", refinement: "local", account: "",
          panel: "computer", speechModel: "localModel", empty: "noModels" }
    ]
    readonly property var _lastGroups: [
        { id: "servers", label: "Your server", icon: "server", speech: "endpoint", refinement: "endpoint", account: "",
          panel: "servers", speechModel: "entry", empty: "serverEmpty" },
        { id: "cliproxy", label: "CLI Proxy API", icon: "waypoints", speech: "", refinement: "", account: "cliproxy",
          panel: "cliproxy", speechModel: "fixed", empty: "cliproxyLine" }
    ]
    // A cloud service's group, by its id, for speech only. One not added
    // is in no catalog but still has its panel.
    function _cloudGroup(s) {
        return { id: s.id, label: s.label, icon: cloudIcon(s.id), speech: s.id, refinement: "", account: "",
                 panel: "cloud", speechModel: "entry", empty: "noModels" }
    }
    // Every group, a cloud service's added or not, in one binding of
    // Models' list, so a service being added or removed is never in neither.
    readonly property var _everyGroup: _firstGroups.concat(Models.cloudServices.map(_cloudGroup), _lastGroups)
    // The groups a job's view lists: those that do the job, and CLI Proxy
    // API's sign-in, which serves both.
    function viewGroups(role) { return groups.filter(g => !!g[role] || !!g.account) }
    // A group by its id, or null for none.
    function group(id) { return _everyGroup.find(g => g.id === id) || null }
    // The two views, by job.
    readonly property var views: [{ id: "speech", label: "Speech to text" }, { id: "refinement", label: "Cleanup" }]
    function viewLabel(role) { return views.find(v => v.id === role).label }

    // A model of a job's service by name: a Local Model's from the catalog,
    // a listed model's as its service lists it, the cleanup model Ollama
    // would pull by its suggested name, ChatGPT's and Claude's speech model
    // their own, else as typed, and a cloud service's as distinctName gives
    // it; "" where it has none.
    function modelName(role, id, model) {
        const source = modelSource(role, id)
        if (source === "localModel") return (catalogModel(model) || { name: model }).name
        if (source === "fixed") return ((serviceOf(role, id).models || [])[0] || { name: "" }).name
        const pull = Models.cleanupSuggestion
        const listed = modelChoices(role, id).find(m => m.id === model)
                       || (model && model === pull.tag && pull.name ? { label: pull.name } : { label: model })
        return distinctName(id, listed.label)
    }
    // The model an entry of a job's order runs, by name, or the service's
    // name where there is no other.
    function entryName(role, id) { return modelName(role, id, entryModel(role, id)) || serviceOf(role, id).label }
    // A model's name, with its cloud service's after it where another
    // service offers a model by that name: "Whisper Large v3 on Groq".
    function distinctName(id, name) {
        if (!isCloud(id)) return name
        const shared = Models.cloudServices.some(s => s.id !== id && cloudModels(s).some(m => m.label === name))
                       || Models.catalog.some(m => m.name === name)
        return shared ? modelsPage.onService(name, cloud(id).label) : name
    }
    // The model an entry runs, by id: the Local Model speech runs, a cloud
    // service's (its default while the entry names none), else the entry's
    // own ("" for a speech service that names its model).
    function entryModel(role, id) {
        const source = modelSource(role, id)
        if (source === "localModel") return Models.localModelChoice
        if (source === "fixed") return ""
        return isCloud(id) ? cloud(id).model : entry(role, id).model || ""
    }

    // A group's models for a job, as its catalog lists them: [{ key,
    // service, model, name, note, bars, languages, sizeBytes, local }],
    // local being a Local Model's catalog entry and pull the cleanup model
    // Ollama would download. key is where a search for the model lands.
    // Ratings, languages and sizes are at the grain the Backend has them:
    // per Local Model, per service for ChatGPT's and Claude's speech, and
    // for a cleanup model only where it is the one rated.
    function catalogRows(role, groupId) {
        const g = group(groupId)
        const id = g ? g[role] : ""
        if (!id) return []
        const source = modelSource(role, id)
        const row = (model, name, more) => Object.assign({
            key: "model:" + role + "/" + id + (model ? "/" + model : ""), service: id, model: model, name: name,
            note: "", bars: null, languages: [], languagesText: "", sizeBytes: 0, local: null, pull: false }, more || {})
        // A model typed for the entry that no list has stays listed, so the
        // entry has its row; a server's even with none typed, which runs
        // the server's default.
        const withEntry = rows => {
            const model = entryModel(role, id)
            const listed = !order(role).includes(id) || rows.some(r => r.model === model) || !model && g.panel !== "servers"
            return listed ? rows : rows.concat([row(model, model || entryName(role, id))])
        }
        if (source === "localModel")
            return localSpeech ? Models.catalog.map(m => row(m.id, m.name, { note: m.bestFor, bars: bars(m), languages: m.languages,
                                                                               sizeBytes: m.sizeBytes, local: m })) : []
        if (g.panel === "cloud") {
            // The service's rating is its default model's, a bar for each
            // measure it has a value for; other models have none.
            const s = cloud(id)
            const rated = (s.bars || []).filter(b => b.value !== null && b.value !== undefined)
                                        .map(b => ({ label: _measures[b.measure], value: b.value }))
            return withEntry(cloudModels(s).map(m => row(m.id, m.label, {
                bars: m.default && rated.length ? rated : null, languages: s.languages,
                languagesText: s.languages.length ? "" : cloudText.anyLanguage })))
        }
        if (source === "fixed") {
            const s = service(id)
            return (s.models || []).slice(0, 1).map(m => row("", m.name, { note: m.note, bars: bars(Models.speechRatings[id]),
                                                                           languages: s.languages || [] }))
        }
        // A server's, as its check lists them or as typed.
        if (role === "speech") return withEntry(modelChoices(role, id).map(m => row(m.id, m.label)))
        const rated = Models.refinementRatings[id]
        const rows = modelChoices(role, id).map(m => row(m.id, m.label, {
            bars: rated && entry(role, id).model === m.id ? bars(rated) : null }))
        const s = Models.cleanupSuggestion
        const offered = id === "local" && Models.offerPull && s.tag && !rows.some(r => r.model === s.tag)
        return withEntry(offered ? rows.concat([row(s.tag, s.name || s.tag, { sizeBytes: s.sizeBytes, pull: true,
                                                                              note: suggested })]) : rows)
    }

    // The service a job runs now: the first that is ready, else the first
    // while nothing says it can't (not checked yet), else none. Speech's is
    // DictationStatus's runner, while the first can.
    function running(role) {
        const chain = order(role).map(id => serviceOf(role, id))
        return chain.find(s => s.state === "ready")
            || (chain.length && ["unknown", ""].includes(chain[0].state) && !chain[0].signInCheckFailure ? chain[0] : null)
    }
    // The first service of a job's order can't run now, and Fix opens it.
    function firstCantRun(role) {
        const first = order(role)[0]
        return !!first && (running(role) || { id: "" }).id !== first
    }
    // The Order row's help: what runs, and what comes after it.
    function orderSummary(role) {
        const ids = order(role)
        if (!ids.length) return modelsPage.nothingInOrder
        const names = ids.map(id => entryName(role, id))
        const run = running(role)
        if (!firstCantRun(role))
            return modelsPage.inUseThen(names[0], names.slice(1))
        const problem = status(serviceOf(role, ids[0]))
        return run ? modelsPage.takesOver(names[0], problem, entryName(role, run.id))
                   : modelsPage.cantRun(names[0], problem)
    }
    // A group's state in words, beside its name: the sign-in's for ChatGPT,
    // Claude and CLI Proxy API, the service's for a group in the job's
    // order; warning tone only while the order holds the service. { text,
    // tone, busy }.
    function groupState(role, groupId) {
        const g = group(groupId)
        if (!g) return { text: "", tone: "neutral", busy: false }
        const id = g[role]
        const inOrder = !!id && order(role).includes(id)
        const account = g.account ? Accounts.services.find(s => s.id === g.account) : null
        if (inOrder && !account) {
            const p = serviceOf(role, id)
            return { text: status(p), tone: States.tone(p.state), busy: false }
        }
        if (account) {
            const proxy = g.panel === "cliproxy"
            const unused = !inOrder && !(proxy && account.inUse)
            return { text: proxy && !account.inUse ? modelsPage.notInUse : Words.signInStates[account.state] || "",
                     tone: unused ? "neutral" : States.tone(account.state), busy: States.busy(account.state) }
        }
        if (g.panel === "computer") return { text: modelsPage.noAccount, tone: "neutral", busy: false }
        const p = serviceOf(role, id)
        return { text: p.state === "noServer" && g.panel === "servers" ? modelsPage.notSetUp : status(p), tone: "neutral", busy: false }
    }
    // What a job's order says of a group's service in its panel: "Speech to
    // text: Parakeet 0.6B, in use", or that none of its models is used.
    function usedFor(role, groupId) {
        const id = group(groupId)[role]
        const place = order(role).indexOf(id)
        const job = viewLabel(role)
        if (place < 0) return modelsPage.unused(job)
        const run = running(role)
        const where = run && run.id === id ? modelsPage.inUse : place === 0 ? modelsPage.cantRunShort : modelsPage.backup(place)
        return job + ": " + entryName(role, id) + ", " + where.toLowerCase()
    }
    // What a search finds on Models: each service by name, opening its
    // panel, a cloud service even before it is added, and each model of the
    // catalog, landing on its row.
    function searchEntries() {
        const services = _everyGroup.map(g => ({
            type: "service", id: "service:" + g.id, page: "models", label: g.label,
            keywords: "service account sign in " + (g.panel === "cloud" ? "cloud speech API key " + cloud(g.id).searchWords
                                                    : g.speech ? serviceOf("speech", g.speech).label : "") }))
        const models = []
        for (const v of views)
            for (const g of groups)
                for (const r of catalogRows(v.id, g.id))
                    models.push({ type: "model", id: r.key, page: "models", section: g.label, label: r.name,
                                  keywords: v.label + " model " + r.model + " " + r.note })
        return services.concat(models)
    }

    // The page's own words.
    readonly property var modelsPage: ({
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
        columns: { ratings: "Ratings", languages: "Languages", size: "Download" },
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
        inUse: "In use",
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
        onService: (name, service) => name + " on " + service,
        reordered: "The backups are in a new order.",
        restored: "The order is back as it was.",
        notDownloaded: (name, why) => name + " didn't download" + (why ? ": " + why.replace(/\.$/, "") : "") + ".",
        notReady: (service, why) => service + " can't run yet: " + why.charAt(0).toLowerCase() + why.slice(1) + "."
    })
}
