pragma Singleton
import QtQuick
import Speecher.Controls
import Speecher.Backend
import Speecher.Wording

// The two models a meeting runs: one that writes during the call, and one that
// goes over the whole call after it, or none. core picks a Local Model for
// each until the person chooses (Recording.plan). Models sets them; Meetings
// says what they are. pass is "during" or "after".
QtObject {
    id: meeting

    readonly property var during: ({ service: Recording.plan.service || "", model: Recording.plan.model || "" })
    readonly property var after: ({ service: Recording.plan.secondService || "", model: Recording.plan.secondModel || "" })

    readonly property var t: ({
        dictation: "Dictation",
        during: "Meetings, during the call",
        after: "Meetings, after the call",
        duringNote: "Writes the words as people talk",
        afterNote: "Goes over the whole call again and fixes mistakes",
        sends: name => "Sends the call's audio to " + name,
        off: "Off",
        offNote: "You keep what was written during the call",
        turnOn: "Turn on",
        turnOff: "Turn off",
        useFor: "Use for…",
        cantLive: "It can't write while people talk",
        notDownloaded: size => "Not downloaded yet, " + size,
        needsDownload: (name, size) => "Meetings need " + name + ", a " + size + " download.",
        downloading: percent => "Downloading, " + percent,
        gettingModel: (name, percent) => "Downloading " + name + ", " + percent,
        needsSpeakers: size => "Speecher can tell the people on a call apart after a " + size + " download.",
        gettingSpeakers: percent => "Downloading what tells people apart, " + percent,
        download: "Download",
        nowDuring: name => name + " now writes during meetings.",
        nowAfter: name => name + " now goes over meetings afterwards.",
        change: "Change"
    })

    function _model(choice) { return choice.model || ModelText.entryModel("speech", choice.service) }
    function nameOf(choice) {
        return choice.service ? ModelText.modelName("speech", choice.service, _model(choice)) || ModelText.service(choice.service).label : ""
    }
    // Whose computer hears it: empty for this one.
    function sentTo(choice) { return !choice.service || choice.service === "local" ? "" : ModelText.groupLabel("speech", choice.service) }
    function uses(choice, service, model) { return choice.service === service && _model(choice) === model }
    function canDuring(service) { return (Recording.plan.canRecord || []).includes(service) }

    // "Parakeet 0.6B during the call, then Cohere Transcribe 2 after it. No
    // audio leaves this computer."
    readonly property string summary: {
        if (!during.service) return ""
        const to = [sentTo(during), sentTo(after)].filter((name, i, all) => name && all.indexOf(name) === i)
        return nameOf(during) + " during the call" + (after.service ? ", then " + nameOf(after) + " after it. " : ". ")
            + (to.length ? t.sends(Words.list(to)) + "." : "No audio leaves this computer.")
    }

    // A Local Model still to download, "" for none.
    function missing(choice) {
        const file = choice.service ? ModelText.downloadOf("speech", choice.service, _model(choice)) : ""
        return file && !ModelText.isDownloaded(file) ? file : ""
    }
    // What tells the people on a call apart, while it is still to download.
    readonly property var missingSpeakers: Models.speakerModels.filter(model => !Models.downloaded.includes(model.id))
    readonly property real speakersSize: missingSpeakers.reduce((sum, model) => sum + model.sizeBytes, 0)
    // How much of that is here while it downloads, from 0; -1 while it doesn't.
    readonly property real speakersProgress: missingSpeakers.some(model => Models.downloads[model.id] !== undefined)
        ? missingSpeakers.reduce((sum, model) => sum + (Models.downloads[model.id] || 0) * model.sizeBytes, 0) / speakersSize : -1
    // Gets what Start waits for, and what tells people apart with it.
    function download() {
        for (const file of [missing(during), ...missingSpeakers.map(model => model.id)])
            if (file && Models.downloads[file] === undefined) Models.download(file)
    }
    function sizeOf(file) { return ModelText.size((ModelText.catalogModel(file) || { sizeBytes: 0 }).sizeBytes) }

    // Chooses a model, and gets it where it isn't here yet: Start waits for it.
    function choose(pass, service, model) {
        const row = pass === "during" ? "recordingService" : "recordingSecond"
        const before = Settings.values[row]
        const passBefore = Settings.values.recordingSecondPass
        const choice = { service: service, model: model }
        Settings.set(row, choice)
        if (pass === "after") Settings.set("recordingSecondPass", true)
        const file = missing(choice)
        if (file && Models.downloads[file] === undefined) Models.download(file)
        Toaster.show(pass === "during" ? t.nowDuring(nameOf(choice)) : t.nowAfter(nameOf(choice)), {
            actionText: Words.undo,
            action: () => { Settings.set(row, before); Settings.set("recordingSecondPass", passBefore) }
        })
    }
}
