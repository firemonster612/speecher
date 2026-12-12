pragma Singleton
import QtQuick
import Speecher.Backend
import Speecher.Wording

// Whether a dictation can start as set and which speech model it uses, as
// plain values that the sidebar's status, Home's readiness and the pages
// that warn about it all read. Everything reads Settings, System and Models
// as they show the settings, so setup's draft shows here too.
QtObject {
    id: status

    readonly property var t: ({
        noSpeech: "No speech service",
        takesOver: label => label + " takes over",
        cantPaste: "Can't start: nothing can paste",
        noShortcut: "Can't start: no shortcut",
        settingsStop: "Something in Settings stops dictation"
    })

    // Speech -------------------------------------------------------------------

    // The speech services in order, with their wording: dictation works
    // while any of them does.
    readonly property var chain: ModelText.order("speech").map(id => ModelText.service(id))
    readonly property var first: chain[0] || null
    // The first service that can run now, or null.
    readonly property var runner: chain.find(s => s.state === "ready") || null
    // ok while one runs; checking while none does and one is being checked;
    // notChecked while one nobody has checked yet could run (dictation can
    // start to try it); attention when none can.
    readonly property string speechState: runner ? "ok"
        : chain.some(s => s.signInChecking) ? "checking"
        : chain.some(s => s.state === "unknown" && !s.signInCheckFailure) ? "notChecked" : "attention"
    // The service to talk about: the one running, else the first not checked
    // yet, else the first.
    readonly property var speechService: runner || chain.find(s => s.state === "unknown") || first
    // A later service runs because the first can't.
    readonly property bool takesOver: !!runner && runner !== first
    // speechService's state in a few words.
    readonly property string speechStatus: runner ? (takesOver ? t.takesOver(runner.label) : ModelText.status(runner))
        : speechState === "checking" ? ModelText.checking
        : speechService ? ModelText.status(speechService) : t.noSpeech

    // The model a speech service runs, by name.
    function modelName(serviceId) { return ModelText.entryName("speech", serviceId) }
    // The model dictation uses now, or would once it can run.
    readonly property string model: speechService ? modelName(speechService.id) : t.noSpeech
    // How far the chosen Local Model has downloaded, 0 to 1, or -1 while it
    // isn't downloading.
    readonly property real downloadProgress: Models.downloads[Models.localModelChoice] ?? -1
    // The speech model a choice on Models waits for, and how far it is:
    // "Next: Parakeet 0.6B, 40%", or empty.
    readonly property string next: ModelChoice.nextLine("speech")

    // Problems -------------------------------------------------------------------

    // What stops a dictation or its cleanup: no speech service can run, Clean
    // up my words is on but no cleanup service can run, nothing can deliver
    // the words, or no dictation shortcut where the desktop gives shortcuts.
    readonly property var _refiners: ModelText.refiners.filter(id => id !== "none").map(id => ModelText.provider(id))
    readonly property var problems: ({
        speech: speechState === "attention",
        cleanup: !ModelText.astraCleans && _refiners.length > 0 && !_refiners.some(p => p.state === "ready" || p.state === "unknown"),
        pasting: System.pastingOutcome === "nothing",
        noShortcut: (Settings.values.globalShortcut || []).length === 0 && !Health.noShortcuts(System.checks)
    })
    // Something set in the Settings dialog stops dictation.
    readonly property bool settingsProblem: problems.pasting || problems.noShortcut

    // The line under the model's name: what stops dictation first, else the
    // speech service's state; warns says it needs attention.
    readonly property string stateLine: problems.speech ? speechStatus
        : problems.pasting ? t.cantPaste
        : problems.noShortcut ? t.noShortcut : speechStatus
    readonly property bool warns: problems.speech || settingsProblem || takesOver
    // The page, and the row on it, that fixes what stateLine says: the
    // panel of the speech service that can't run, or the speech order.
    readonly property string fixPage: !problems.speech && problems.pasting ? "pasting"
        : !problems.speech && problems.noShortcut ? "shortcuts" : "models"
    readonly property string fixRow: fixPage === "shortcuts" ? "globalShortcut"
        : fixPage === "pasting" ? ""
        : first && ModelText.firstCantRun("speech") && ModelText.cardOf(first.id) ? "service:" + ModelText.cardOf(first.id)
        : "speechServices"
}

