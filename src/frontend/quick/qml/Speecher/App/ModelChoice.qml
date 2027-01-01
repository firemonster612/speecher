pragma Singleton
import QtQuick
import Speecher.Controls
import Speecher.Backend
import Speecher.Wording

// Saves Service Orders on Models and in setup. Use puts the chosen model
// first and the old first leaves the order. Choosing Astra or a Gemini model
// for speech also puts it first for cleanup. Undo restores the orders that changed.
//
// A choice that can't run yet (a Local Model or Quick cleanup to download,
// a cleanup model for Ollama to pull, a sign-in to check) waits in pending, one per job: the
// order is not written and the model in use stays until the job ends ready,
// then the choice applies as Use does. Choosing again replaces it; a
// download it started keeps going and ends as downloaded. A job that ends
// not ready drops the choice and says why. It lives here, not on the page,
// so it outlives the window, which is hidden on close; while setup's draft
// is open a choice that comes ready is dropped instead of drafted.
QtObject {
    id: choice

    // By job: { service, model, file, name, job, change } where job is
    // download, pull, signIn or chatGpt, file the download's id, and change the one
    // it applies (use, addBackup or setModel), or null.
    property var pending: ({ speech: null, refinement: null })
    // Whether pending's job has been seen running, so its end can be told
    // from the moment before it starts.
    property var _started: ({ speech: false, refinement: false })
    readonly property var t: ModelsCatalog.words

    // Order rows and snapshots ----------------------------------------------------

    // The entry a choice writes: ChatGPT's and Claude's speech name no model,
    // and the Local Model's speech model is a row of its own.
    function _entry(role, service, model) {
        return ModelText.modelSource(role, service) === "entry" ? { service: service, model: model } : { service: service }
    }
    // The Local Model a choice makes speech's, or "" for any other choice.
    function _localModel(role, service, model) { return ModelText.modelSource(role, service) === "localModel" ? model : "" }
    // A copy of a job's order: Settings' list reads anew after each save.
    function _entries(role) { return Array.from(ModelText.entries(role), e => Object.assign({}, e)) }
    // Profiles can inherit Gemini's model even when it isn't in the order.
    function _snapshot(role, changesGemini) {
        const entries = _entries(role)
        if (changesGemini && !entries.some(e => e.service === "gemini-ai"))
            entries.push({ service: "gemini-ai", model: ModelText.savedModel(role, "gemini-ai"), inactive: true })
        return entries
    }
    function _pair() {
        const first = ModelText.mainSpeech
        return ModelText.pairedRefiner(first, ModelText.savedModel("speech", first))
    }
    // Only a switch to a different speech model pairs the orders.
    function saveOrder(role, entries, localModel) {
        const before = role === "speech" ? _pair() : null
        if (role === "speech" && localModel && localModel !== Settings.values.speechLocalModel)
            Settings.set("speechLocalModel", localModel)
        Settings.set(ModelText.orderRow(role), entries)
        if (role !== "speech") return false
        const pair = _pair()
        if (!pair || before?.service === pair.service && before.model === pair.model) return false
        const cleanup = ModelText.entries("refinement")
        if (ModelText.onePass(ModelText.mainSpeech, pair.model, cleanup[0]?.service, cleanup[0]?.model)) return false
        Settings.set("refinementServices", [pair].concat(cleanup.filter(e => e.service !== pair.service)))
        return true
    }
    // Saves the order and returns { paired, undo } to restore what changed.
    function _save(role, entries, localModel) {
        const changesGemini = entries.some(e => e.service === "gemini-ai")
        const before = _snapshot(role, changesGemini)
        const local = role === "speech" ? Settings.values.speechLocalModel || "" : ""
        const cleanup = role === "speech" ? _snapshot("refinement", entries[0]?.service === "gemini-ai") : null
        const paired = saveOrder(role, entries, localModel)
        return { paired: paired, undo: () => {
            if (role === "speech" && local !== Settings.values.speechLocalModel)
                Settings.set("speechLocalModel", local)
            Settings.set(ModelText.orderRow(role), before)
            if (paired) Settings.set("refinementServices", cleanup)
            Toaster.show(t.restored)
        } }
    }
    function _toast(text, undo) { Toaster.show(text, { actionText: Words.undo, action: undo }) }
    function _inUse(name, paired) {
        return paired && Settings.values.refinementEnabled !== false ? t.paired(name) : t.nowInUse(name)
    }
    function _name(role, service, model) { return ModelText.modelName(role, service, model) || ModelText.serviceOf(role, service).label }

    // What a choice needs before it can run: download, pull, signIn, setUp
    // (a server or runner the panel sets up), or "".
    function needs(role, service, model) {
        const file = ModelText.downloadOf(role, service, model)
        if (file || ModelText.modelSource(role, service) === "localModel") return ModelText.isDownloaded(file) ? "" : "download"
        // The cleanup model suggested here, which Ollama pulls for the runner.
        const runner = (ModelText.groupOf(service) || {}).panel === "computer"
        if (runner && model && model === Models.cleanupSuggestion.tag && !_listed(model)) return "pull"
        // A browser sign-in starts in the panel. Rechecking alone can't start it.
        if (ModelText.usesChatGpt(service)) return ModelText.needsChatGpt(service) ? "setUp" : ""
        // A runner, a server, a key or an address, which its panel sets up.
        const p = ModelText.serviceOf(role, service)
        if (["noRunner", "noServer", "noKey"].includes(p.state) || service === "gemini-ai" && p.state === "signedOut") return "setUp"
        // The first service isn't checked again to change its model.
        const unchecked = p.state === "unknown" && ModelText.order(role)[0] !== service
        return p.signsIn && (p.state === "signedOut" || unchecked) ? "signIn" : ""
    }

    // A ChatGPT sign-in in the browser is what the choice needs.
    function browserLogin(role, service, model) {
        const chosen = ModelText.order(role).includes(service) && ModelText.entryModel(role, service) === model
        return needs(role, service, model) === "setUp" && ModelText.usesChatGpt(service) && Accounts.chatGpt.available
            && (!chosen || ModelText.signInNeeded(role, service))
    }
    // Only its service's account keeps a speech model from a job, which the
    // group's heading on Models offers once for all its models. Gemini's needs
    // a sign-in, a server or a key.
    function heldByAccount(role, service, model) {
        if (role !== "speech") return false
        const need = needs(role, service, model)
        return need === "signIn" || need === "setUp" && service === "gemini-ai" || browserLogin(role, service, model)
    }

    // The chosen runner lists model, as Ollama does with ":latest" where
    // the name has no tag.
    function _listed(model) {
        const runner = ModelText.chosenRunner
        return !!runner && (runner.models.includes(model) || runner.models.includes(model + ":latest"))
    }

    // Choices ----------------------------------------------------------------------

    // Use: the model runs first, now or once it is ready. A server or
    // runner to set up first is its panel's business; nothing changes.
    function choose(role, service, model) {
        const need = needs(role, service, model)
        if (need === "setUp") return
        if (need) return _start(role, service, model, need, "use")
        cancel(role)
        use(role, service, model)
    }
    // A login started from the account panel alone leaves the order alone.
    function signInAndUse(role, service, model) {
        if (Accounts.chatGpt.busy) return
        Accounts.startChatGpt()
        if (Accounts.chatGpt.signingIn) hold(role, service, model, "chatGpt", "use")
    }
    // Add as backup and Use as <service>'s model, which wait only for the
    // model to download or pull.
    function addBackup(role, service, model) { _whenHere(role, service, model, "addBackup") }
    function setModel(role, service, model) { _whenHere(role, service, model, "setModel") }
    function _whenHere(role, service, model, change) {
        const need = needs(role, service, model)
        if (need === "download" || need === "pull") _start(role, service, model, need, change)
        else _apply(role, change, service, model)
    }
    // Starts job and holds the change for it.
    function _start(role, service, model, job, change) {
        const file = ModelText.downloadOf(role, service, model)
        if (job === "download" && Models.downloads[file] === undefined) Models.download(file)
        if (job === "pull" && !Models.pull.running) Models.pullCleanupModel()
        if (job === "signIn") ModelText.checkSignIn(role, service)
        hold(role, service, model, job, change)
    }
    // Waits for job (download, pull, signIn) to make the choice ready, in
    // place of any choice waiting, then applies change.
    function hold(role, service, model, job, change) {
        _set(role, { service: service, model: model, file: ModelText.downloadOf(role, service, model),
                     name: _name(role, service, model), job: job, change: change }, false)
        _resolve(role)
    }
    function _apply(role, change, service, model) {
        if (change === "addBackup") _append(role, service, model)
        else if (change === "setModel") _replaceModel(role, service, model)
        else use(role, service, model)
    }
    // Drops the waiting choice; a download it started keeps going.
    function cancel(role) { if (pending[role]) _set(role, null, false) }
    function cancelDownload(role, file) {
        const p = pending[role]
        if (p && p.job === "download" && p.file === file) cancel(role)
        Models.cancel(file)
    }
    function _set(role, value, started) {
        const p = Object.assign({}, pending)
        p[role] = value
        pending = p
        const s = Object.assign({}, _started)
        s[role] = started
        _started = s
    }

    // Puts the model first now. The old first leaves the order, and the
    // toast offers it back as the first backup.
    function use(role, service, model) {
        const current = _entries(role)
        const old = current[0]
        const others = current.filter((e, i) => i > 0 && e.service !== service)
        const oldName = old && old.service !== service ? ModelText.entryName(role, old.service) : ""
        const saved = _save(role, [_entry(role, service, model)].concat(others), _localModel(role, service, model))
        const message = _inUse(_name(role, service, model), saved.paired)
        if (!oldName) {
            _toast(message, saved.undo)
            return
        }
        const keep = { text: t.keepAsBackup, action: () => {
            const now = ModelText.entries(role)
            choice.saveOrder(role, now.slice(0, 1).concat([old], now.slice(1).filter(e => e.service !== old.service)), "")
            choice._toast(t.isFirstBackup(oldName), saved.undo)
        } }
        Toaster.show(t.leftOrder(message, oldName), { actions: [keep, { text: Words.undo, action: saved.undo }] })
    }
    // The service joins the end of the order with this model.
    function _append(role, service, model) {
        const entries = _entries(role).filter(e => e.service !== service).concat([_entry(role, service, model)])
        _toast(t.isBackup(_name(role, service, model)), _save(role, entries, _localModel(role, service, model)).undo)
    }
    // The service's entry takes this model and keeps its place.
    function _replaceModel(role, service, model) {
        const entries = _entries(role).map(e => e.service === service ? Object.assign({}, e, _entry(role, service, model)) : e)
        const saved = _save(role, entries, _localModel(role, service, model))
        _toast(t.isModelOf(_name(role, service, model), ModelText.groupLabel(role, service)), saved.undo)
    }
    readonly property string quickCleanupDeleteHelp: ModelsCatalog.quickCleanupText.deleteBlocked[Models.quickCleanup.deleteBlock] || ""

    function deleteDownload(role, service, file) {
        const quickCleanup = ModelText.isQuickCleanup(service)
        if (quickCleanup && quickCleanupDeleteHelp) {
            Toaster.show(quickCleanupDeleteHelp, { tone: "warning" })
            return
        }
        if (!Models.remove(file)) {
            const name = quickCleanup ? ModelsCatalog.quickCleanupText.model : _name(role, service, file)
            Toaster.show(t.notDeleted(name), { tone: "warning" })
            return
        }
        if (quickCleanup && ModelText.order(role).indexOf(service) > 0) removeBackup(role, service)
    }
    function removeBackup(role, service) {
        const entries = _entries(role)
        if (entries.length < 2) return
        const name = ModelText.entryName(role, service)
        _toast(t.leftBackups(name), _save(role, entries.filter(e => e.service !== service), "").undo)
    }
    // Edit order's drag, arrows and remove: the services in a new order,
    // each keeping its choices.
    function reorder(role, ids) {
        const current = _entries(role)
        const gone = current.find(e => !ids.includes(e.service))
        const entries = ids.map(id => current.find(e => e.service === id) || { service: id })
        const newFirst = ids[0] !== (current[0] || {}).service
        const saved = _save(role, entries, "")
        // A first that can't run says so, and what takes over, as the Order
        // row does.
        const first = ModelText.firstCantRun(role) ? ModelsCatalog.orderSummary(role)
                                                   : t.nowInUse(ModelText.entryName(role, ids[0]))
        const text = gone && newFirst ? t.leftOrder(first, ModelText.entryName(role, gone.service))
                   : gone ? t.leftBackups(ModelText.entryName(role, gone.service))
                   : newFirst ? first : t.reordered
        _toast(text, saved.undo)
    }
    // Saves one field of one service's entry in a job's order, the rest as
    // they are. A model typed for a service the order lacks adds the
    // service as a backup.
    function setField(role, id, field, value) {
        if (field === "model" && !ModelText.order(role).includes(id)) return addBackup(role, id, value)
        const entries = _entries(role).map(e => {
            if (e.service !== id) return e
            const changed = Object.assign({}, e)
            changed[field] = value
            return changed
        })
        const saved = _save(role, entries)
        if (saved.paired && !Settings.drafting) _toast(_inUse(ModelText.entryName(role, id), true), saved.undo)
    }

    // The waiting choice ---------------------------------------------------------------

    // "Next: Parakeet 0.6B, 40%" for a model about to be in use, "Adding
    // Parakeet 0.6B as a backup, 40%" or "Getting Parakeet 0.6B, 40%" for one
    // that won't be, or empty while nothing waits.
    function nextLine(role) {
        const p = pending[role]
        if (!p) return ""
        const worded = p.change === "addBackup" ? t.nextBackup : p.change === "setModel" ? t.nextModel : t.next
        if (p.job === "signIn" || p.job === "chatGpt") return worded(p.name, t.checkingSignIn)
        const fraction = p.job === "download" ? Models.downloads[p.file] : ModelText.pullFraction
        return worded(p.name, Words.percent(fraction || 0))
    }
    function _ready(role, p) {
        if (p.job === "chatGpt") return Accounts.chatGpt.signedIn && ModelText.usesChatGpt(p.service)
        if (p.job === "download") return ModelText.isDownloaded(p.file)
        if (p.job === "pull") return _listed(p.model)
        if (role === "speech") return ModelText.service(p.service).state === "ready"
        return (Accounts.services.find(s => s.id === p.service) || {}).state === "signedIn"
    }
    function _busy(role, p) {
        if (p.job === "chatGpt") return Accounts.chatGpt.signingIn
        if (p.job === "download") return Models.downloads[p.file] !== undefined
        // A pull that ends asks Ollama again for its models.
        if (p.job === "pull") return Models.pull.running || Models.detectingRunners
        return ModelText.checkingSignIn(role, ModelText.serviceOf(role, p.service))
    }
    function _failure(role, p) {
        if (p.job === "chatGpt") return Accounts.chatGpt.error
        if (p.job === "download") return ModelText.downloadProblem(p.file) ? t.notDownloaded(p.name, ModelText.downloadProblem(p.file)) : ""
        if (p.job === "pull") return Models.pull.error ? t.notDownloaded(p.name, Models.pull.error) : ""
        const s = ModelText.serviceOf(role, p.service)
        return t.notReady(ModelText.groupLabel(role, p.service), ModelText.status(s))
    }
    function _resolve(role) {
        const p = pending[role]
        if (!p) return
        if (Settings.drafting) return _set(role, null, false)
        if (_ready(role, p)) {
            _set(role, null, false)
            _apply(role, p.change, p.service, p.model)
        } else if (_busy(role, p)) {
            if (!_started[role]) _set(role, p, true)
        } else if (_started[role]) {
            _set(role, null, false)
            const why = _failure(role, p)
            if (why) Toaster.show(why, { tone: "warning" })
        }
    }
    function _resolveAll() { _resolve("speech"); _resolve("refinement") }

    readonly property Connections _models: Connections {
        target: Models
        function onChanged() { choice._resolveAll() }
        function onDownloadsChanged() { choice._resolveAll() }
        function onPullChanged() { choice._resolveAll() }
    }
    readonly property Connections _accounts: Connections {
        target: Accounts
        function onServicesChanged() { choice._resolveAll() }
        function onChatGptChanged() { choice._resolveAll() }
    }
    // Setup's draft opening drops what waits.
    readonly property bool _drafting: Settings.drafting
    on_DraftingChanged: _resolveAll()
}
