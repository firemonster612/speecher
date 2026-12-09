pragma Singleton
import QtQuick
import Speecher.Controls
import Speecher.Backend
import Speecher.Wording

// Clean up my words as one choice, as Writing's level cards and Home's
// segments offer it: "off", or a Cleanup Level that turns cleanup on as the
// default. A new default drops the rule changes of the profiles that follow
// it; the toast says how many, and its Undo puts back the level and them.
QtObject {
    // Whether cleanup is off in every app.
    readonly property bool off: Settings.values.refinementEnabled === false
    // "off", or the default level.
    readonly property string current: off ? "off" : Settings.values.cleanupLevel || ""
    // The choice, as [{ id, label, help }]: Off, then each level.
    readonly property var options: [{ id: "off", label: "Off", help: "Pastes your words as spoken in every app, with no cleanup or translation." }]
        .concat(Schema.row("cleanupLevel").options.map(o => ({ id: o.id, label: o.label, help: Library.cleanupLevels.find(l => l.id === o.id).help })))

    function choose(id) {
        if (id === "off") {
            Settings.set("refinementEnabled", false)
            return
        }
        const before = Settings.values.cleanupLevel
        const wasOff = off
        const reset = id === before ? [] : Library.profiles.filter(p => !p.cleanup && p.changedRules > 0).map(p => ({
            id: p.id, rules: Library.builtInRules.reduce((on, r) => Object.assign(on, { [r.id]: !!p.rules[r.id] }), {}) }))
        if (wasOff) Settings.set("refinementEnabled", true)
        if (id !== before) Settings.set("cleanupLevel", id)
        if (!reset.length) return
        Toaster.show(rulesReset(Library.levelLabel(id), reset.length), {
            icon: "rotate-ccw", actionText: Words.undo,
            action: () => {
                Settings.set("cleanupLevel", before)
                if (wasOff) Settings.set("refinementEnabled", false)
                reset.forEach(p => Library.update("profiles", p.id, { rules: p.rules }))
            }
        })
    }
    function rulesReset(level, profiles) {
        return "Cleanup level is " + level + ". " + (profiles === 1 ? "1 profile's" : profiles + " profiles'")
             + " rule changes went with the old level."
    }
}
