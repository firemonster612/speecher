import QtQuick
import QtQuick.Templates as T
import Speecher.Theme

// An on/off switch. A tap or Space flips it, and the knob can be dragged:
// let go past halfway and it flips (the template's own drag).
T.Switch {
    id: control

    implicitWidth: 36
    implicitHeight: 22
    hoverEnabled: true
    focusPolicy: Qt.StrongFocus
    opacity: enabled ? 1 : Theme.disabledOpacity

    indicator: Rectangle {
        id: track
        // position follows a drag; at rest it is checked's 0 or 1, so the
        // colours show where the knob will land before it is let go.
        readonly property bool on: control.position > 0.5
        width: control.width
        height: control.height
        radius: height / 2
        readonly property color shade: on ? (control.hovered ? Theme.accentHover : Theme.accent)
                                          : (control.hovered ? Theme.fillStrong : Theme.fill)
        // Pressing tints the track toward fillStrong, whichever way it is set.
        color: control.pressed ? Qt.tint(shade, Theme.fillStrong) : shade
        border.width: on ? 0 : 1
        // Off, the edge and the knob are tertiary ink, 3:1 on the card, so an
        // off switch reads as a control and not as a disabled one.
        border.color: Theme.textTertiary

        Rectangle {
            id: knob
            readonly property int inset: 3
            readonly property real size: track.height - inset * 2
            // Follows a drag, and slides the rest of the way on a flip.
            property real place: control.position
            Behavior on place { enabled: !control.pressed && Theme.movement > 0; Ease { duration: Theme.fast } }

            x: inset + place * (track.width - size - inset * 2)
            y: inset
            width: size
            height: size
            radius: height / 2
            color: track.on ? Theme.sheet : Theme.textTertiary
            Rectangle {
                anchors.fill: parent
                anchors.margins: -1
                z: -1
                radius: height / 2
                color: "transparent"
                border.color: Theme.knobEdge
                border.width: 1
                visible: !track.on
            }
        }
        FocusRing { target: track; shown: control.visualFocus }
    }
    contentItem: Item {}
}
