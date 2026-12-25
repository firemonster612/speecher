import QtQuick
import QtQuick.Effects
import Speecher.Theme

// What everything the popup says lies in: its capsule, and the offers over
// that. A pill while it is one bar; taller, it keeps the bar's round corners,
// so it stays one shape as it grows.
Item {
    default property alias content: body.data
    readonly property alias shadow: shadow

    RectangularShadow {
        id: shadow
        anchors.fill: body
        radius: body.radius
        blur: 24
        spread: -4
        offset.y: 8
        color: Theme.shadow
    }
    Rectangle {
        id: body
        anchors.fill: parent
        radius: Math.min(22, height / 2)
        color: Theme.sheet
        border.width: 1
        border.color: Theme.borderStrong
        clip: true
    }
}
