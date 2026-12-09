import QtQuick
import QtQuick.Window

// Keeps Tab and Shift+Tab inside scope while focus is in it, wrapping around
// instead of reaching the window behind, for something modal that is an
// item in the window rather than a popup (a dialog, a side panel). Shortcuts,
// because the focused control moves focus on Tab itself before the key could
// reach a handler. Only the trap that holds focus listens, so traps over one
// another never claim the same key.
Item {
    id: trap

    required property Item scope
    // Where Tab goes from scope itself, rather than the first item in it.
    property Item first: null
    readonly property bool active: enabled && inside(Window.activeFocusItem)

    function inside(item) {
        for (let p = item; p; p = p.parent) if (p === scope) return true
        return false
    }
    function step(forward) {
        let next = Window.activeFocusItem
        if (forward && first && next === scope) { first.forceActiveFocus(Qt.TabFocusReason); return }
        do next = next.nextItemInFocusChain(forward)
        while (next && !inside(next))
        if (next) next.forceActiveFocus(forward ? Qt.TabFocusReason : Qt.BacktabFocusReason)
    }

    Shortcut { sequences: ["Tab"]; enabled: trap.active; onActivated: trap.step(true) }
    Shortcut { sequences: ["Backtab", "Shift+Tab", "Shift+Backtab"]; enabled: trap.active; onActivated: trap.step(false) }
}
