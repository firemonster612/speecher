import QtQuick
import QtQuick.Templates as T
import Speecher.Theme

// A thin scroll bar over the edge of a scrolling view, in view whenever the
// view holds more than it shows. A list's rows can end gutter before it, as
// a menu's do.
T.ScrollBar {
    id: control
    readonly property real gutter: visible ? width : 0
    implicitWidth: 10
    padding: 2
    minimumSize: 0.08
    hoverEnabled: true
    visible: size < 1

    contentItem: Rectangle {
        implicitWidth: 6
        radius: width / 2
        color: control.pressed || control.hovered ? Theme.textTertiary : Theme.borderStrong
        Behavior on color { EaseColor {} }
    }
}
