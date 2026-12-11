pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Templates as T
import Speecher.Theme

// A scrolling page: the title and a line of explanation, then sections of
// grouped rows. A page with no title brings its own heading. A page a link
// opened has the way back above its title while backText says where to
// (backPicked). A page in a dialog whose header names it (inDialog) leaves
// out its title and the way back, and starts with its line of explanation.
// Main builds each sidebar page once and keeps it: while another page shows,
// it puts the page away, out of the window, as the person left it. showing
// says whether the person has the page open; a page nothing puts away, as in
// the Settings dialog, shows from when it is built. Component.onCompleted
// only sets a page up: what a page, or a part inside it, does because the
// person opened it, such as landing on Navigation.pendingRow, goes in
// onOpened, which comes each time the page shows, and the reverse in
// onPutAway, which comes as it starts to go.
// What lies over the page rather than scrolling with it, such as a
// SidePanel, goes in overlay. A long page names its sections in jumps
// ([{ label, target }]): a JumpBar under its heading links to each, lights
// the one in view, and stays at the top once the page scrolls past it.
//
// A page with more rows than it should build at once, such as History,
// lists them under its content through listModel and listDelegate: the
// page then scrolls as a ListView (list), its content the list's header,
// and builds only the rows near the view. The list places a row at its left
// edge, so a row spans the list and centres its content, columnWidth wide,
// to line up with the page's. A row declares its index, as
// `required property int index`. The list keeps a row that scrolled away to
// show another later: a row sets itself aside with Reuse.pooled on
// ListView.onPooled, and resets what it holds with Reuse.reused on
// ListView.onReused. Tab goes through the rows in the order shown, from the
// content above them to what lies under them.
// The row with keyboard focus stays as it is: the list makes it current,
// which focuses it, so a row is a FocusScope, giving focus back to the
// control in it that had it. Given a KeyedRows, the list keeps its place as
// entries change, and moves the rows it has built as a RowList does.
// What goes under the rows, such as a section after a long list, goes in
// afterList: right under the last row, columnWidth wide. Without a
// listModel the page scrolls as a Flickable, afterList following its
// content: a ListView with no model goes back to its top whenever it lays
// out again.
Item {
    id: page

    property string title
    property string subtitle
    property bool inDialog: false
    property string backText
    signal backPicked()
    property bool showing: true
    signal opened()
    signal putAway()
    onShowingChanged: showing ? opened() : putAway()
    // The page's own search field while it shows one, or null: Ctrl+F puts
    // the cursor there, and opens the search palette without one.
    property Item findField: null
    // Kept while the link folds away, so its words don't vanish first.
    property string _shownBack
    onBackTextChanged: if (backText.length) _shownBack = backText
    default property alias content: body.data
    property alias overlay: overlayLayer.data
    property alias headerActions: actions.data
    property alias afterList: tail.data
    // Whether the page lists rows now, and so scrolls as its list.
    readonly property bool showsList: !!listDelegate && !!listModel
    readonly property Flickable flickable: showsList ? listView : plain
    readonly property alias list: listView
    property alias listModel: listView.model
    property alias listDelegate: listView.delegate
    // The model role whose changes start a section, which a row reads
    // through ListView.section, previousSection and nextSection.
    property string listSection
    readonly property alias columnWidth: column.width
    property var jumps: []

    // How far below the top of the view reveal() puts an item, and so where
    // the jump bar's sections light.
    readonly property int _revealGap: 90

    // Scrolls so item sits near the top of the view, for search jumps and
    // the jump bar. On the way it follows the item as the page still places
    // its content, as one just opened does. The jump bar then lights where
    // it lands, not a link pressed before.
    function reveal(item) {
        _jumped = -1
        _placeEndOf(item)
        _revealed = item
        _revealFrom = flickable.contentY
        // Under reduced motion the page jumps there.
        if (Theme.movement === 0) flickable.contentY = _revealTo()
        else scrollTo.restart()
    }
    // A list lays out its header above its first row and its footer under
    // its last only while it has built that row; far from it, the list
    // leaves them where its estimate of the rows between put them, which
    // moves as it builds others, and the place an item there maps to may
    // hold no rows at all. So an item in the header or footer is brought
    // near by placing the list at that end first.
    function _placeEndOf(item) {
        if (!showsList) return
        if (_within(item, listView.headerItem) && !listView.itemAtIndex(0)) listView.positionViewAtBeginning()
        else if (_within(item, listView.footerItem) && !listView.itemAtIndex(listView.count - 1)) listView.positionViewAtEnd()
    }
    property Item _revealed: null
    property real _revealFrom
    // How far the scroll has come from _revealFrom to the item, 0 to 1.
    property real _revealDone
    function _revealTo() {
        const flick = flickable
        const p = _revealed.mapToItem(flick.contentItem, 0, 0)
        return Math.max(flick.originY, Math.min(p.y - _revealGap, flick.originY + flick.contentHeight - flick.height))
    }
    on_RevealDoneChanged: if (_revealed) flickable.contentY = _revealFrom + (_revealTo() - _revealFrom) * _revealDone
    Ease { id: scrollTo; objectName: "revealScroll"; target: page; property: "_revealDone"; from: 0; to: 1; duration: Theme.page; curve: Theme.easeInOut }

    // The section in view: the last whose top has reached where reveal()
    // puts it, or the last of all once the page can scroll no further. One
    // pressed stays lit while the page scrolls to it and until the person
    // scrolls on, as a short section at the end may not reach that far.
    readonly property int _inView: {
        const flick = flickable
        if (_jumped >= 0) return _jumped
        if (flick.contentY >= flick.originY + flick.contentHeight - flick.height - 1) return jumps.length - 1
        let lit = 0
        jumps.forEach((j, i) => { if (j.target.mapToItem(page, 0, 0).y < _revealGap + 1) lit = i })
        return lit
    }
    property int _jumped: -1
    function _jumpTo(i) {
        reveal(jumps[i].target)
        _jumped = i
    }
    // The person scrolling on, as the page's WheelScroll says, unlights it.
    // The page moving as it lays out again, its content above changing
    // height or its end moving up as the window grows, scrolls nobody.

    // The page's content, which the Flickable holds, or the list's header.
    Item {
        id: lead
        width: page.width
        height: column.implicitHeight + column.y

        Column {
            id: column
            width: Math.min(Theme.contentMaxWidth, page.width - Theme.pageInset * 2)
            x: (parent.width - width) / 2
            y: page.inDialog ? Theme.space1 : 28
            spacing: Theme.sectionGap

            Item {
                visible: page.inDialog ? page.subtitle.length > 0 || actions.children.length > 0 : page.title.length > 0
                width: parent.width
                height: Math.max(headText.implicitHeight, actions.childrenRect.height)
                Column {
                    id: headText
                    width: parent.width - actions.childrenRect.width - 16
                    spacing: 4
                    Reveal {
                        open: page.backText.length > 0 && !page.inDialog
                        TextLink {
                            objectName: "backLink"
                            text: page._shownBack
                            iconName: "arrow-left"
                            onActivated: page.backPicked()
                        }
                        Item { width: 1; height: Theme.space2 }
                    }
                    Txt { visible: !page.inDialog; text: page.title; variant: "display" }
                    Txt {
                        visible: page.subtitle.length > 0
                        text: page.subtitle
                        tone: "secondary"
                        width: Math.min(parent.width, 680)
                        wrapMode: Text.WordWrap
                    }
                }
                Row {
                    id: actions
                    anchors.right: parent.right
                    anchors.top: parent.top
                    anchors.topMargin: 2
                    spacing: 8
                }
            }

            Column {
                id: body
                width: parent.width
                spacing: Theme.sectionGap
                // Where the jump bar sits until the page scrolls it up to
                // the top.
                Item {
                    id: jumpPlace
                    visible: page.jumps.length > 0
                    width: parent.width
                    height: jumpBar.implicitHeight
                }
            }
        }
    }

    // afterList's content, which _placeContent puts under the rows, or
    // under the content when there is no list.
    Column {
        id: tail
        x: parent === column ? 0 : (page.width - width) / 2
        width: column.width
    }

    Flickable {
        id: plain
        visible: !page.showsList
        anchors.fill: parent
        contentWidth: width
        contentHeight: lead.height + 44
        objectName: visible ? "pageScroll" : ""
        boundsBehavior: Flickable.StopAtBounds
        // A mouse drags nothing on a desktop; touch still does.
        acceptedButtons: Qt.NoButton
        WheelScroll { onScrolled: page._jumped = -1 }
        clip: true
        T.ScrollBar.vertical: ScrollBar { id: plainBar }
    }

    ListView {
        id: listView
        visible: page.showsList
        anchors.fill: parent
        objectName: visible ? "pageScroll" : ""
        boundsBehavior: Flickable.StopAtBounds
        acceptedButtons: Qt.NoButton
        WheelScroll { onScrolled: page._jumped = -1 }
        clip: true
        T.ScrollBar.vertical: ScrollBar { id: listBar }
        // Up and Down belong to the page's controls, not the list.
        keyNavigationEnabled: false
        currentIndex: -1
        // The current row is kept built, never scrolled to: a range that
        // covers every place keeps the list where it is as that row moves.
        highlightRangeMode: ListView.ApplyRange
        preferredHighlightBegin: -1e9
        preferredHighlightEnd: 1e9
        // A view's height of rows built past each edge.
        cacheBuffer: Math.max(0, height)
        // Making a row costs more than a frame has.
        reuseItems: true
        section.property: page.listSection
        header: Item { width: lead.width }
        footer: Item { width: lead.width; height: tail.implicitHeight + 44 }
        // A KeyedRows moves the rows built as entries come, go and move.
        // The rows the page opens with, and the rows a KeyedRows lists
        // afresh, are simply there: without motion until the list has laid
        // them out, in the frame after.
        readonly property bool _keyed: model instanceof KeyedRows
        readonly property bool _moves: _keyed && !_restarting
        property bool _restarting: false
        RowMotion { id: rowMotion; ready: listSettle.done }
        Settle { id: listSettle }
        add: _moves ? rowMotion.add : null
        remove: _moves ? rowMotion.remove : null
        displaced: _moves ? rowMotion.displaced : null
        move: _moves ? rowMotion.move : null
        moveDisplaced: _moves ? rowMotion.moveDisplaced : null
    }
    Connections {
        target: listView._keyed ? listView.model : null
        function onRestarted() { listView._restarting = true }
    }
    Connections {
        target: listView._restarting ? page.Window.window : null
        function onAfterAnimating() { listView._restarting = false }
    }
    // The row holding keyboard focus, on itself or on any control in it, is
    // the list's current row, which the list keeps built while it scrolls
    // away rather than reuse it for another entry, where a key would act on
    // that entry. Focus also moves while the list lays out, as when it
    // removes its current row, and Qt 6.11's ListView crashes if its current
    // row changes then, so the row is made current once the list is done.
    // Focus can also land on a row the list does not hold: Tab reaches one
    // built ahead, and a menu gives focus back to the row it deleted, whose
    // index is -1. The list makes that index current, and focus goes to the
    // row it holds there, or to the current row, or else to the list. What
    // focus moves to in the list, as by Tab, comes into view; focus that only
    // comes back to it, as when a popup closes or the window is active
    // again, leaves the list where the person scrolled it.
    Connections {
        target: page.showsList ? page.Window.window : null
        function onActiveFocusItemChanged() { Qt.callLater(page._keepFocusedRow) }
    }
    property Item _lastFocused: null
    function _keepFocusedRow() {
        const focused = page.Window.activeFocusItem
        const moved = _inList(focused) && focused !== _lastFocused
        if (moved) _lastFocused = focused
        const row = _focusedRow()
        if (row) {
            if (row.index >= 0 && row.index < listView.count) listView.currentIndex = row.index
            const current = listView.currentItem
            if (current !== row) {
                if (current) current.forceActiveFocus()
                else row.focus = false
                return
            }
        }
        // reveal() already scrolls there.
        if (moved && !scrollTo.running) {
            // ListView only estimates a current row's position outside the cache.
            if (row) rowAt(row.index)
            _bringIntoView(focused)
        }
    }
    function _inList(item) { return _within(item, listView.contentItem) }
    // Scrolls the list the least that shows item whole, or its top when
    // it is taller than the view.
    function _bringIntoView(item) {
        _placeEndOf(item)
        const top = item.mapToItem(listView.contentItem, 0, 0).y
        let to = listView.contentY
        if (top + item.height > to + listView.height) to = top + item.height - listView.height
        if (top < to) to = top
        listView.contentY = to
    }
    // The row holding focus, or null, and the index of the entry it shows
    // while the list holds it for that entry, or -1.
    function _focusedRow() { return _rowOf(page.Window.activeFocusItem) }
    // The row item is in, or null outside the rows, as in the page's content
    // above them.
    function _rowOf(item) {
        for (; item; item = item.parent)
            if (item.parent === listView.contentItem)
                return item === listView.headerItem || item === listView.footerItem ? null : item
        return null
    }
    function _focusedIndex() {
        const row = _focusedRow()
        return row && (row === listView.currentItem || listView.itemAtIndex(row.index) === row) ? row.index : -1
    }
    // A row on its way out, such as one deleted by its own button, gives up
    // focus and stops being current first: Qt 6.11's ListView drops its
    // current row at once, with no remove transition, and keeps a removed
    // row to reuse, where it would hold the focus for another entry. The
    // list then holds the focus.
    Connections {
        target: listView._keyed ? listView.model : null
        function onRowsAboutToBeRemoved(parent, first, last) {
            const focused = page._focusedIndex()
            if (focused >= first && focused <= last) page._focusedRow().focus = false
            if (listView.currentIndex >= first && listView.currentIndex <= last) listView.currentIndex = -1
        }
    }
    // Rows that go with the one at the top of the view, as when History
    // clears its newest entries while scrolled far, leave the row after
    // them at the top: the list alone puts it wherever the rows it had
    // built happened to reach. The list hears of the removal after the
    // page does, so the page places the row once the list has it.
    property int _topGone: -1
    function _placeTopGone() {
        const index = _topGone
        _topGone = -1
        listView.forceLayout()
        if (index < listView.count) listView.positionViewAtIndex(index, ListView.Beginning)
    }
    Connections {
        target: page.showsList ? listView.model : null
        function onRowsAboutToBeRemoved(parent, first, last) {
            // The replacement can reuse the same control that opened a menu.
            const remembered = page._rowOf(page._lastFocused)
            if (remembered && remembered.index >= first && remembered.index <= last) page._lastFocused = null
            const top = listView.indexAt(listView.width / 2, listView.contentY + 1)
            if (page._topGone < 0 && top >= first && top <= last) {
                page._topGone = first
                Qt.callLater(page._placeTopGone)
            }
        }
    }
    // A list given other entries, as by a new search, takes focus off its
    // rows rather than leave it on whatever entry now sits where it was, and
    // forgets the row that last had focus, which the list may reuse for
    // another entry. It remembers a control above the rows, such as
    // History's search, so focus coming back there, as when a dialog
    // closes, leaves the list where it is.
    Connections {
        target: page.showsList ? listView.model : null
        function onModelAboutToBeReset() {
            if (page._rowOf(page._lastFocused)) page._lastFocused = null
            const row = page._focusedRow()
            if (!row) return
            row.focus = false
            listView.currentIndex = -1
        }
    }
    // Tab goes through the list in the order it stacks what it built.
    ShownOrder { list: page.showsList ? listView : null }
    // The row at index, built first when the list has not, as when the
    // wheel took the view far from it: the list scrolls the least that
    // shows it.
    function rowAt(index) {
        if (!listView.itemAtIndex(index)) listView.positionViewAtIndex(index, ListView.Contain)
        return listView.itemAtIndex(index)
    }
    // Tab past a row's last control goes to the row after it, and Shift+Tab
    // before its first to the row before, by index: the list builds only
    // the rows near the view, so the focus chain alone skips those between
    // once the wheel has taken the view away from the focused row.
    Shortcut {
        sequences: ["Tab"]
        enabled: page._tabLeavesRow(page.Window.activeFocusItem, true)
        onActivated: page._focusRow(page._focusedRow().index + 1, true)
    }
    Shortcut {
        sequences: ["Backtab", "Shift+Tab", "Shift+Backtab"]
        enabled: page._tabLeavesRow(page.Window.activeFocusItem, false)
        onActivated: page._focusRow(page._focusedRow().index - 1, false)
    }
    function _tabLeavesRow(focused, forward) {
        const row = showsList ? _focusedRow() : null
        const to = row && row.index >= 0 ? row.index + (forward ? 1 : -1) : -1
        return to >= 0 && to < listView.count && !_within(focused.nextItemInFocusChain(forward), row)
    }
    // Focuses the row's first control, or its last.
    function _focusRow(index, first) {
        const row = rowAt(index)
        let control = row ? row.nextItemInFocusChain(true) : null
        if (!_within(control, row)) return
        for (let next = control; !first && _within(next, row); next = next.nextItemInFocusChain(true)) control = next
        control.forceActiveFocus(first ? Qt.TabFocusReason : Qt.BacktabFocusReason)
    }
    function _within(item, ancestor) {
        for (; item; item = item.parent)
            if (item === ancestor) return true
        return false
    }
    // Over the page and its scroll bar, so what lies here stays put while
    // the page scrolls under it.
    Item {
        id: overlayLayer
        anchors.fill: parent
        z: 1

        PointerShield {
            id: jumpStrip
            visible: page.jumps.length > 0
            // The bar's place in the view: the content scrolls up from the
            // flickable's origin.
            readonly property real placeY: column.y + body.y + jumpPlace.y - (page.flickable.contentY - page.flickable.originY)
            readonly property bool pinned: placeY - Theme.space2 < 0
            y: Math.max(0, placeY - Theme.space2)
            // The page still scrolls under the pointer, and its scroll bar
            // stays free beside the strip.
            width: page.width - (page.showsList ? listBar : plainBar).width
            takesWheel: false
            height: jumpBar.implicitHeight + Theme.space2 * 2
            color: Theme.sheet
            JumpBar {
                id: jumpBar
                // Named only on a page with sections to jump to, as a
                // page's scroller is named only while it shows.
                objectName: page.jumps.length ? "jumpBar" : ""
                x: column.x
                y: Theme.space2
                labels: page.jumps.map(j => j.label)
                currentIndex: page._inView
                onPicked: i => page._jumpTo(i)
            }
            Rectangle {
                anchors.bottom: parent.bottom
                width: parent.width
                height: 1
                color: Theme.rule
                opacity: jumpStrip.pinned ? 1 : 0
                Behavior on opacity { Ease { duration: Theme.fast } }
            }
        }
    }

    // The content goes to whichever scrolls the page.
    function _placeContent() {
        if (!showsList) {
            lead.parent = plain.contentItem
            tail.parent = column
            return
        }
        // The list makes its header and footer as it completes, which can
        // be after the page.
        if (!listView.headerItem || !listView.footerItem) {
            Qt.callLater(_placeContent)
            return
        }
        listView.headerItem.height = lead.height
        lead.parent = listView.headerItem
        tail.parent = listView.footerItem
    }
    Component.onCompleted: {
        _placeContent()
        if (showing) opened()
    }
    onShowsListChanged: _placeContent()
    // A list's header grows upward, moving what's above instead of the rows
    // below. Kept at the same distance from the top, the page grows as a
    // Flickable does: what's above stays put and what's below moves.
    Connections {
        target: page.showsList ? lead : null
        function onHeightChanged() {
            const shown = listView.contentY - listView.originY
            listView.headerItem.height = lead.height
            listView.forceLayout()
            listView.contentY = listView.originY + Math.max(0, Math.min(shown, listView.contentHeight - listView.height))
        }
    }
}
