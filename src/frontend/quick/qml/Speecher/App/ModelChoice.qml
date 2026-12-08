pragma Singleton
import QtQuick
import Speecher.Controls
import Speecher.Backend
import Speecher.Wording

// What choosing on Models does to a job's Service Order ("speech" or
// "refinement"), which holds one entry per service, each with its model.
// Use puts the chosen model first, and the old first leaves the order; every
// change toasts with Undo, which puts back the exact order it replaced.
//
// A choice that can't run yet (a Local Model to download, a cleanup model
// for Ollama to pull, a sign-in to check) waits in pending, one per job: the
// order is not written and the model in use stays until the job ends ready,
// then the choice applies as Use does. Choosing again replaces it; a
// download it started keeps going and ends as downloaded. A job that ends
// not ready drops the choice and says why. It lives here, not on the page,
// so it outlives the window, which is hidden on close; while setup's draft
// is open a choice that comes ready is dropped instead of drafted.
QtObject {
    id: choice

    // By job: { service, model, name, job, change } where job is download,
    // pull or signIn and change is the one it applies (use, addBackup or
    // setModel), or null.
    property var pending: ({ speech: null, refinement: null })
    // Whether pending's job has been seen running, so its end can be told
    // from the moment before it starts.
    property var _started: ({ speech: false, refinement: false })
    readonly property var t: ModelText.modelsPage

    // Order rows and snapshots ----------------------------------------------------

    // The entry a choice writes: ChatGPT's and Claude's speech name no model,
    // and the Local Model's speech model is a row of its own.
    function _entry(role, service, model) {
        return ModelText.modelSource(role, service) === "entry" ? { service: service, model: model } : { service: service }
    }
    // The Local Model a choice makes speech's, or "" for any other choice.
    function _localModel(role, service, model) { return ModelText.modelSource(role, service) === "localModel" ? model : "" }
    // A copy of the order as it is now, which later saves leave alone.
    function _snapshot(role) {
        return { entries: Array.from(ModelText.entries(role), e => Object.assign({}, e)),
                 local: Settings.values.speechLocalModel || "" }
    }
    // Saves an order, the Local Model first, so no save has Local Model
    // first with the model it had before.
    function _save(role, entries, localModel) {
        if (role === "speech" && localModel && localModel !== Settings.values.speechLocalModel)
            Settings.set("speechLocalModel", localModel)
        Settings.set(ModelText.orderRow(role), entries)
    }
    function restore(role, snapshot) {
        _save(role, snapshot.entries, snapshot.local)
        Toaster.show(t.restored)
    }
    function _undo(role, snapshot) { return { text: Words.undo, action: () => choice.restore(role, snapshot) } }
    function _name(role, service, model) {
        if (ModelText.modelSource(role, service) === "localModel") return (ModelText.catalogModel(model) || { name: model }).name
        const row = ModelText.catalogRows(role, ModelText.cardOf(service)).find(r => r.model === model)
        return ModelText.distinctName(service, row ? row.name : model || ModelText.serviceOf(role, service).label)
    }

    // What a choice needs before it can run: download, pull, signIn, setUp
    // (a server or runner the panel sets up), or "".
    function needs(role, service, model) {
        if (ModelText.modelSource(role, service) === "localModel") return Models.downloaded.includes(model) ? "" : "download"
        // The cleanup model suggested here, which Ollama pulls for the runner.
        const runner = (ModelText.groupOf(service) || {}).panel === "computer"
        if (runner && model && model === Models.cleanupSuggestion.tag && !_listed(model)) return "pull"
        // A runner, a server, a key or an address, which its panel sets up.
        const p = ModelText.serviceOf(role, service)
        if (["noRunner", "noServer", "noKey"].includes(p.state)) return "setUp"
        // The first service isn't checked again to change its model.
        const unchecked = p.state === "unknown" && ModelText.order(role)[0] !== service
        return p.signsIn && (p.state === "signedOut" || unchecked) ? "signIn" : ""
    }

    // The chosen runner lists model, as Ollama does with ":latest" where
    // the name has no tag.
    function _listed(model) {
        const runner = Models.runners.find(r => r.id === Settings.values.localRunner)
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
        if (job === "download" && Models.downloads[model] === undefined) Models.download(model)
        if (job === "pull" && !Models.pull.running) Models.pullCleanupModel()
        if (job === "signIn") ModelText.checkSignIn(role, service)
        hold(role, service, model, job, change)
    }
    // Waits for job (download, pull, signIn) to make the choice ready, in
    // place of any choice waiting, then applies change.
    function hold(role, service, model, job, change) {
        _set(role, { service: service, model: model, name: _name(role, service, model), job: job, change: change }, false)
        _resolve(role)
    }
    function _apply(role, change, service, model) {
        if (change === "addBackup") _append(role, service, model)
        else if (change === "setModel") _replaceModel(role, service, model)
        else use(role, service, model)
    }
    // Drops the waiting choice; a download it started keeps going.
    function cancel(role) { if (pending[role]) _set(role, null, false) }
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
        const before = _snapshot(role)
        const old = before.entries[0]
        const others = before.entries.filter((e, i) => i > 0 && e.service !== service)
        const oldName = old && old.service !== service ? ModelText.entryName(role, old.service) : ""
        _save(role, [_entry(role, service, model)].concat(others), _localModel(role, service, model))
        const name = _name(role, service, model)
        if (!oldName) {
            Toaster.show(t.nowInUse(name), { actions: [_undo(role, before)] })
            return
        }
        const keep = { text: t.keepAsBackup, action: () => {
            const now = ModelText.entries(role)
            choice._save(role, now.slice(0, 1).concat([old], now.slice(1).filter(e => e.service !== old.service)), "")
            Toaster.show(t.isFirstBackup(oldName), { actions: [choice._undo(role, before)] })
        } }
        Toaster.show(t.leftOrder(t.nowInUse(name), oldName), { actions: [keep, _undo(role, before)] })
    }
    // The service joins the end of the order with this model.
    function _append(role, service, model) {
        const before = _snapshot(role)
        _save(role, before.entries.filter(e => e.service !== service).concat([_entry(role, service, model)]),
              _localModel(role, service, model))
        Toaster.show(t.isBackup(_name(role, service, model)), { actions: [_undo(role, before)] })
    }
    // The service's entry takes this model and keeps its place.
    function _replaceModel(role, service, model) {
        const before = _snapshot(role)
        _save(role, before.entries.map(e => e.service === service ? Object.assign({}, e, _entry(role, service, model)) : e),
              _localModel(role, service, model))
        Toaster.show(t.isModelOf(_name(role, service, model), ModelText.groupLabel(role, service)),
                     { actions: [_undo(role, before)] })
    }
    function removeBackup(role, service) {
        const before = _snapshot(role)
        if (before.entries.length < 2) return
        const name = ModelText.entryName(role, service)
        _save(role, before.entries.filter(e => e.service !== service), "")
        Toaster.show(t.leftBackups(name), { actions: [_undo(role, before)] })
    }
    // Edit order's drag, arrows and remove: the services in a new order,
    // each keeping its choices.
    function reorder(role, ids) {
        const before = _snapshot(role)
        const gone = before.entries.find(e => !ids.includes(e.service))
        const entries = ids.map(id => before.entries.find(e => e.service === id) || { service: id })
        const newFirst = ids[0] !== (before.entries[0] || {}).service
        _save(role, entries, "")
        // A first that can't run is first while another takes over, as the
        // Order row says.
        const name = ModelText.entryName(role, ids[0])
        const first = ModelText.firstCantRun(role) ? t.isFirst(name) + " " + ModelText.orderSummary(role) : t.nowInUse(name)
        const text = gone && newFirst ? t.leftOrder(first, ModelText.entryName(role, gone.service))
                   : gone ? t.leftBackups(ModelText.entryName(role, gone.service))
                   : newFirst ? first : t.reordered
        Toaster.show(text, { actions: [_undo(role, before)] })
    }
    // Saves one field of one service's entry in a job's order, the rest as
    // they are. A model typed for a service the order lacks adds the
    // service as a backup.
    function setField(role, id, field, value) {
        if (field === "model" && !ModelText.order(role).includes(id)) return addBackup(role, id, value)
        Settings.set(ModelText.orderRow(role), ModelText.entries(role).map(e => {
            if (e.service !== id) return e
            const changed = Object.assign({}, e)
            changed[field] = value
            return changed
        }))
    }
    // Delete download: removes the file; core moves dictation to another
    // downloaded model if this one was chosen.
    function deleteDownload(id) { Models.remove(id) }

    // The waiting choice ---------------------------------------------------------------

    // "Next: Parakeet 0.6B, 40%" for a model about to be in use, "Adding
    // Parakeet 0.6B as a backup, 40%" or "Getting Parakeet 0.6B, 40%" for one
    // that won't be, or empty while nothing waits.
    function nextLine(role) {
        const p = pending[role]
        if (!p) return ""
        const worded = p.change === "addBackup" ? t.nextBackup : p.change === "setModel" ? t.nextModel : t.next
        if (p.job === "signIn") return worded(p.name, t.checkingSignIn)
        const fraction = p.job === "download" ? Models.downloads[p.model]
                       : Models.pull.totalBytes ? Models.pull.completedBytes / Models.pull.totalBytes : 0
        return worded(p.name, Words.percent(fraction || 0))
    }
    function _ready(role, p) {
        if (p.job === "download") return Models.downloaded.includes(p.model)
        if (p.job === "pull") return _listed(p.model)
        if (role === "speech") return ModelText.service(p.service).state === "ready"
        return (Accounts.services.find(s => s.id === p.service) || {}).state === "signedIn"
    }
    function _busy(role, p) {
        if (p.job === "download") return Models.downloads[p.model] !== undefined
        // A pull that ends asks Ollama again for its models.
        if (p.job === "pull") return Models.pull.running || Models.detectingRunners
        return ModelText.checkingSignIn(role, ModelText.serviceOf(role, p.service))
    }
    function _failure(role, p) {
        if (p.job === "download") return (ModelText.catalogModel(p.model) || {}).problem ? t.notDownloaded(p.name, ModelText.catalogModel(p.model).problem) : ""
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
    }
    // Setup's draft opening drops what waits.
    readonly property bool _drafting: Settings.drafting
    on_DraftingChanged: _resolveAll()
}
