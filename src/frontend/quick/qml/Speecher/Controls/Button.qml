pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Templates as T
import Speecher.Theme

// A push button. variant: primary, secondary, ghost, danger. size: small,
// medium, large. iconName goes before the text, trailingIcon after it, and
// trailing takes an item to end the button with, such as the KeyCombo of its
// key; busy swaps the icon for a spinner.
T.Button {
    id: control

    property string variant: "secondary"
    property string size: "medium"
    property string iconName
    property string trailingIcon
    property bool busy: false
    property string tooltip
    property alias trailing: trailingSlot.data

    readonly property int _h: size === "small" ? 26 : size === "large" ? 38 : Theme.controlHeight
    // Its fill is the loudest thing on a page, so disabled it goes rather
    // than fades.
    readonly property bool _primary: variant === "primary" && enabled
    readonly property color _ink: _primary ? Theme.sheet : variant === "danger" ? Theme.negative : Theme.text

    implicitHeight: _h
    implicitWidth: Math.max(_h, contentItem.implicitWidth + leftPadding + rightPadding)
    leftPadding: text.length ? (size === "small" ? 10 : 14) : 0
    rightPadding: leftPadding
    focusPolicy: Qt.StrongFocus
    hoverEnabled: true
    opacity: enabled ? 1 : Theme.disabledOpacity
    Accessible.description: tooltip
    // Return presses it as Space does; with Ctrl, Alt or Meta held it is left
    // to the row around it.
    Keys.onReturnPressed: event => { if (event.modifiers) event.accepted = false; else if (!event.isAutoRepeat) click() }

    background: Rectangle {
        id: bg
        radius: Theme.radius
        color: {
            switch (control.variant) {
            case "primary": return !control.enabled ? Theme.fillStrong : control.down ? Theme.textPressed : control.hovered ? Theme.textHover : Theme.text
            case "danger": return control.down ? Theme.soft(Theme.negative, 0.22) : control.hovered ? Theme.soft(Theme.negative, 0.14) : "transparent"
            case "ghost": return control.down ? Theme.fillStrong : control.hovered ? Theme.fill : "transparent"
            default: return control.down ? Theme.surfacePressed : control.hovered ? Theme.surfaceHover : Theme.raised
            }
        }
        border.width: control.variant === "secondary" || control.variant === "danger" ? 1 : 0
        border.color: control.variant === "danger" ? Theme.soft(Theme.negative, 0.45) : control.hovered ? Theme.borderStrong : Theme.border
        FocusRing { target: bg; shown: control.visualFocus }
    }

    contentItem: Row {
        spacing: 6
        // The spinner takes the icon's place, and is built only while it
        // shows.
        Item {
            id: mark
            readonly property int size: control.size === "small" ? 14 : 16
            visible: control.busy || control.iconName.length > 0
            width: size
            height: size
            anchors.verticalCenter: parent.verticalCenter
            Loader {
                anchors.centerIn: parent
                active: control.busy
                sourceComponent: Spinner {
                    size: 14
                    color: control._primary ? Theme.sheet : Theme.textSecondary
                }
            }
            Icon {
                anchors.centerIn: parent
                name: control.iconName
                size: mark.size
                color: control._ink
                visible: !control.busy
            }
        }
        Txt {
            visible: control.text.length > 0
            text: control.text
            variant: control.size === "small" ? "labelSmall" : "label"
            color: control._ink
            anchors.verticalCenter: parent.verticalCenter
        }
        Icon {
            visible: control.trailingIcon.length > 0
            name: control.trailingIcon
            size: 14
            color: control._primary ? Theme.sheet : Theme.textSecondary
            anchors.verticalCenter: parent.verticalCenter
        }
        Row { id: trailingSlot; anchors.verticalCenter: parent.verticalCenter }
    }

    HoverTip { text: control.tooltip; shown: control.hovered }
}
