pragma Singleton
import QtQuick
import Speecher.Backend
import Speecher.Wording

// What the pages and setup say about Models' data: the Service Orders,
// each speech service's and refinement provider's icon, help and status,
// the groups that tell a service's kind, ratings with their labels, a Local
// Model's facts in words, the hardware line, the endpoint checks and the
// runners. Lookups by id read Models' lists, so bindings follow them. The
// Models page's own view model is ModelsCatalog.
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
    function groupOf(id) {
        return !id ? null : everyGroup.find(g => groupServices(g, "speech").includes(id) || g.refinement === id) || null
    }
    // A group's services in a job, its main one first: ChatGPT's speech is
    // Astra and GPT Live Transcribe.
    function groupServices(g, role) {
        return (g[role] ? [g[role]] : []).concat(role === "speech" && g.moreSpeech || [])
    }
    function cardOf(id) { return (groupOf(id) || { id: "" }).id }
    // A service's name for the choices about it: its group's, else its own.
    function groupLabel(role, id) { return (groupOf(id) || serviceOf(role, id)).label }
    // Where a link to that panel lands, for a role's service: the row in
    // it that fixes the service, or a cloud service's panel itself.
    function panelRow(role, id) {
        const group = groupOf(id)
        if (!group) return ""
        if (group.panel === "cloud" || group.id === "gemini-ai" || group.id === "chatgpt") return "service:" + group.id
        return ({ claude: "anthropicAuthMode",
                  computer: role === "speech" ? "speechLocalModel" : "localRunner",
                  servers: role === "speech" ? "speechEndpointUrl" : "refinementEndpointUrl" })[group.id] || ""
    }

    // Cloud speech services -------------------------------------------------------

    // A named cloud speech service as Models lists it, added or not, or null
    // for any other id. Every question about one asks this, so a service
    // added to the host's table needs nothing here.
    function cloud(id) { return Models.cloudServices.find(s => s.id === id) || null }
    function isCloud(id) { return !!cloud(id) }
    // A cloud service's icon: its company's mark (Controls/brands.js), as
    // the host names it, or the cloud glyph for an id that is no service.
    function cloudIcon(id) { return (cloud(id) || { mark: "cloud" }).mark }
    // Orders services by name, the same in every locale: the names are
    // companies', and localeCompare puts DeepInfra before Deepgram in the C
    // locale.
    function byLabel(a, b) {
        const x = a.label.toLowerCase(), y = b.label.toLowerCase()
        return x < y ? -1 : x > y ? 1 : 0
    }
    // Those the person has added, by name.
    readonly property var addedClouds: Models.cloudServices.filter(s => s.added).sort(byLabel)
    // Those not yet added, as Add a service and setup offer them, by name.
    readonly property var otherClouds: Models.cloudServices.filter(s => !s.added).sort(byLabel)
    // A cloud service's models, or for one that runs a single unnamed
    // model (AssemblyAI) one row under the service's name.
    function cloudModels(s) { return s.models.length ? s.models : [{ id: "", label: s.label, default: true }] }

    // Speech services ----------------------------------------------------------

    readonly property bool openAiProxy: Settings.values.openAiAuthMode === "cliproxy"
    // How to sign in to ChatGPT with the sign-in its panel chooses.
    readonly property string chatGptSignIn: ({
        codex: "Sign in with `codex login`, then check again.",
        cliproxy: "Check your local CLI Proxy API account."
    })[Settings.values.chatGptSignIn] || "Continue with ChatGPT in Speecher."

    // What each service is good at, how to sign in to one that signs in,
    // and how its text arrives; %1 in help is how many languages it listens
    // for. A service this table lacks, such as the test stub, shows its
    // label alone.
    readonly property var _services: ({
        "gemini-ai": { icon: "gemini", help: "Transcribes and cleans up in one request when both jobs use the same model.",
                       textShows: "Text after you stop", models: [] },
        codex: { icon: "openai", help: "Streams a phrase at a time, %1.",
                 signIn: chatGptSignIn, textShows: "A phrase at a time",
                 models: [{ name: "GPT Live Transcribe", note: "Streams each phrase as you pause. Uses your ChatGPT plan." }] },
        "chatgpt-astra": { icon: "openai", help: astraPlanBilling, textShows: "Text after you stop",
                           signIn: chatGptSignIn,
                           models: [{ name: astraName, note: "Text appears after you stop. " + astraSpeechPairing + " " + Schema.row("openAiAuthMode").shared }] },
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
    // Astra returns text only after the dictation ends.
    function streams(id) {
        const source = modelSource("speech", id)
        if (source === "localModel") return !!(catalogModel(Models.localModelChoice) || {}).streams
        return source === "fixed" && !isCloud(id) && !isAstraPlan(id)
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
            return cloud(provider.id).check.failure === "keyRefused" ? keyRefused : connectionFailed
        if (provider.signInChecking) return checking
        if (provider.state === "unknown")
            return (provider.signInCheckFailure || (provider.signsIn ? signInUnknown : notChecked)).replace(/\.$/, "")
        if (provider.id === "local" && provider.state === "noModel" && !provider.refines) {
            const m = catalogModel(Models.localModelChoice)
            if (m) return downloadStatus(m.id, m.sizeBytes)
        }
        if (provider.state === "notDownloaded") return downloadStatus(Models.quickCleanup.id, Models.quickCleanup.sizeBytes)
        return provider.problem.replace(/\.$/, "")
    }
    // "Downloading, 40%" while a download runs, else "25 MB download".
    function downloadStatus(file, bytes) {
        const fraction = Models.downloads[file]
        return fraction !== undefined ? "Downloading, " + Words.percent(fraction) : size(bytes) + " download"
    }
    // What setup says of a service while its sign-in is checked.
    readonly property string checking: "Checking…"
    // Asks for the speech sign-ins, as a page that shows them does when it
    // opens, while one of ids (every service that signs in, by default)
    // is still unknown; Check again asks Models.checkSignIns() itself.
    function checkUnknownSignIns(ids) {
        const unknown = s => s.signsIn && s.state === "unknown" && !s.signInChecking && (!ids || ids.includes(s.id))
        const unchecked = Models.speechServices.filter(unknown)
        if (unchecked.some(s => s.id !== "gemini-ai")) Models.checkSignIns()
        if (unchecked.some(s => s.id === "gemini-ai")) Accounts.recheck("gemini-ai")
    }
    readonly property string notChecked: "Not checked yet"
    // A cloud service with no key, or Azure with no address.
    readonly property string noKey: "No API key"
    readonly property string noAddress: "No server address"
    // A cloud service whose last check failed; connectionFailed also a
    // server's, in its group's heading.
    readonly property string keyRefused: "Key refused"
    readonly property string connectionFailed: "Connection failed"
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
    // Which setup action to offer. Automatic with no working key offers
    // browser sign-in before the user has chosen plan billing.
    function usesChatGpt(id) {
        return isAstraPlan(id) || (id === "openai" && !openAiKey() && !(openAiProxy && Settings.values.cliproxyBaseUrl))
    }
    function needsChatGpt(id) {
        return usesChatGpt(id) && (!Accounts.chatGpt.available || !Accounts.chatGpt.signedIn)
    }
    // needsChatGpt, except for the first cleanup service while Astra cleans
    // up in the speech request, which runs on the speech service's sign-in.
    function signInNeeded(role, id) {
        return needsChatGpt(id) && !(role === "refinement" && cleansInSpeech && id === mainRefiner)
    }
    function checkSignIn(role, id) {
        if (usesChatGpt(id)) Accounts.checkChatGptSignIn()
        else if (role === "speech" && id !== "gemini-ai") Models.checkSignIns()
        else Accounts.recheck(id)
    }
    function checkingSignIn(role, provider) {
        if (usesChatGpt(provider.id)) return Accounts.chatGpt.busy || !!provider.signInChecking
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
    readonly property string recommended: _ratings.recommended
    readonly property string tightFit: _fits.tight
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
        if (!s.languages.length && (isCloud(s.id) || isAstraPlan(s.id) || s.id === "gemini-ai"))
            return Schema.row("spokenLanguage").options.filter(o => o.id !== "auto" || s.detects)
        return languageOptions(s.detects ? s.languages.concat(["auto"]) : s.languages)
    }
    // The file a job's service downloads to run a model: the Local Model
    // speech runs, or Quick cleanup's; "" for a service that downloads
    // nothing.
    function downloadOf(role, id, model) {
        if (modelSource(role, id) === "localModel") return model
        return isQuickCleanup(id) ? Models.quickCleanup.id : ""
    }
    function isDownloaded(file) { return Models.downloaded.includes(file) || file === Models.quickCleanup.id && Models.quickCleanup.downloaded }
    // Why the last download of a file failed, or "".
    function downloadProblem(file) {
        return file === Models.quickCleanup.id ? Models.quickCleanup.problem : (catalogModel(file) || { problem: "" }).problem
    }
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
    readonly property var runPlaces: Models.runPlaces.map(p => ({ id: p.id, label: p.available ? p.label : p.label + " (not available)" }))
    // Those a speech model can use: a Mac's NPU only tells speakers apart.
    function speechPlaces(places) { return Qt.platform.os === "osx" ? places.filter(p => p.id !== "npu") : places }
    // What a job runs on unless it has its own place.
    readonly property string sameRunsOn: Words.sameAs(Schema.row("localAcceleration").label,
        (accelerationOptions.find(o => o.id === Settings.values.localAcceleration) || { label: "" }).label)
    readonly property var graphicsCards: Models.graphicsCards.map(c => ({ id: c.id, label: c.label || "Missing graphics card" }))

    // The model browser's fixed wording.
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
    // The facts in a model's details, by key.
    readonly property var factLabels: ({ wordErrors: "Word errors", speed: "10 s of speech",
                                         languages: "Languages", licence: "Licence", file: "File" })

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
        "gemini-ai": { icon: "gemini", help: "Uses Antigravity CLI, CLI Proxy API or a Gemini API key." },
        openai: { icon: "openai", help: "Uses your ChatGPT plan or an OpenAI API key.",
                  signIn: "Continue with ChatGPT or add an OpenAI API key on Models." },
        anthropic: { icon: "claude", help: "Runs Claude Code locally for each transcript.",
                     signIn: "Install Claude Code and use /login in the CLI." },
        local: { icon: "cpu", help: "A model server running on this computer." },
        endpoint: { icon: "server", help: "Your own OpenAI- or Anthropic-compatible server." },
        quickcleanup: { icon: "eraser", help: "Removes filler words and fixes punctuation, in English, on this computer." },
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
    // Automatic can use a public API key before a plan is set up.
    function openAiSource() {
        return Settings.values.openAiAuthMode === Accounts.authModes.openAi.auto
            ? Accounts.services.find(s => s.id === "openai")?.source || ""
            : Settings.values.openAiAuthMode || ""
    }
    function openAiKey() {
        return [Accounts.authModes.openAi.codexApiKey, Accounts.authModes.openAi.env,
                Accounts.authModes.openAi.settings].includes(openAiSource())
    }
    readonly property string astraName: "GPT-6.3 Astra"
    function isAstraPlan(id) { return id === "chatgpt-astra" }
    function astraSpeech(id, model) { return isAstraPlan(id) || id === "openai-api" && Models.isAstraModel(model || "") }
    // A speech choice that can handle cleanup in the same request.
    function pairedRefiner(id, model) {
        if (id === "gemini-ai") return { service: id, model: model }
        if (astraSpeech(id, model)) return { service: "openai", model: "gpt-6.3-astra" }
        return null
    }
    function onePass(speechId, speechModel, refinerId, refinerModel) {
        const pair = pairedRefiner(speechId, speechModel)
        return !!pair && pair.service === refinerId && (refinerId === "openai"
            ? Models.isAstraModel(refinerModel || "") : pair.model === (refinerModel || Models.geminiModels[0].id))
    }
    // The speech service a dictation starts with when it handles both jobs,
    // or none while cleanup is off or a different model handles either job.
    // A dictation starts with the first service while it is ready or not
    // known to be unable to run, even when a later backup is ready. Unlike
    // running(), a sign-in check that could not reach the service does not
    // rule the first out: core still tries it first.
    readonly property string onePassService: {
        const first = mainSpeech ? service(mainSpeech) : null
        const startsFirst = first && ["ready", "unknown", ""].includes(first.state)
        const speech = startsFirst ? first : running("speech")
        return speech && onePass(speech.id, entryModel("speech", speech.id),
                                 mainRefiner, entryModel("refinement", mainRefiner)) ? speech.id : ""
    }
    readonly property bool cleansInSpeech: !!onePassService
    readonly property string astraPlanBilling: "Standard and Fast use your ChatGPT plan allowance."
    function astraNote(id) {
        return "Text appears after you stop. " + (isAstraPlan(id) ? astraPlanBilling
            : "OpenAI bills the API separately from ChatGPT. Fast costs 2× the Standard rate.")
    }
    function onePassText(id, model) {
        const name = id === "gemini-ai" ? modelName("speech", id, model) : astraName
        return name + " transcribes and cleans up in one request."
    }
    readonly property string cleanupSummary: onePassText(onePassService, entryModel("speech", onePassService))
    // The cleanup row says the first sentence, the speech rows both.
    readonly property string astraPairing: "When you choose " + astraName + " for speech and cleanup, it does both in one request."
    readonly property string astraSpeechPairing: astraPairing + " With another cleanup model, Astra only transcribes."
    function astraSpeechHelp(id) { return astraNote(id) + " " + astraSpeechPairing }

    // The models Gemini, ChatGPT and Claude suggest, [{ id, label }]; none for
    // another service, whose model is typed or the runner's or server's.
    function suggestedModels(id) {
        if (id === "gemini-ai") return Models.geminiModels
        return id === "openai" ? Models.openAiModels : id === "anthropic" ? Models.anthropicModels : []
    }
    // Where a job's service keeps the model it runs: "entry", its entry in
    // the order (every refinement service but Quick cleanup, a server, a
    // cloud service); "localModel", the Local Model setting (This
    // computer's speech); "fixed", none, as it runs its own (ChatGPT,
    // Claude, Quick cleanup, a cloud service with one unnamed model, a
    // speech service no group holds). Every question of what a service's
    // model is asks this.
    function modelSource(role, id) {
        const g = groupOf(id)
        if (role === "refinement") return g && g.refinementModel || "entry"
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
        return suggestedModels(id)
    }
    // The model a refinement service refines with, by its name in the
    // suggestions where it has one.
    function refinementModel(id) {
        const model = entryModel("refinement", id)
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
        if (!s.name) return "Cleanup would be slow on this computer. A cloud service or " + (hasQuickCleanup ? "Quick cleanup" : "skipping cleanup") + " will feel faster."
        return "Suggested for this computer: " + s.name + ", " + size(s.sizeBytes) + "." + (pull.error ? " " + pull.error : "")
    }

    // Groups and the orders' models ----------------------------------------------

    // The services Models groups its catalog under, in its order, each with
    // its provider id in each job ("" for a job it doesn't do) and any more
    // speech services (moreSpeech), the Accounts id of the sign-in behind
    // it, its panel (account, quickcleanup,
    // computer, servers, cloud or cliproxy), where its speech model is kept
    // and, where it isn't its entry, its cleanup model (modelSource), and
    // what it says while it lists no models (ModelsCatalog's words). Quick
    // cleanup's only in a build with it.
    readonly property var groups: _firstGroups.concat(addedClouds.map(_cloudGroup), _lastGroups)
    readonly property var _firstGroups: [
        { id: "gemini-ai", label: "Gemini", icon: "gemini", speech: "gemini-ai", refinement: "gemini-ai",
          account: "gemini-ai", panel: "account", speechModel: "entry", empty: "noModels" },
        { id: "chatgpt", label: "ChatGPT", icon: "openai", speech: "chatgpt-astra", moreSpeech: ["codex"], refinement: "openai",
          account: "openai", panel: "account", speechModel: "fixed", empty: "noModels" },
        { id: "claude", label: "Claude", icon: "claude", speech: "claude", refinement: "anthropic", account: "anthropic",
          panel: "account", speechModel: "fixed", empty: "noModels" }
    ].concat(hasQuickCleanup ? [
        { id: "quickcleanup", label: "Quick cleanup", icon: "eraser", speech: "", refinement: "quickcleanup", account: "",
          panel: "quickcleanup", speechModel: "fixed", refinementModel: "fixed", empty: "noModels" }
    ] : [], [
        { id: "computer", label: "This computer", icon: "cpu", speech: "local", refinement: "local", account: "",
          panel: "computer", speechModel: "localModel", empty: "noModels" }
    ])
    // Whether this build has Quick cleanup, which Models lists only then.
    readonly property bool hasQuickCleanup: !!Models.quickCleanup.id
    // Quick cleanup's service: a row that is about it alone asks this.
    function isQuickCleanup(id) { return !!id && (groupOf(id) || {}).panel === "quickcleanup" }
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
                 panel: "cloud", speechModel: s.models.length ? "entry" : "fixed", empty: "noModels" }
    }
    // Every group, a cloud service's added or not, in one binding of
    // Models' list, so a service being added or removed is never in neither.
    readonly property var everyGroup: _firstGroups.concat(Models.cloudServices.map(_cloudGroup), _lastGroups)
    // A group by its id, or null for none.
    function group(id) { return everyGroup.find(g => g.id === id) || null }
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
        const shared = name === astraName
                       || Models.cloudServices.some(s => s.id !== id && cloudModels(s).some(m => m.label === name))
                       || Models.catalog.some(m => m.name === name)
        return shared ? name + " on " + cloud(id).label : name
    }
    // The model an entry runs, by id: the Local Model speech runs, a cloud
    // service's (its default while the entry names none), else the entry's
    // own ("" for a speech service that names its model).
    function entryModel(role, id) {
        const source = modelSource(role, id)
        if (source === "localModel") return Models.localModelChoice
        if (source === "fixed") return ""
        if (id === "gemini-ai") return serviceOf(role, id).model
        return isCloud(id) ? cloud(id).model : entry(role, id).model || ""
    }

    // The service a job runs now: the first that is ready, else the first
    // while nothing says it can't (not checked yet), else none. While Astra
    // cleans up in the speech request, cleanup's is the cleanup order's
    // first service. Speech's is DictationStatus's runner, while the first
    // can.
    function running(role) {
        if (role === "refinement" && cleansInSpeech) return provider(mainRefiner)
        const chain = order(role).map(id => serviceOf(role, id))
        return chain.find(s => s.state === "ready")
            || (chain.length && ["unknown", ""].includes(chain[0].state) && !chain[0].signInCheckFailure ? chain[0] : null)
    }
    // The first service of a job's order can't run now, and Fix opens it.
    function firstCantRun(role) {
        const first = order(role)[0]
        return !!first && (running(role) || { id: "" }).id !== first
    }
}
