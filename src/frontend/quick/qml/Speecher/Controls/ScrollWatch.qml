import QtQuick

// Says scrolled() when the person scrolls the page item lies in while
// active, as that page's WheelScroll says: the nearest Flickable holding
// item, found as active turns on. The page moving by itself, as a list's
// header changes height or the page brings a row into view, scrolls
// nobody. A menu or tip opened from item belongs to it, and goes when the
// person scrolls it away.
//   ScrollWatch { item: popup.parent; active: popup.visible; onScrolled: popup.close() }
QtObject {
    id: watch

    property Item item
    property bool active: false
    signal scrolled()

    property WheelScroll _scroll: null
    function _watch() {
        let page = active ? item : null
        while (page && !(page instanceof Flickable)) page = page.parent
        _scroll = page ? Array.from(page.children).find(child => child instanceof WheelScroll) ?? null : null
    }
    onActiveChanged: _watch()
    onItemChanged: _watch()
    Component.onCompleted: _watch()

    readonly property Connections _scrolls: Connections {
        target: watch._scroll
        function onScrolled() { watch.scrolled() }
    }
}
