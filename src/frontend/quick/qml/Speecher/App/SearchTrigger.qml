import QtQuick
import Speecher.Theme
import Speecher.Controls
import Speecher.Wording

// Search's field in the title strip. It looks like a field with its
// shortcut's keys and opens the search palette (activated), which does the
// searching.
Rectangle {
    id: trigger
    objectName: "searchTrigger"
    signal activated()

    implicitWidth: 420
    implicitHeight: Theme.controlHeight
    radius: Theme.radius
    color: tap.pressed ? Theme.surfacePressed : hover.hovered ? Theme.surfaceHover : Theme.raised
    border.width: 1
    border.color: hover.hovered ? Theme.borderStrong : Theme.border
    Behavior on color { EaseColor {} }
    Behavior on border.color { EaseColor {} }

    Row {
        x: 10
        width: parent.width - x - keys.width - 16
        anchors.verticalCenter: parent.verticalCenter
        spacing: 8
        Icon { name: "search"; size: 14; color: Theme.textTertiary; anchors.verticalCenter: parent.verticalCenter }
        Txt { text: Words.shell.searchSettings; tone: "tertiary"; elide: Text.ElideRight; anchors.verticalCenter: parent.verticalCenter }
    }
    // Qt reads Ctrl in a shortcut as ⌘ on macOS.
    KeyCombo {
        id: keys
        keys: [Qt.platform.os === "osx" ? "⌘" : "Ctrl", "K"]
        size: "small"
        anchors.right: parent.right
        anchors.rightMargin: 6
        anchors.verticalCenter: parent.verticalCenter
    }
    HoverHandler { id: hover; cursorShape: Qt.PointingHandCursor }
    TapHandler { id: tap; onTapped: trigger.activated() }
    activeFocusOnTab: true
    Keys.onReturnPressed: { triggerFocus.keyed(); trigger.activated() }
    Keys.onSpacePressed: { triggerFocus.keyed(); trigger.activated() }
    FocusVisible { id: triggerFocus }
    FocusRing { target: trigger; shown: triggerFocus.shown }
    Accessible.role: Accessible.Button
    Accessible.name: Words.shell.searchSettings
    Accessible.onPressAction: trigger.activated()
}
