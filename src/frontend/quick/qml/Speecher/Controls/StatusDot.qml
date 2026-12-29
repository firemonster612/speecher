import QtQuick
import Speecher.Theme

// A status dot. pulse sends a soft ring outward from it on a loop, while it
// can be seen in a window, not on a page put away.
Item {
    id: root
    property color color: Theme.positive
    property bool pulse: false
    property int size: 8

    implicitWidth: size
    implicitHeight: size

    Rectangle {
        id: halo
        anchors.centerIn: parent
        width: root.size
        height: root.size
        radius: width / 2
        color: root.color
        opacity: 0
        SequentialAnimation on scale {
            running: root.pulse && root.visible && root.Window.window !== null
            loops: Animation.Infinite
            Ease { from: 1; to: 1 + 1.6 * Theme.movement; duration: Theme.ms(1600) }
            PauseAnimation { duration: Theme.ms(400) }
        }
        SequentialAnimation on opacity {
            running: root.pulse && root.visible && root.Window.window !== null
            loops: Animation.Infinite
            Ease { from: 0.45; to: 0; duration: Theme.ms(1600) }
            PauseAnimation { duration: Theme.ms(400) }
        }
    }
    Rectangle { anchors.fill: parent; radius: width / 2; color: root.color }
}
