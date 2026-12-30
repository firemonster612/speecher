import QtQuick
import Speecher.Theme

// One card of a whole-card choice, OptionCards' shell: the chosen card
// takes a pencil wash, outline and check, and the others lighten under the
// pointer.
// Content goes inside, laid out within padding; the check sits in the top
// right corner, so leave room for it beside the first line.
Rectangle {
    id: card

    property bool selected: false
    property bool focused: false
    property int padding: 14
    // Pressed through content that takes presses itself.
    property bool held: false
    default property alias content: body.data
    signal activated()

    radius: Theme.radiusLarge
    color: selected ? Theme.accentSoft : tap.pressed || held ? Theme.fillStrong : hover.hovered ? Theme.fill : "transparent"
    border.width: 1
    border.color: selected ? Theme.accent : hover.hovered ? Theme.borderStrong : Theme.border
    Accessible.role: Accessible.RadioButton
    Accessible.checked: selected
    Accessible.onPressAction: activated()
    Accessible.onToggleAction: activated()

    Item {
        id: body
        x: card.padding
        y: card.padding
        width: card.width - card.padding * 2
        height: card.height - card.padding * 2
    }
    Rectangle {
        width: 18
        height: 18
        radius: width / 2
        anchors.right: parent.right
        anchors.top: parent.top
        anchors.margins: 12
        color: Theme.accent
        visible: card.selected
        Icon { anchors.centerIn: parent; name: "check"; size: 12; color: Theme.accentText }
    }
    FocusRing { target: card; shown: card.focused }

    HoverHandler { id: hover; cursorShape: Qt.PointingHandCursor }
    TapHandler { id: tap; onTapped: card.activated() }
}
