import QtQuick
import QtQuick.Window

// Gives the keys back to what had them before scope opened in place, once it
// closes. Not when the person has gone on to another control, which keeps
// them.
Item {
    id: root

    required property Item scope
    property Item _from: null
    property bool _byKeys: false

    // Before scope opens, or starts over for something else.
    function remember() {
        const at = Window.activeFocusItem
        if (at && !_within(at, scope)) _from = at
    }
    // Whether the keys are in scope, or with nothing in particular.
    function held() {
        const at = Window.activeFocusItem
        return !at || _within(at, scope) || _within(scope, at)
    }
    // byKeys shows the focus ring. Once all has closed: what opened scope
    // may be hidden until then.
    function giveBack(byKeys) {
        _byKeys = byKeys
        Qt.callLater(_giveBack)
    }
    function _giveBack() {
        if (_from && _from.visible && held()) _from.forceActiveFocus(_byKeys ? Qt.TabFocusReason : Qt.MouseFocusReason)
    }
    function _within(item, ancestor) {
        for (let p = item; p; p = p.parent) if (p === ancestor) return true
        return false
    }
}
