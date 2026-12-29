import QtQuick
import Speecher.Theme
import Speecher.Controls
import Speecher.Backend

// Where a search jump to schema rows lands, for rows a page builds itself.
// Once its page shows it scrolls target into view and emits landed with
// the row it landed for, so the target can flash or open. SchemaRow has one
// already; give one to a custom row, Disclosure, card or section that stands
// for schema rows:
//   Disclosure { id: more; SearchLanding { rowIds: ["x"]; target: more; onLanded: more.highlight() } }
QtObject {
    id: landing

    required property var rowIds
    required property Item target
    signal landed(string rowId)

    // Scrolls the side panel the target is in, else its page.
    function _land() {
        // Another landing took it while this one waited.
        if (!rowIds.includes(Navigation.pendingRow)) return
        let p = target.parent
        while (p && !(p as SidePanel) && !(p as Page)) p = p.parent
        if (p as SidePanel) (p as SidePanel).reveal(target)
        else if (p) (p as Page).reveal(target)
        const rowId = Navigation.pendingRow
        Navigation.pendingRow = ""
        landed(rowId)
    }
    // Each step of a search jump is logged at info level, so a failure shows
    // which landing fired and whether its target was still there.
    function _log(step) {
        console.info("search landing", step, String(landing), "rows:", rowIds,
                     "pending:", Navigation.pendingRow, "target:", target ? String(target) : "gone")
    }
    // After the page has laid out. QML empties a landing it has
    // begun destroying, and its Timer can still fire then; such a landing has
    // no _land, so it only logs. Nothing runs on destruction: QML can run
    // that after emptying the landing too, when even reading _wait warns.
    readonly property Timer _wait: Timer {
        interval: 0
        onTriggered: {
            if (!landing._land) {
                console.info("search landing fired after QML emptied it; pending:", Navigation.pendingRow)
                return
            }
            landing._log("fires")
            landing._land()
        }
    }
    readonly property Connections _search: Connections {
        target: landing._showing ? Navigation : null
        function onPendingRowChanged() {
            if (!landing.rowIds.includes(Navigation.pendingRow)) return
            landing._log("waits again")
            landing._wait.restart()
        }
    }
    // The page the target is on, or null off a page, as in a fix sheet. A
    // landing waits only while its page shows: one made as its page is
    // built waits as Main shows it, and one made on a page showing, as in a
    // panel opened for its row, waits at once.
    property Page _page: null
    readonly property bool _showing: !_page || _page.showing
    // Reads the page itself: as it says opened, _showing may not have caught
    // up.
    function _waitIfPending() {
        if (_wait.running || (_page && !_page.showing) || !rowIds.includes(Navigation.pendingRow)) return
        _log("waits")
        _wait.restart()
    }
    readonly property Connections _visits: Connections {
        target: landing._page
        function onOpened() { landing._waitIfPending() }
        function onPutAway() { landing._wait.stop() }
    }
    Component.onCompleted: {
        let p = target
        while (p && !(p as Page)) p = p.parent
        _page = p as Page
        _waitIfPending()
    }
}
