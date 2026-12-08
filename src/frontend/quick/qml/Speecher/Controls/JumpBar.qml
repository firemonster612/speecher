pragma ComponentBehavior: Bound
import QtQuick
import Speecher.Theme

// Links to the sections of a long page, the one in view lit, for under the
// page's heading. It shows currentIndex and only says which was pressed
// (picked); the page scrolls there and follows the scroll. Tab reaches it
// once; Left and Right pick the section before or after, Return and Space
// the lit one again.
//   JumpBar { labels: ["Level", "Profiles"]; currentIndex: page.inView; onPicked: i => page.reveal(sections[i]) }
FocusScope {
    id: root

    property var labels: []
    property int currentIndex: 0
    signal picked(int index)

    implicitWidth: row.implicitWidth
    implicitHeight: 30
    activeFocusOnTab: true
    Accessible.role: Accessible.PageTabList

    Keys.onLeftPressed: { focusVisible.keyed(); _pick(currentIndex - 1) }
    Keys.onRightPressed: { focusVisible.keyed(); _pick(currentIndex + 1) }
    Keys.onReturnPressed: { focusVisible.keyed(); _pick(currentIndex) }
    Keys.onSpacePressed: { focusVisible.keyed(); _pick(currentIndex) }
    function _pick(i) { if (i >= 0 && i < labels.length) picked(i) }
    FocusVisible { id: focusVisible }

    // The lit link's pill, gliding to the next one lit.
    Rectangle {
        id: thumb
        readonly property Item target: repeater.count > root.currentIndex ? repeater.itemAt(root.currentIndex) : null
        x: target ? target.x : 0
        width: target ? target.width : 0
        height: root.height
        radius: Theme.radius
        color: Theme.fillStrong
        Behavior on x { enabled: Theme.movement > 0; Ease { duration: Theme.slow; curve: Theme.springy } }
        Behavior on width { enabled: Theme.movement > 0; Ease { duration: Theme.slow } }
    }
    FocusRing { target: thumb; shown: focusVisible.shown }

    Row {
        id: row
        height: parent.height
        Repeater {
            id: repeater
            model: root.labels
            delegate: Item {
                id: link
                required property string modelData
                required property int index
                readonly property bool lit: index === root.currentIndex
                width: label.implicitWidth + 20
                height: row.height
                Accessible.role: Accessible.PageTab
                Accessible.name: modelData
                Accessible.selected: lit
                Accessible.onPressAction: root._pick(index)

                Rectangle {
                    anchors.fill: parent
                    radius: Theme.radius
                    color: tap.pressed ? Theme.fillStrong : Theme.fill
                    opacity: (hover.hovered || tap.pressed) && !link.lit ? 1 : 0
                    Behavior on opacity { Ease { duration: Theme.fast } }
                }
                Txt {
                    id: label
                    anchors.centerIn: parent
                    text: link.modelData
                    variant: "labelSmall"
                    tone: link.lit ? "primary" : "secondary"
                }
                HoverHandler { id: hover; cursorShape: Qt.PointingHandCursor }
                TapHandler { id: tap; onTapped: { focusVisible.pointed(); root.forceActiveFocus(); root._pick(link.index) } }
            }
        }
    }
}
