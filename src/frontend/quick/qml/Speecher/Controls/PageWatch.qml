import QtQuick

// Says putAway() when Main starts to put away the page item lies on while
// active (Page.putAway), the page found as active turns on. A menu or sheet
// opened from item belongs to that page and goes as the page starts to
// leave: a popup whose page is already out of the window can't close, and
// would open again when the page came back.
//   PageWatch { item: popup.parent; active: popup.visible; onPutAway: popup.close() }
QtObject {
    id: watch

    property Item item
    property bool active: false
    signal putAway()

    property Page _page: null
    function _find() {
        let up = active ? item : null
        while (up && !(up instanceof Page)) up = up.parent
        _page = up as Page
    }
    onActiveChanged: _find()
    onItemChanged: _find()
    property Connections _heard: Connections {
        target: watch._page
        function onPutAway() { watch.putAway() }
    }
}
