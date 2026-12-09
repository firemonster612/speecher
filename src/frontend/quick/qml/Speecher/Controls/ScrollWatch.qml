import QtQuick

// Says scrolled() when the person scrolls a view item lies in while
// active, as that view's WheelScroll says: each Flickable holding item that
// scrolls (one with a WheelScroll, not a list that only lays out rows, such
// as a RowList), found as active turns on. The page moving by itself, as a
// list's header changes height or the page brings a row into view, scrolls
// nobody. A menu or tip opened from item belongs to it, and goes when the
// person scrolls it away.
//   ScrollWatch { item: popup.parent; active: popup.visible; onScrolled: popup.close() }
QtObject {
    id: watch

    property Item item
    property bool active: false
    signal scrolled()

    property var _scrolls: []
    function _watch() {
        for (const scroll of _scrolls)
            if (scroll) scroll.scrolled.disconnect(watch.scrolled)
        _scrolls = []
        for (let up = active ? item : null; up; up = up.parent) {
            const scroll = up instanceof Flickable ? Array.from(up.children).find(child => child instanceof WheelScroll) : null
            if (scroll) _scrolls.push(scroll)
        }
        for (const scroll of _scrolls) scroll.scrolled.connect(watch.scrolled)
    }
    onActiveChanged: _watch()
    onItemChanged: _watch()
    Component.onCompleted: _watch()
}
