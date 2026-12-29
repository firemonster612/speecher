pragma ComponentBehavior: Bound
import QtQuick
import Speecher.Theme
import Speecher.Controls
import Speecher.Backend
import Speecher.Wording
import Speecher.App
import "../apps"
import "WritingWords.js" as T

// Your apps on Writing: a find field, the person's Apps, each with the
// profile it writes with on its row, then those matched only by window
// title, which follow no one type, then the App Types folded into one row.
// Each row opens in place to its editor, one at a time; a type's editor also
// lists the apps Speecher puts in it that have nothing of their own. Add app
// opens the picker, Test shows what Speecher makes of the app you switch
// to, and New type adds an App Type.
Section {
    id: section

    // The page it is on, which says when the person opens it.
    required property Page page
    readonly property var t: Schema.apps.t
    // The App or App Type whose editor is open, by its landing id
    // ("appentry:<id>" or "apptype:<id>"); one at a time.
    property string openId: ""
    property bool typesOpen: false
    // The editor, picker, Test and New type form open one at a time.
    onOpenIdChanged: if (openId) { picker.close(); tester.close(); newType.open = false }
    function toggle(id) { if (_clear()) openId = openId === id ? "" : id }
    // Whether nothing typed here would be lost by opening something else; a
    // form with changes stays and says so.
    function _clear() {
        for (const list of [appRows, titledRows, typeRows]) {
            for (let i = 0; i < list.count; ++i) {
                const row = list.itemAtIndex(i) as AppRow
                if (row && row.open && !row.leave()) return false
            }
        }
        return newType.leave()
    }

    readonly property string query: find.text.trim().toLowerCase()
    function _found(name) { return !query || name.toLowerCase().includes(query) }
    function _row(isType, value) { return { id: (isType ? "apptype:" : "appentry:") + value.id, isType: isType, value: value } }
    // The App that is open stays, with what is typed in its editor.
    readonly property var _listed: Apps.entries.filter(e => _found(e.name) || openId === "appentry:" + e.id)
    readonly property var apps: _listed.filter(e => !e.titleOnly).map(e => _row(false, e))
    readonly property var titled: _listed.filter(e => e.titleOnly).map(e => _row(false, e))
    // A type is found by its name or by an app detected in it.
    readonly property var types: Apps.types.filter(o => _found(Library.appType(o.id).label) || detectedIn(o.id).some(a => _found(a.name)))
        .map(o => _row(true, o))
    readonly property bool nothingFound: query.length > 0 && !types.length && !Apps.entries.some(e => _found(e.name))
    // While finding, the types that match show without opening the fold.
    readonly property bool typesShown: typesOpen || (query.length > 0 && types.length > 0)

    function startType() {
        if (!_clear()) return
        openId = ""
        picker.close()
        tester.close()
        typeName.text = ""
        newType.show()
    }
    function _addApp() { if (_clear()) picker.start() }
    // The apps Speecher puts in type `id` that have nothing of their own:
    // installed ones, and those dictated into lately. Other apps lists only
    // the latter, not every app Speecher doesn't recognize.
    function detectedIn(id) {
        const other = id === "general"
        const recent = Apps.recent.filter(a => !a.entry && a.type === id && (other || !a.listedInstalled))
            .map(a => ({ name: a.name, icon: a.icon, ids: [a.appId] }))
        const installed = other ? [] : Apps.installed.filter(a => !a.entry && a.type === id)
            .map(a => ({ name: a.name, icon: a.icon, ids: a.ids }))
        return recent.concat(installed)
    }
    // Gives a listed app settings of its own and opens it, as picking it
    // with Add app does.
    function adopt(app) {
        const id = Apps.add(app).id
        if (id) Navigation.goToRow("writing", "appentry:" + id)
    }
    // A landing on an App or App Type shows its row, whatever the find
    // field holds; one on a type opens the fold first, so the row is there
    // to scroll to.
    function _prepare(rowId) {
        if (rowId.startsWith("apptype:") || rowId === "appTypes" || rowId === "otherAppsProfile") typesOpen = true
        if (rowId.startsWith("apptype:") || rowId.startsWith("appentry:")) find.text = ""
    }
    Connections {
        target: section.page.showing ? Navigation : null
        function onPendingRowChanged() { section._prepare(Navigation.pendingRow) }
    }
    Connections {
        target: section.page
        function onOpened() { section._prepare(Navigation.pendingRow); Apps.refresh() }
    }

    title: t.yourApps
    caption: Schema.row("apps").help
    actions: [
        Button {
            objectName: "testApp"
            text: section.t.test
            iconName: "scan-search"
            size: "small"
            variant: "ghost"
            onClicked: if (section._clear()) tester.start()
        },
        Button { objectName: "newAppType"; text: section.t.newType; iconName: "plus"; size: "small"; variant: "ghost"; onClicked: section.startType() },
        Button { objectName: "addApp"; text: section.t.addApp; iconName: "plus"; size: "small"; onClicked: section._addApp() }
    ]
    // The History row is in each editor; a search for it lands on the
    // list.
    SearchLanding { rowIds: ["apps", "appHistory"]; target: section }
    SearchLanding { rowIds: ["newAppType"]; target: section; onLanded: section.startType() }
    SearchLanding { rowIds: ["addApp"]; target: section; onLanded: section._addApp() }

    Item {
        // The picker has a search of its own.
        visible: !picker.open
        width: parent.width
        height: find.height + Theme.space3 * 2
        SearchField {
            id: find
            objectName: "appFind"
            x: Theme.rowInset
            y: Theme.space3
            width: Math.min(parent.width - Theme.rowInset * 2, Theme.fieldWidth)
            placeholderText: T.text.findApp
            clearText: Words.clear
        }
    }

    InlineForm {
        id: newType
        objectName: "newAppTypeForm"
        width: parent.width
        title: section.t.newType
        saveText: Words.save
        cancelText: Words.cancel
        canSave: typeName.text.trim().length > 0
        holds: typeName.text
        unsavedText: Words.saveOrCancelFirst
        onCancelled: open = false
        onSaved: {
            const added = Apps.addType(typeName.text)
            error = Schema.apps.typeRefusal(added.refusal)
            if (added.id) {
                open = false
                find.text = ""
                section.typesOpen = true
                section.openId = "apptype:" + added.id
            }
        }
        FormField {
            label: section.t.appName
            TextField { id: typeName; objectName: "newAppTypeName"; width: parent.width }
        }
    }
    AppTest {
        id: tester
        onOpenChanged: if (open) { section.openId = ""; picker.close(); newType.open = false }
    }
    AppPicker {
        id: picker
        onOpenChanged: if (open) { section.openId = ""; tester.close(); newType.open = false }
        onStarted: section.page.bringIntoView(picker)
        // Lands on the App as a search does, which opens it in view.
        onPicked: id => Navigation.goToRow("writing", "appentry:" + id)
    }

    // Nothing by that name: apps Speecher doesn't recognize write with
    // Other apps' profile.
    Reveal {
        open: section.nothingFound
        Item {
            width: parent.width
            height: Math.max(nothingText.implicitHeight, openOther.height) + Theme.space3 * 2
            Txt {
                id: nothingText
                x: Theme.rowInset
                width: parent.width - x - openOther.width - Theme.space4 - Theme.rowInset
                anchors.verticalCenter: parent.verticalCenter
                text: T.text.noAppFound(find.text.trim())
                variant: "small"
                tone: "secondary"
                wrapMode: Text.WordWrap
            }
            Button {
                id: openOther
                objectName: "openOtherApps"
                anchors.right: parent.right
                anchors.rightMargin: Theme.rowInset
                anchors.verticalCenter: parent.verticalCenter
                text: T.text.openOtherApps
                size: "small"
                onClicked: Navigation.goToRow("writing", "apptype:general")
            }
        }
    }

    RowList {
        id: appRows
        values: section.apps
        delegate: AppRow {
            required property string key
            readonly property var row: appRows.entry(key)
            width: ListView.view.width
            entry: row.value
            first: false
            open: section.openId === landingId
            onToggled: section.toggle(landingId)
        }
    }
    Reveal {
        open: section.titled.length > 0
        Column {
            width: parent.width
            Txt {
                x: Theme.rowInset
                width: parent.width - Theme.rowInset * 2
                topPadding: Theme.space4
                bottomPadding: Theme.space1
                text: section.t.byTitleGroup
                variant: "small"
                tone: "secondary"
            }
            RowList {
                id: titledRows
                values: section.titled
                delegate: AppRow {
                    required property string key
                    readonly property var row: titledRows.entry(key)
                    width: ListView.view.width
                    entry: row.value
                    open: section.openId === landingId
                    onToggled: section.toggle(landingId)
                }
            }
        }
    }

    // The App Types, folded into one row that names them.
    ListRow {
        id: typesFold
        objectName: "appTypesFold"
        readonly property var names: Apps.types.map(o => Library.appType(o.id).label)
        implicitHeight: Math.max(Theme.rowHeight, foldWords.implicitHeight + 22)
        clickable: true
        Accessible.name: foldTitle.text
        Accessible.description: foldDetail.text
        onClicked: section.typesOpen = !section.typesOpen
        SearchLanding { rowIds: ["appTypes"]; target: typesFold }
        SearchLanding { rowIds: ["otherAppsProfile"]; target: typesFold; onLanded: if (section.openId !== "apptype:general") section.toggle("apptype:general") }
        Icon {
            id: foldChevron
            anchors.verticalCenter: parent.verticalCenter
            name: "chevron-right"
            size: 16
            color: Theme.textSecondary
            rotation: section.typesShown ? 90 : 0
        }
        Column {
            id: foldWords
            x: foldChevron.width + Theme.space2
            width: parent.width - x
            anchors.verticalCenter: parent.verticalCenter
            spacing: 3
            Txt { id: foldTitle; text: Words.count(typesFold.names.length, "App Type", "App Types"); variant: "label" }
            Txt { id: foldDetail; width: parent.width; text: Words.list(typesFold.names); variant: "small"; tone: "secondary"; elide: Text.ElideRight }
        }
    }
    Reveal {
        open: section.typesShown
        RowList {
            id: typeRows
            values: section.types
            delegate: AppRow {
                required property string key
                readonly property var row: typeRows.entry(key)
                width: ListView.view.width
                entry: row.value
                isType: true
                detected: section.detectedIn(row.value.id)
                open: section.openId === landingId
                onToggled: section.toggle(landingId)
                onAdopted: app => section.adopt(app)
            }
        }
    }
}
