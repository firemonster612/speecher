pragma ComponentBehavior: Bound
import QtCore
import QtQuick
import QtQuick.Dialogs
import Speecher.Theme
import Speecher.Controls
import Speecher.Backend
import Speecher.Wording
import Speecher.App
import "apps"
import "vocabulary"

// The Vocabulary as one list: spellings, replacements and Learned
// Corrections, with filters by kind and by what an entry is limited to, a
// search, and one editor for every kind. Below
// it, how Speecher learns corrections. A search for a kind's row lands
// on the list filtered to that kind; "vocab:<id>" opens an entry, and
// "vocabularyFor:profile/<id>" or "vocabularyFor:app/<id>" (from Writing
// profiles and Apps) shows the entries limited to it.
Page {
    id: page
    objectName: "vocabularyPage"
    title: Schema.page("vocabulary").title
    subtitle: Schema.page("vocabulary").subtitle

    readonly property var t: Schema.vocabulary.t
    // The kind on show (Schema.vocabulary.filters) and the limit, "" for any.
    property string filter: "all"
    property string limit: ""
    // The limit a link asked for, offered even before an entry has it.
    property string linkedLimit: ""
    readonly property string query: search.text.trim().toLowerCase()
    readonly property var shown: Library.vocabulary.filter(e => Schema.vocabulary.shows(filter, e)
        && Library.limitedTo(e, limit)
        && (!query || [e.term, e.replacement, e.context].some(s => s.toLowerCase().includes(query))))
    readonly property var limitChoices: Library.limitChoices(linkedLimit)
    readonly property var kindRows: ["vocabularyEntries", "bindingRules", "learnedCorrections", "vocabularyKeyTerm",
                                     "vocabularyContext", "vocabularyProfiles", "vocabularyLimit"]
    // Where a link or search may land: a limit, or one entry.
    readonly property var linkRows: Library.profiles.map(p => "vocabularyFor:profile/" + p.id)
        .concat(Apps.entries.map(a => "vocabularyFor:app/" + a.id))
        .concat(Library.vocabulary.map(e => "vocab:" + e.id))

    function clearFilters() {
        filter = "all"
        limit = ""
        search.text = ""
    }
    function add() {
        if (!editor.leave()) return _showEditor()
        picker.close()
        editor.startAdd()
    }
    function edit(entry) {
        if (editor.leave()) {
            picker.close()
            editor.startEdit(entry)
        }
        _showEditor()
    }
    // In the row of the entry it edits, listed again if a filter hides it
    // and built if the list has not.
    function _showEditor() {
        if (editor.entry && !shown.some(e => e.id === editor.entry.id)) clearFilters()
        const index = editor.entry ? shown.findIndex(e => e.id === editor.entry.id) : -1
        if (index >= 0) rowAt(index)
        bringIntoView(editing)
    }
    function _land(rowId) {
        if (rowId.startsWith("vocabularyFor:")) {
            linkedLimit = limit = rowId.slice("vocabularyFor:".length)
            filter = "all"
            search.text = ""
        } else if (rowId.startsWith("vocab:")) {
            const entry = Library.vocabulary.find(e => "vocab:" + e.id === rowId)
            if (!entry) return
            edit(entry)
        } else if (kindRows.includes(rowId)) {
            filter = Schema.vocabulary.filterFor(rowId) || "all"
            limit = ""
        }
    }
    // An empty state shows in the card's place of rows.
    readonly property bool _emptyShown: Library.vocabulary.length === 0 ? !editor.open : shown.length === 0
    onOpened: _land(Navigation.pendingRow)
    Connections { target: page.showing ? Navigation : null; function onPendingRowChanged() { page._land(Navigation.pendingRow) } }

    // Imports from a file the desktop's chooser picks: spellings from a CSV
    // file, or replacements and snippets from a JSON file. What came in
    // shows as a toast, as does why a file couldn't be read or parsed.
    FileDialog {
        id: importChooser
        title: Schema.vocabulary.t.importTitle
        currentFolder: StandardPaths.writableLocation(StandardPaths.HomeLocation)
        nameFilters: Schema.vocabulary.t.importFiles
        onAccepted: {
            const result = Library.importVocabulary(selectedFile)
            if (result.error)
                Toaster.show(Schema.vocabulary.importFailedText(result.error), { icon: "triangle-alert", tone: "negative" })
            else
                Toaster.show(Schema.vocabulary.importedText(result.added), { icon: "file-up" })
        }
    }

    // The one editor, for a new entry at the top of the card and for one
    // there in its row's place. The page holds it, so what is typed outlasts
    // a row the list sets aside.
    property Item _editedRow: null
    // Holds the editor while its entry's row is filtered out or far away.
    Item { id: parked; visible: false }
    // An entry gone while it is edited leaves what was typed as a new one.
    Connections {
        target: Library
        function onVocabularyChanged() {
            if (!editor.open || !editor.entry || Library.vocabulary.some(e => e.id === editor.entry.id)) return
            if (editor.changed) editor.entry = null
            else editor.open = false
        }
    }
    Column {
        id: editing
        parent: page._editedRow ?? (editor.open && editor.entry ? parked : addSlot)
        width: parent.width
        VocabularyEditor {
            id: editor
            objectName: "vocabularyEditor"
            onPickApp: { screen.closePicker(); picker.start() }
            onOpenChanged: if (!open) picker.close()
        }
        AppPicker {
            id: picker
            onStarted: page.bringIntoView(picker)
            onPicked: id => editor.addApp(id)
        }
    }

    Section {
        id: listSection
        // The card goes on in the list under it, a slice at a time.
        plain: true
        title: page.t.yourVocabulary
        caption: Library.spellings.length ? Library.keyTermsText : Schema.row("vocabularyEntries").help
        actions: [
            Button { text: page.t.import_; iconName: "file-up"; size: "small"; onClicked: if (!editor.leave()) page._showEditor(); else { editor.open = false; importChooser.open() } },
            Button { objectName: "vocabularyAdd"; text: page.t.add; iconName: "plus"; size: "small"; onClicked: page.add() }
        ]
        SearchLanding { rowIds: page.kindRows; target: listSection }
        SearchLanding { rowIds: page.linkRows; target: listSection; onLanded: rowId => { if (rowId.startsWith("vocab:")) page._showEditor() } }

        // The card's top: the editor and the filters. The rows and the
        // card's end follow in the page's list.
        CardSlice {
            first: true
            last: page.shown.length === 0 && !page._emptyShown
            // Where the editor lies unless the entry it edits has a row.
            Item {
                id: addSlot
                width: parent.width
                visible: editing.parent === addSlot
                height: visible ? editing.height : 0
            }

            // The filters, while there is anything to filter.
            Reveal {
                open: Library.vocabulary.length > 0
                // The search takes the rest of the line, or a line of its own
                // where too little is left.
                Flow {
                    id: filters
                    x: Theme.rowInset
                    width: parent.width - Theme.rowInset * 2
                    topPadding: Theme.space3
                    bottomPadding: Theme.space3
                    spacing: Theme.space3
                    SegmentedControl {
                        id: kinds
                        objectName: "vocabularyFilter"
                        options: Schema.vocabulary.filters.map(f => ({ id: f.id, label: f.label }))
                        currentId: page.filter
                        onActivated: id => page.filter = id
                    }
                    Select {
                        id: limits
                        objectName: "vocabularyLimitFilter"
                        visible: page.limitChoices.length > 0
                        options: [{ id: "", label: page.t.anyLimit }].concat(page.limitChoices)
                        currentId: page.limit
                        onChosen: id => page.limit = id
                    }
                    SearchField {
                        id: search
                        objectName: "vocabularySearch"
                        readonly property real rest: filters.width - kinds.width - (limits.visible ? limits.width + filters.spacing : 0) - filters.spacing
                        width: rest >= 180 ? rest : filters.width
                        clearText: Words.clear
                        placeholderText: page.t.search
                    }
                }
            }
        }
    }

    // Only the rows near the view are built, as a long Vocabulary would
    // otherwise build every row, each on its stretch of the card.
    listModel: KeyedRows {
        id: rows
        values: page.shown
        // A new filter, limit or search lists the rows afresh.
        scopeOf: () => [page.filter, page.limit, page.query].join("\n")
    }
    listDelegate: FocusScope {
        id: listed
        required property string key
        required property int index
        readonly property bool edited: editor.open && editor.entry?.id === key
        onEditedChanged: {
            if (edited) { page._editedRow = editSlot; return }
            // Asked first: leaving takes the form out of the row.
            const held = editor.keysHeld()
            _leave()
            if (!editor.open && held) row.takeFocus(editor.byKeys)
        }
        function _leave() { if (page._editedRow === editSlot) page._editedRow = null }
        Component.onDestruction: _leave()
        width: ListView.view.width
        height: slice.height
        ListView.onPooled: { _leave(); Reuse.pooled(listed) }
        ListView.onReused: {
            Reuse.reused(listed)
            if (edited) page._editedRow = editSlot
        }
        CardSlice {
            id: slice
            x: (listed.width - width) / 2
            width: page.columnWidth
            first: false
            last: listed.index === rows.count - 1
            Item {
                id: editSlot
                width: parent.width
                visible: editing.parent === editSlot
                height: visible ? editing.height : 0
            }
            VocabularyRow {
                id: row
                visible: !listed.edited
                entry: rows.entry(listed.key)
                // The filters sit above every row.
                first: false
                onEditRequested: page.edit(entry)
            }
        }
    }

    afterList: [
        // The card's end when no rows show, saying why.
        Reveal {
            open: page._emptyShown
            CardSlice {
                first: false
                last: true
                Column {
                    width: parent.width
                    Reveal {
                        open: Library.vocabulary.length === 0 && !editor.open
                        EmptyState { compact: true; title: page.t.noEntries; text: page.t.noEntriesHelp }
                    }
                    Reveal {
                        open: Library.vocabulary.length > 0 && page.shown.length === 0
                        EmptyState {
                            compact: true
                            title: page.limit && !page.query ? page.t.noLimited : page.t.noMatch
                            text: page.limit && !page.query ? page.t.noLimitedHelp : page.t.noMatchHelp
                        }
                    }
                }
            }
        },
        // Under the card, a section's gap away.
        Column {
            width: parent.width
            topPadding: Theme.sectionGap
            Section {
                title: Schema.row("correctionLearningControl").section
                caption: page.t.learningHelp
                actions: [
                    Button {
                        text: page.t.undoCorrection
                        iconName: "undo-2"
                        size: "small"
                        enabled: Library.vocabulary.some(e => e.learned)
                        onClicked: {
                            const newest = Library.vocabulary.filter(e => e.learned).sort((a, b) => b.learnedAtMs - a.learnedAtMs)[0]
                            const undo = Library.undoLastCorrection()
                            if (undo >= 0) Toaster.show(Words.deleted(newest.replacement || newest.term), { icon: "undo-2", actionText: Words.undo, action: () => Library.undo(undo) })
                        }
                    }
                ]
                AccessibilityNotice {
                    shown: Settings.values.correctionLearningControl === "accessibility"
                    what: Schema.pasting.accessibilityUses.learning
                }
                SchemaRow {
                    rowId: "correctionLearningControl"
                    readonly property bool unavailable: !System.hasScreenLearning && Settings.values.correctionLearningControl === "screen"
                    value: unavailable ? "off" : Settings.values.correctionLearningControl
                    note: unavailable ? page.t.screenUnavailable : Schema.valueHelp(spec, value)
                }
                ScreenLearningRows {
                    id: screen
                    onPickingApp: picker.close()
                }
            }
        }
    ]
}
