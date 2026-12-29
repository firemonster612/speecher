import QtQuick
import QtQuick.Templates as T
import Speecher.Theme

// A check box.
T.CheckBox {
    id: control
    implicitWidth: indicator.width + (text.length ? 8 + label.implicitWidth : 0)
    implicitHeight: 20
    hoverEnabled: true
    focusPolicy: Qt.StrongFocus
    spacing: 8
    opacity: enabled ? 1 : Theme.disabledOpacity

    indicator: Rectangle {
        id: box
        width: 18
        height: 18
        y: (control.height - height) / 2
        radius: Theme.radiusSmall
        readonly property color shade: control.checked ? Theme.accent : control.hovered ? Theme.fillStrong : Theme.fill
        // Pressing tints the box toward fillStrong, checked or not.
        color: control.pressed ? Qt.tint(shade, Theme.fillStrong) : shade
        border.width: control.checked ? 0 : 1
        border.color: Theme.borderStrong
        Icon {
            anchors.centerIn: parent
            name: "check"
            size: 13
            color: Theme.accentText
            visible: control.checked
        }
        FocusRing { target: box; shown: control.visualFocus }
    }
    contentItem: Txt {
        id: label
        leftPadding: box.width + control.spacing
        text: control.text
        variant: "label"
        verticalAlignment: Text.AlignVCenter
    }
}
