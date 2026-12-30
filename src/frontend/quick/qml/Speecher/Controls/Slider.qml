import QtQuick
import QtQuick.Templates as T
import Speecher.Theme

// A horizontal slider. A bubble shows the value while dragging. format turns the value into its label.
T.Slider {
    id: control

    property var format: v => String(Math.round(v))

    implicitWidth: 200
    implicitHeight: 24
    hoverEnabled: true
    focusPolicy: Qt.StrongFocus
    opacity: enabled ? 1 : Theme.disabledOpacity

    background: Item {
        x: control.leftPadding
        y: control.topPadding + control.availableHeight / 2 - height / 2
        width: control.availableWidth
        height: 4
        Rectangle { anchors.fill: parent; radius: 2; color: Theme.fillStrong }
        Rectangle {
            width: control.visualPosition * parent.width
            height: parent.height
            radius: 2
            color: Theme.accent
        }
    }

    handle: Rectangle {
        id: handle
        x: control.leftPadding + control.visualPosition * (control.availableWidth - width)
        y: control.topPadding + control.availableHeight / 2 - height / 2
        width: 16
        height: 16
        radius: width / 2
        color: Theme.sliderHandle
        border.width: 1
        border.color: Theme.knobEdge
        FocusRing { target: handle; shown: control.visualFocus }

        TipBody {
            anchors.horizontalCenter: parent.horizontalCenter
            y: -height - 8
            text: control.format(control.value)
            visible: control.pressed
        }
    }
}
