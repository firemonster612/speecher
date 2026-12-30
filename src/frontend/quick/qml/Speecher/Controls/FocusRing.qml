import QtQuick
import Speecher.Theme

// The keyboard focus ring: a pencil outline around target,
// following its corner radius.
Rectangle {
    property Item target
    property bool shown: false
    property real targetRadius: (target as Rectangle)?.radius ?? Theme.radius

    anchors.fill: target
    anchors.margins: -3
    radius: targetRadius - anchors.margins
    color: "transparent"
    border.width: 2
    border.color: Theme.accentRing
    visible: shown
}
