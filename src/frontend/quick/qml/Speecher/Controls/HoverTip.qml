pragma ComponentBehavior: Bound
import QtQuick
import Speecher.Theme

// A Tip built the first time it shows, for a control a long list may hold
// many of: a Tip is a popup, which costs each row that has one. Its parent
// is the control it names.
Loader {
    id: hoverTip

    property string text
    property string detail
    property bool shown: false
    // How long it waits once shown before it shows, as a Tip's delay.
    property int delay: Theme.tipDelay
    property bool _built: false

    active: shown && text.length > 0 || _built
    onLoaded: _built = true
    sourceComponent: Tip { parent: hoverTip.parent; text: hoverTip.text; detail: hoverTip.detail; shown: hoverTip.shown; delay: hoverTip.delay }
}
