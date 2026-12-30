import QtQuick

// Content that shows while open and takes no room while not. Use it for
// anything that appears on demand (a form under a list, a confirm strip, a
// section that depends on another setting). sideways makes it as wide as its
// content, for a control in a row. Rows inside draw their divider unless the
// Reveal itself starts its card.
Item {
    id: reveal

    property bool open: false
    property bool sideways: false
    default property alias content: body.data

    width: sideways ? implicitWidth : parent ? parent.width : implicitWidth
    height: implicitHeight
    implicitWidth: open ? body.implicitWidth : 0
    implicitHeight: open ? body.implicitHeight : 0
    // Not by its size, which waits for a layout: Tab goes on to what just
    // opened at once.
    visible: open

    Column {
        id: body
        width: reveal.sideways ? implicitWidth : reveal.width

        // A row's first flag comes from its place in this column. This
        // stand-in takes first place when something sits above the Reveal,
        // so the first row inside still draws its divider. A Column skips
        // empty items, so it has a sliver of height.
        Item { width: 1; height: 0.001; visible: !reveal.sideways && reveal.Positioner.index > 0 }
    }
}
