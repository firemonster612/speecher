pragma ComponentBehavior: Bound
import QtQuick
import Speecher.Theme
import Speecher.Controls

// A list of pages with a selection pill under the current one,
// for the sidebar and the Settings dialog. Up and Down move focus through
// the entries and Return or Space opens one (activated). gapAfter leaves a
// small gap after that page, between two groups.
Item {
    id: list

    property var pages: []
    property string currentId
    property string gapAfter
    property bool icons: true
    signal activated(string pageId)
    // An entry took focus, or the pill moved to one, for a list that scrolls
    // to keep it in view.
    signal entryFocused(Item entry)
    signal entryMarked(Item entry)
    readonly property Item markedEntry: selection.target

    implicitHeight: column.implicitHeight

    function _step(item, forward) {
        const next = item.nextItemInFocusChain(forward)
        for (let p = next; p; p = p.parent)
            if (p === column) { next.forceActiveFocus(Qt.TabFocusReason); return }
    }

    Rectangle {
        id: selection
        property Item target: null
        width: list.width
        // The entry's place in the list, its slot's, so a layout change
        // reaches it.
        y: target ? target.parent.y : 0
        height: target ? target.height : 0
        radius: Theme.radius
        color: Theme.sheet
        border.width: 1
        border.color: Theme.border
        visible: target !== null

        function moveTo(item) {
            target = item
            list.entryMarked(item)
        }
    }

    Column {
        id: column
        width: parent.width
        spacing: 1

        Repeater {
            model: list.pages
            delegate: Column {
                id: slot
                required property var modelData
                width: column.width

                NavEntry {
                    id: entry
                    objectName: "nav_" + slot.modelData.id
                    width: parent.width
                    iconName: list.icons ? slot.modelData.icon : ""
                    text: slot.modelData.title
                    marked: list.currentId === slot.modelData.id
                    onMarkedChanged: if (marked) selection.moveTo(entry)
                    Component.onCompleted: if (marked) selection.moveTo(entry)
                    onActiveFocusChanged: if (activeFocus) list.entryFocused(entry)
                    onActivated: list.activated(slot.modelData.id)
                    onStepped: forward => list._step(entry, forward)
                }
                Item { visible: list.gapAfter === slot.modelData.id; width: 1; height: Theme.space4 }
            }
        }
    }
}
