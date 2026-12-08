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
    // "off", or the default level.
    readonly property string current: Settings.values.refinementEnabled !== false ? Settings.values.cleanupLevel || "" : "off"

    function choose(id) {
        if (id === "off") {
            Settings.set("refinementEnabled", false)
            return
        }
        const before = Settings.values.cleanupLevel
        const wasOff = Settings.values.refinementEnabled === false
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
                reset.forEach(p => Object.keys(p.rules).forEach(rule => Library.setProfileRule(p.id, rule, p.rules[rule])))
            }
        })
    }
    function rulesReset(level, profiles) {
        return "Cleanup level is " + level + ". " + (profiles === 1 ? "1 profile's" : profiles + " profiles'")
             + " rule changes went with the old level."
    }
}
