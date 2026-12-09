import QtQuick

// Says scrolled() when the page item lies in scrolls while active: the
// nearest Flickable holding item, found as active turns on, moves its
// content more than a pixel from where it was then. A menu or tip opened
// from item belongs to it, and goes when the page carries item away.
//   ScrollWatch { item: popup.parent; active: popup.visible; onScrolled: popup.close() }
QtObject {
    id: watch

    property Item item
    property bool active: false
    signal scrolled()

    property Flickable _page: null
    property real _from: 0
    function _watch() {
        let page = active ? item : null
        while (page && !(page instanceof Flickable)) page = page.parent
        _page = page as Flickable
        if (_page) _from = _page.contentY
    }
    onActiveChanged: _watch()
    onItemChanged: _watch()
    Component.onCompleted: _watch()

    readonly property Connections _moves: Connections {
        target: watch._page
        function onContentYChanged() { if (Math.abs(watch._page.contentY - watch._from) > 1) watch.scrolled() }
    }
}
