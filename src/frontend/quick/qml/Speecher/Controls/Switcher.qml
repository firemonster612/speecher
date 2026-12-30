import QtQuick

// Shows one of its children at a time, by currentIndex, at that child's
// height. Pair it with a SegmentedControl for tabs. width: implicitWidth
// sizes it to the current view, as for buttons that swap in a row.
Item {
    id: switcher

    property int currentIndex: 0
    default property alias views: holder.data
    readonly property Item current: holder.children.length > currentIndex ? holder.children[currentIndex] : null

    width: parent ? parent.width : implicitWidth
    implicitWidth: current ? current.implicitWidth : 0
    implicitHeight: current ? current.implicitHeight : 0
    height: implicitHeight

    Item {
        id: holder
        width: parent.width
        height: parent.height
    }
    Component.onCompleted: {
        for (let i = 0; i < holder.children.length; ++i) {
            const index = i
            const view = holder.children[i]
            view.width = Qt.binding(() => holder.width)
            view.visible = Qt.binding(() => index === currentIndex)
        }
    }
}
