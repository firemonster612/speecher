pragma ComponentBehavior: Bound
import QtQuick
import Speecher.Theme
import Speecher.Controls
import Speecher.Backend
import Speecher.Wording
import Speecher.App
import "history"
import "history/HistoryWords.js" as T

// Everything History kept, newest first, under Home: a search with filters,
// then a card of entries a day. A dictation opens in place; a file or a
// Recording opens in EntryReader, in the list's place ("recording:<id>"
// opens one from a link); a Recording still running opens Meetings. "historyKind:<kind>" opens it
// filtered to a kind. Clear… deletes a span of dictations and files, as
// Privacy & data's Clear history does. With nothing to list it says why:
// History keeps nothing or only stats, nothing kept yet, or nothing
// matches. Search's "Search History for …" opens it with those words
// searched.
Page {
    id: page
    title: Schema.page("history").title
    subtitle: Schema.page("history").subtitle

    readonly property var t: T.text
    readonly property string keeps: Settings.values.historyKeeps ?? "stats"
    // Where What Speecher keeps is set, wherever its row lives.
    function openPrivacy() { Navigation.follow(Schema.row("historyKeeps").page, "historyKeeps") }
    // Entries with words to list, whatever the query.
    readonly property bool listing: History.kept > 0
    readonly property bool narrowed: search.text.length > 0 || filters.active
    // The entry open, one at a time; 0 for none.
    property real openId: 0
    property bool askKeepText: false
    // The last delete's Undo, while it can still be undone.
    property int lastUndo: -1
    // The file or Recording open in the reader, 0 for none, and the line it
    // opened at.
    property real readingId: 0
    property real readAt: -1
    // The entry at the top of the view when the reader opened, and its
    // place then, to come back to; -1 while the top of the page showed. The
    // entry may have moved meanwhile, or gone, leaving its place.
    property int _readFrom: -1
    property real _readFromId: 0
    // Whether the list shows, set once the reader's place is kept.
    property bool _listShown: true
    onReadingIdChanged: {
        if (readingId) {
            if (_listShown) {
                _readFrom = list.indexAt(list.width / 2, list.contentY + 1)
                const top = list.itemAtIndex(_readFrom) as HistoryListRow
                _readFromId = top ? top.entry.id : 0
                _listShown = false
            }
            return
        }
        _listShown = true
        if (_readFrom >= 0) {
            Qt.callLater(() => {
                const moved = History.results.indexOf(page._readFromId)
                const at = moved >= 0 ? moved : Math.min(page._readFrom, History.results.count - 1)
                if (at >= 0) page.list.positionViewAtIndex(at, ListView.Beginning)
            })
        }
    }

    // entry: the one listed, or else History.entry(id) reads it.
    function read(id, atMs, entry) {
        if ((entry || History.entry(id)).live) {
            Navigation.follow("meetings", "recordingControl")
            return
        }
        readAt = atMs
        readingId = id
    }
    // entry: the one listed, or else History.entry(id) reads it.
    function remove(id, entry) {
        if (openId === id) openId = 0
        entry = entry || History.entry(id)
        // A Recording asks first, in its reader, as it may take its files. One
        // still running opens Meetings instead.
        if (entry.kind === "recording") {
            read(id, -1, entry)
            if (readingId === id) (readerSlot.item as EntryReader).askDelete = true
            return
        }
        const token = History.remove(id)
        if (token < 0) return
        lastUndo = token
        if (readingId === id) readingId = 0
        // A file's audio and saved transcript stay where they are.
        Toaster.show(entry.kind === "file" ? T.fileDeleted(entry) : Words.deleted(T.shortened(entry.text || "")),
                     { icon: "trash-2", actionText: Words.undo, action: () => page.undo() })
    }
    function undo() {
        if (lastUndo >= 0 && History.undo(lastUndo)) lastUndo = -1
    }
    // Focuses the row step from index.
    function stepFocus(index, step) {
        const to = index + step
        if (to < 0 || to >= History.results.count) return
        const next = page.rowAt(to) as HistoryListRow
        if (next) {
            next.row.rowItem.forceActiveFocus()
            page.reveal(next.row)
        }
    }
    function clearSearch() {
        search.clear()
        filters.reset()
    }

    // A link lands here as "recording:<id>", which opens that recording's
    // reader, as "historyKind:<kind>", which shows that kind alone, or as
    // "historyFind:<words>" from the search palette, which types them into
    // the search.
    function _land(rowId) {
        if (rowId.startsWith("recording:")) {
            read(Number(rowId.slice("recording:".length)), -1)
        } else if (rowId.startsWith("historyKind:")) {
            readingId = 0
            search.clear()
            filters.reset()
            filters.kind = rowId.slice("historyKind:".length)
            Navigation.pendingRow = ""
        } else if (rowId.startsWith("historyFind:")) {
            readingId = 0
            search.text = rowId.slice("historyFind:".length)
            filters.reset()
            Navigation.pendingRow = ""
            search.forceActiveFocus()
        }
    }
    onOpened: {
        _land(Navigation.pendingRow)
        if (listing && !readingId && !search.activeFocus) search.forceActiveFocus()
    }
    Connections { target: page.showing ? Navigation : null; function onPendingRowChanged() { page._land(Navigation.pendingRow) } }
    // Fetches the next page as the end comes into view.
    Connections {
        target: page.flickable
        function onContentYChanged() {
            const flick = page.flickable
            if (flick.contentY - flick.originY + flick.height > flick.contentHeight - 600) History.fetchMore()
        }
    }
    Binding {
        target: History
        property: "query"
        value: ({ text: search.text, kind: filters.kind, app: filters.app, profile: filters.profile, when: filters.when })
    }
    findField: readingId ? (readerSlot.item as EntryReader)?.findField ?? null : listing ? search : null
    Shortcut { sequences: ["/"]; enabled: page.listing && !page.readingId && Navigation.dialogPage === ""; onActivated: search.forceActiveFocus() }
    Shortcut { sequences: [StandardKey.Undo]; enabled: page.lastUndo >= 0 && Navigation.dialogPage === ""; onActivated: page.undo() }

    // The results, newest first, each day's on a card. Only the rows near
    // the view are built, so a long History scrolls as a short one does.
    // While the reader shows, in the list's place, there are none.
    listModel: _listShown ? History.results : null
    listSection: "day"
    listDelegate: HistoryListRow {
        width: page.list.width
        columnWidth: page.columnWidth
        open: page.openId === entry.id
        onToggled: page.openId = open ? 0 : entry.id
        onReadRequested: atMs => page.read(entry.id, atMs, entry)
        onDeleteRequested: page.remove(entry.id, entry)
        onStepFocus: step => page.stepFocus(index, step)
    }

    headerActions: MenuButton {
        objectName: "historyClear"
        label: page.t.clear
        leadingIcon: "trash-2"
        items: page.t.clearRanges
        onPicked: id => { if (!clearConfirm.ask(id)) confirm(page.t.nothingToClear) }
    }

    Switcher {
        width: parent.width
        currentIndex: page.readingId > 0 ? 1 : 0

        Column {
            spacing: Theme.sectionGap
            // What History keeps, and where that is set.
            Flow {
                width: parent.width
                spacing: Theme.space2
                Txt { text: T.keeping(page.keeps, Number(Settings.values.historyTextDays), Number(Settings.values.historyAudioDays)); tone: "secondary" }
                TextLink { text: page.t.settings; onActivated: page.openPrivacy() }
            }

            ClearConfirm { id: clearConfirm; ruled: false; inset: 0 }

            Reveal {
                open: page.listing
                Column {
                    id: finding
                    width: parent.width
                    spacing: Theme.space3
                    SearchLanding { rowIds: ["historyList"]; target: finding; onLanded: search.forceActiveFocus() }
                    SearchField {
                        id: search
                        objectName: "historySearch"
                        width: parent.width
                        placeholderText: page.t.search
                        clearText: page.t.clearSearch
                        Keys.onEscapePressed: event => {
                            if (search.text.length) search.clear()
                            else if (filters.active) filters.reset()
                            else page.forceActiveFocus()
                        }
                        Keys.onDownPressed: page.stepFocus(-1, 1)
                        // The search keeps the focus History opened with
                        // while the wheel takes it out of view, where a /
                        // the person presses for it would only be typed.
                        Keys.onPressed: event => {
                            const at = search.mapToItem(page, 0, 0).y
                            if (event.text === "/" && (at < 0 || at + search.height > page.height)) {
                                page.reveal(search)
                                event.accepted = true
                            }
                        }
                    }
                    HistoryFilters { id: filters; width: parent.width }
                    Txt {
                        visible: page.narrowed
                        text: T.matches(History.matches)
                        variant: "small"
                        tone: "secondary"
                    }
                }
            }

            // Nothing to list, and why.
            Reveal {
                open: !page.listing
                Column {
                    width: parent.width
                    spacing: Theme.space3
                    EmptyState {
                        width: parent.width
                        iconName: "history"
                        title: page.keeps === "nothing" ? page.t.offTitle : page.keeps === "stats" ? page.t.statsTitle : page.t.emptyTitle
                        text: page.keeps === "nothing" ? page.t.offText : page.keeps === "stats" ? page.t.statsText : page.t.emptyText
                        Button {
                            visible: page.keeps === "nothing"
                            text: page.t.settings
                            size: "small"
                            onClicked: page.openPrivacy()
                        }
                        Button {
                            visible: page.keeps === "stats"
                            text: page.t.keepText
                            size: "small"
                            onClicked: page.askKeepText = true
                        }
                    }
                    InlineConfirm {
                        open: page.askKeepText
                        ruled: false
                        text: page.t.keepTextQuestion
                        detail: T.keepTextDetail(Number(Settings.values.historyTextDays))
                        confirmText: page.t.keepTextConfirm
                        confirmIcon: "check"
                        variant: "primary"
                        cancelText: Words.cancel
                        onCancelled: page.askKeepText = false
                        onConfirmed: {
                            Settings.set("historyKeeps", "text")
                            page.askKeepText = false
                        }
                    }
                }
            }
            Reveal {
                open: page.listing && History.results.count === 0 && !History.searching
                EmptyState {
                    width: parent.width
                    iconName: "search"
                    title: T.noMatch(search.text)
                    Button { visible: page.narrowed; text: page.t.clearFilters; size: "small"; onClicked: page.clearSearch() }
                }
            }
        }

        Deferred {
            id: readerSlot
            when: page.readingId > 0
            sourceComponent: EntryReader {
                objectName: "entryReader"
                entryId: page.readingId
                startAt: page.readAt
                find: search.text
                onClosed: page.readingId = 0
                onDeleteRequested: page.remove(page.readingId)
            }
        }
    }
}
