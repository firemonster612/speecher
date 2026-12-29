pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Templates as T
import Speecher.Theme
import Speecher.Controls
import Speecher.Backend
import Speecher.Wording
import Speecher.App

// Add app: a search over the apps dictated into lately and the installed
// apps, in a list of its own height that scrolls, then, always in view
// under it, two ways to add one the lists miss: switching to it, and
// matching it by name or window title. Launchers of one program list as
// one. Picking an app that has an App already opens that one; picked
// carries the App's id either way. The picker is built the first time it
// opens, as the page that holds it hides it until then.
Reveal {
    id: picker

    signal picked(string id)
    // The search starts empty and takes focus.
    signal started()

    readonly property var t: Schema.apps.t
    // At most this many installed apps show; typing narrows the rest.
    readonly property int shownInstalled: 40
    // The tallest the lists get before they scroll.
    readonly property int listHeight: 340
    property bool matching: false
    property string matchKind: "name"

    function start() {
        Apps.refresh()
        matching = false
        Apps.cancelCapture()
        keys.remember()
        open = true
        started()
    }
    function close(byKeys = false) {
        Apps.cancelCapture()
        if (open) keys.giveBack(byKeys)
        open = false
    }
    FocusReturn { id: keys; scope: picker }
    function _choose(entry, app) {
        const id = entry || Apps.add(app).id
        if (id) { close(); picked(id) }
    }
    // What a listed app gets now, where that is not what any other app
    // gets, and the other launchers it is one app with.
    function _detail(app) {
        const also = app.also && app.also.length ? t.sameAppAs(app.also) : ""
        if (app.entry) return [t.hasSettings, also].filter(s => s).join(". ")
        const type = app.type !== "general" && app.type !== "unknown" ? Library.appType(app.type).one : ""
        const profile = app.profile !== Library.otherAppsProfile() ? Library.profileName(app.profile) + " profile" : ""
        return [[type, profile].filter(s => s).join(", "), also].filter(s => s).join(". ")
    }

    Keys.onEscapePressed: close(true)
    PageWatch { item: picker; active: picker.open; onPutAway: picker.close() }
    Connections {
        target: picker.open ? Apps : null
        function onCaptured(id) { picker.close(); picker.picked(id) }
    }

    Deferred {
        when: picker.open
        sourceComponent: Item {
            id: panel
            width: parent.width
            implicitHeight: body.implicitHeight + Theme.space5 * 2

            readonly property string query: search.text.trim().toLowerCase()
            readonly property var recent: Apps.recent.filter(a => _found(a.name, [a.appId]))
            readonly property var installedFound: Apps.installed.filter(a => _found(a.name, a.ids))
            function _found(name, ids) {
                return !query || name.toLowerCase().includes(query) || ids.some(id => id.toLowerCase().includes(query))
            }
            Connections {
                target: picker
                function onStarted() { search.text = ""; search.forceActiveFocus() }
            }

            Rectangle {
                anchors.fill: parent
                anchors.margins: Theme.washInset
                radius: Theme.washRadius
                color: Theme.fill
            }
            Column {
                id: body
                x: Theme.rowInset
                y: Theme.space5
                width: parent.width - Theme.rowInset * 2
                spacing: Theme.space3

                Item {
                    width: parent.width
                    height: search.height
                    Txt { id: heading; anchors.verticalCenter: parent.verticalCenter; text: picker.t.addApp; variant: "heading" }
                    SearchField {
                        id: search
                        objectName: "appPickerSearch"
                        x: heading.width + Theme.space4
                        width: parent.width - x - cancel.width - Theme.space2
                        clearText: Words.clear
                        placeholderText: picker.t.search
                    }
                    Button { id: cancel; anchors.right: parent.right; text: Words.cancel; variant: "ghost"; onClicked: picker.close(visualFocus) }
                }

                // The lists scroll in a frame of their own, so the ways to add
                // an app they miss stay in view.
                Item {
                    width: parent.width
                    height: Math.min(lists.implicitHeight, picker.listHeight)
                    clip: true
                    Flickable {
                        id: listsView
                        anchors.fill: parent
                        contentHeight: lists.implicitHeight
                        boundsBehavior: Flickable.StopAtBounds
                        WheelScroll {}
                        T.ScrollBar.vertical: ScrollBar {}
                        Column {
                            id: lists
                            width: listsView.width
                            spacing: Theme.space3
                            Txt { visible: panel.recent.length > 0; text: picker.t.recent; variant: "small"; tone: "secondary" }
                            RowList {
                                id: recentList
                                width: parent.width
                                values: panel.recent
                                keyOf: a => a.appId
                                delegate: FoundAppRow {
                                    required property string key
                                    required property int index
                                    app: recentList.entry(key)
                                    first: index === 0
                                    detail: picker._detail(app)
                                    onClicked: picker._choose(app.entry, { name: app.name, icon: app.icon, ids: [app.appId] })
                                }
                            }

                            Txt { text: picker.t.installed; variant: "small"; tone: "secondary" }
                            Column {
                                id: installedColumn
                                width: parent.width
                                RowList {
                                    id: installedList
                                    width: parent.width
                                    values: panel.installedFound.slice(0, picker.shownInstalled)
                                    keyOf: a => a.ids.join("|")
                                    delegate: FoundAppRow {
                                        required property string key
                                        required property int index
                                        app: installedList.entry(key)
                                        first: index === 0
                                        detail: picker._detail(app)
                                        onClicked: picker._choose(app.entry, { name: app.name, icon: app.icon, ids: app.ids })
                                    }
                                }
                                Reveal {
                                    open: Apps.scanning || panel.installedFound.length === 0
                                    EmptyState { compact: true; title: Apps.scanning ? picker.t.scanning : picker.t.noMatch }
                                }
                                Reveal {
                                    open: panel.installedFound.length > picker.shownInstalled
                                    Txt {
                                        x: Theme.rowInset
                                        topPadding: Theme.space2
                                        bottomPadding: Theme.space2
                                        text: picker.t.moreInstalled(panel.installedFound.length - picker.shownInstalled)
                                        variant: "small"
                                        tone: "secondary"
                                    }
                                }
                            }
                        }
                    }
                }

                Txt { text: picker.t.notListed; variant: "small"; tone: "secondary" }
                Row {
                    width: parent.width
                    spacing: Theme.space3
                    Button {
                        id: switchButton
                        text: picker.t.switchToIt
                        iconName: "mouse-pointer-click"
                        busy: Apps.capture === "waiting"
                        onClicked: Apps.capture === "waiting" ? Apps.cancelCapture() : Apps.captureNext(5)
                    }
                    Txt {
                        width: parent.width - switchButton.width - parent.spacing
                        anchors.verticalCenter: parent.verticalCenter
                        text: Apps.capture === "waiting" ? picker.t.switching(Apps.captureCountdown)
                            : Apps.capture === "failed" ? picker.t.switchFailed : picker.t.switchHelp
                        variant: "small"
                        tone: Apps.capture === "failed" ? "negative" : "secondary"
                        wrapMode: Text.WordWrap
                    }
                }
                Row {
                    width: parent.width
                    spacing: Theme.space3
                    Button {
                        id: matchButton
                        text: picker.t.matchByText
                        iconName: "text-search"
                        onClicked: { picker.matching = !picker.matching; matchError.text = "" }
                    }
                    Txt {
                        width: parent.width - matchButton.width - parent.spacing
                        anchors.verticalCenter: parent.verticalCenter
                        text: picker.t.matchHelp
                        variant: "small"
                        tone: "secondary"
                        wrapMode: Text.WordWrap
                    }
                }
                Reveal {
                    open: picker.matching
                    width: parent.width
                    Column {
                        width: parent.width
                        spacing: Theme.space2
                        Row {
                            width: parent.width
                            spacing: Theme.space3
                            SegmentedControl {
                                id: kind
                                options: [{ id: "name", label: picker.t.byName }, { id: "title", label: picker.t.byTitle }]
                                currentId: picker.matchKind
                                onActivated: id => picker.matchKind = id
                            }
                            TextField {
                                id: matchText
                                width: parent.width - kind.width - addMatch.width - parent.spacing * 2
                                placeholderText: picker.t.matchPlaceholder
                                onAccepted: addMatch.clicked()
                            }
                            Button {
                                id: addMatch
                                text: picker.t.add
                                enabled: matchText.text.trim().length > 0
                                onClicked: {
                                    const added = Apps.add({ name: matchText.text.trim(), matches: [{ kind: picker.matchKind, value: matchText.text.trim() }] })
                                    matchError.text = Schema.apps.refusals[added.refusal] || ""
                                    if (added.id) { matchText.text = ""; picker.close(); picker.picked(added.id) }
                                }
                            }
                        }
                        Txt { id: matchError; visible: text.length > 0; variant: "small"; tone: "negative"; width: parent.width; wrapMode: Text.WordWrap }
                    }
                }
            }
        }
    }
}
