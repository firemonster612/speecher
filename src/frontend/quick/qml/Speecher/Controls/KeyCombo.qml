pragma ComponentBehavior: Bound
import QtQuick
import Speecher.Theme

// A shortcut as a row of key caps, such as ["Ctrl", "Space"]. size is
// KeyCap's. pressed sinks every cap and lit inks them, as when the shortcut
// is being held.
Row {
    id: combo

    property var keys: []
    property string size: "medium"
    property bool pressed: false
    property bool lit: false

    spacing: size === "large" ? 10 : 4

    Repeater {
        model: combo.keys
        KeyCap {
            required property string modelData
            text: modelData
            size: combo.size
            pressed: combo.pressed
            lit: combo.lit
        }
    }
}
