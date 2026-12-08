import QtQuick
import Speecher.Theme
import Speecher.Controls

// One row of a list of pages, in the sidebar or the Settings dialog: its
// icon and title, and a warning mark while something there stops dictation
// (warningText says what, to assistive tech). A marked entry is the current
// one, which the list's pill sits under, so it draws no wash of its own.
// Return and Space activate it; Up and Down ask the list to step.
Item {
    id: entry

    property string iconName
    property string text
    property bool marked: false
    property bool warning: false
    property string warningText
    signal activated()
    signal stepped(bool forward)

    implicitHeight: Theme.controlHeight
    activeFocusOnTab: true
    Keys.onReturnPressed: { entryFocus.keyed(); activated() }
    Keys.onSpacePressed: { entryFocus.keyed(); activated() }
    Keys.onUpPressed: { entryFocus.keyed(); stepped(false) }
    Keys.onDownPressed: { entryFocus.keyed(); stepped(true) }
    FocusVisible { id: entryFocus }
    Accessible.role: Accessible.PageTab
    Accessible.name: text
    Accessible.description: warning ? warningText : ""
    Accessible.selected: marked
    Accessible.onPressAction: activated()

    Rectangle {
        id: wash
        anchors.fill: parent
        radius: Theme.radius
        color: entry.marked ? "transparent" : tap.pressed ? Theme.fillStrong : hover.hovered ? Theme.fill : "transparent"
        Behavior on color { EaseColor {} }
    }
    FocusRing { target: wash; shown: entryFocus.shown }
    Row {
        x: 10
        anchors.verticalCenter: parent.verticalCenter
        spacing: 10
        Icon {
            visible: entry.iconName.length > 0
            name: entry.iconName
            size: 16
            color: entry.marked || hover.hovered ? Theme.text : Theme.textSecondary
            anchors.verticalCenter: parent.verticalCenter
        }
        Txt {
            text: entry.text
            variant: "label"
            strong: entry.marked
            tone: entry.marked || hover.hovered ? "primary" : "secondary"
            anchors.verticalCenter: parent.verticalCenter
        }
    }
    Icon {
        objectName: "warningMark"
        anchors.right: parent.right
        anchors.rightMargin: 10
        anchors.verticalCenter: parent.verticalCenter
        name: "circle-alert"
        size: 16
        color: Theme.warning
        opacity: entry.warning ? 1 : 0
        visible: opacity > 0
        Behavior on opacity { Ease {} }
    }
    HoverHandler { id: hover; cursorShape: Qt.PointingHandCursor }
    TapHandler { id: tap; onTapped: entry.activated() }
}
