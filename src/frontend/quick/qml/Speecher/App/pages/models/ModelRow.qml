pragma ComponentBehavior: Bound
import QtQuick
import Speecher.Theme
import Speecher.Controls
import Speecher.Backend
import Speecher.Wording
import Speecher.App

// One model in Models' catalog: its name and tag (Backup 2, Suggested for
// this computer), its ratings, languages and download size, then the one
// action that moves it on and a menu of the rest, and its note under the
// name. Where it is in its job's order decides the action (ModelChoice
// writes it): the first's model reads In use, or Can't run with Fix; any
// other reads Use, or Download and use, or Check sign-in and use, a
// download's progress while one runs. In a narrow row the action moves
// under the note.
Item {
    id: row

    required property var entry          // a ModelText.catalogRows row
    required property string role
    property bool first: false
    // Fix, and Set up for a server or runner, open the service's panel.
    signal panelRequested()
    signal languagesRequested(Item at, var codes)

    readonly property var t: ModelText.modelsPage
    readonly property string service: entry.service
    readonly property int place: ModelText.order(role).indexOf(service)
    readonly property bool chosen: place >= 0 && ModelText.entryModel(role, service) === entry.model
    readonly property var running: ModelText.running(role)
    // A backup runs while the first can't.
    readonly property bool runs: chosen && !!running && running.id === service
    readonly property var pending: ModelChoice.pending[role]
    readonly property bool waiting: !!pending && pending.service === service && pending.model === entry.model
    readonly property bool downloaded: !entry.local || Models.downloaded.includes(entry.model)
    readonly property var progress: entry.local ? Models.downloads[entry.model]
        : entry.pull && Models.pull.running && Models.pull.tag === entry.model
          ? (Models.pull.totalBytes ? Models.pull.completedBytes / Models.pull.totalBytes : 0) : undefined
    readonly property bool downloading: progress !== undefined
    readonly property bool tooLarge: !!entry.local && entry.local.fit === "tooLarge" && !downloaded
    readonly property string need: ModelChoice.needs(role, service, entry.model)
    readonly property bool cleanupOff: role === "refinement" && Settings.values.refinementEnabled === false
    readonly property string groupLabel: ModelText.group(ModelText.cardOf(service)).label

    // The one action, in the order a model moves through them.
    readonly property string action: chosen && place === 0 ? (runs || !ModelText.firstCantRun(role) ? "inUse" : "cantRun")
        : runs ? "inUse"
        : downloading ? "progress"
        : waiting && pending.job === "signIn" ? "checking"
        : tooLarge ? "tooLarge" : "button"
    readonly property var _actions: ["button", "inUse", "cantRun", "progress", "checking", "tooLarge"]
    readonly property string tag: chosen && place > 0 ? t.backup(place)
        : entry.local && Models.suggestedModel === entry.model || entry.pull ? ModelText.suggested : ""

    // The menu: what else can be done with it here.
    readonly property var menuItems: {
        const items = []
        if (chosen && place > 0) items.push({ id: "remove", label: t.removeBackup, icon: "x" })
        if (!chosen && place > 0) items.push({ id: "setModel", label: t.useAsModel(groupLabel), icon: "replace" })
        if (place < 0 && need !== "setUp" && !tooLarge) items.push({ id: "backup", label: t.addBackup, icon: "plus" })
        if (entry.local && !downloaded && !downloading && !tooLarge) items.push({ id: "download", label: t.download, icon: "download" })
        if (downloading) items.push({ id: "cancel", label: t.cancelDownload, icon: "circle-x" })
        if (entry.local && downloaded && !(chosen && place === 0)) items.push({ id: "delete", label: t.deleteDownload, icon: "trash-2" })
        return items
    }
    function picked(id) {
        if (id === "remove") ModelChoice.removeBackup(role, service)
        else if (id === "setModel") ModelChoice.setModel(role, service, entry.model)
        else if (id === "backup") ModelChoice.addBackup(role, service, entry.model)
        else if (id === "download") Models.download(entry.model)
        else if (id === "cancel") entry.pull ? Models.cancelPull() : Models.cancel(entry.model)
        else if (id === "delete") confirmingDelete = true
    }
    function act() {
        if (need === "setUp") panelRequested()
        else ModelChoice.choose(role, service, entry.model)
    }
    property bool confirmingDelete: false

    // Wide: the facts, the action and the menu on the right. Narrow: the
    // facts stay there and the action and menu go under the note.
    // A row with none of them (most cleanup models) keeps its action on
    // the right.
    readonly property bool hasFacts: !!entry.bars || entry.languages.length > 0 || entry.sizeBytes > 0
    readonly property int _factsWidth: hasFacts ? ratings.width + languages.width + size.width + facts.spacing * 2 : 0
    readonly property bool narrow: width - Theme.rowInset * 2 - _factsWidth - actionSlot.width < 240

    width: parent ? parent.width : 0
    implicitHeight: body.height + Theme.space3 * 2 + confirm.height
    objectName: "modelRow_" + entry.key
    SearchLanding { rowIds: [row.entry.key]; target: row; onLanded: flash.restart() }

    Rectangle {
        visible: !row.first
        x: Theme.rowInset
        width: parent.width - Theme.rowInset * 2
        height: 1
        color: Theme.rule
    }
    // Where a search landed.
    Rectangle {
        anchors.fill: parent
        anchors.margins: Theme.washInset
        radius: Theme.washRadius
        color: Theme.fill
        opacity: 0
        SequentialAnimation on opacity {
            id: flash
            running: false
            Ease { to: 1; duration: Theme.base }
            Ease { to: 0; duration: Theme.ms(900); curve: Theme.easeInOut }
        }
    }

    Column {
        id: body
        x: Theme.rowInset
        y: Theme.space3
        width: row.width - Theme.rowInset * 2 - row._factsWidth - (row.narrow ? 0 : actionSlot.width) - Theme.space4
        spacing: 2
        Row {
            spacing: Theme.space2
            width: parent.width
            Txt { id: name; text: row.entry.name; variant: "label"; strong: true; elide: Text.ElideRight
                  width: Math.min(implicitWidth, parent.width - (tagText.visible ? tagText.width + parent.spacing : 0)) }
            Txt { id: tagText; visible: text.length > 0; text: row.tag; variant: "small"; tone: "secondary"; anchors.baseline: name.baseline }
        }
        Txt {
            width: parent.width
            visible: text.length > 0
            text: row.entry.note
            variant: "small"
            tone: "secondary"
            wrapMode: Text.WordWrap
        }
        Item {
            visible: row.narrow
            width: parent.width
            height: row.narrow ? actionSlot.height + Theme.space2 : 0
        }
    }

    Row {
        id: facts
        visible: row.hasFacts
        anchors.right: parent.right
        anchors.rightMargin: Theme.rowInset + (row.narrow ? 0 : actionSlot.width)
        y: Theme.space3
        spacing: Theme.space3
        Item {
            id: ratings
            width: 164
            height: Math.max(bars.height, 20)
            RatingBars { id: bars; bars: row.entry.bars || []; visible: !!row.entry.bars; pipWidth: 6
                         color: row.action === "inUse" ? Theme.accent : Theme.textSecondary }
        }
        LinkedText {
            id: languages
            objectName: "modelLanguages"
            width: 84
            plainText: row.entry.languages.length ? ModelText.languageCount(row.entry.languages) : ""
            link: ModelText.languageLink(row.entry.languages)
            variant: "small"
            tone: "secondary"
            elide: Text.ElideRight
            onActivated: row.languagesRequested(languages, row.entry.languages)
        }
        Txt {
            id: size
            width: 64
            text: row.entry.sizeBytes ? ModelText.size(row.entry.sizeBytes) : ""
            variant: "small"
            tone: "secondary"
        }
    }

    Row {
        id: actionSlot
        x: row.narrow ? Theme.rowInset : row.width - Theme.rowInset - width
        y: row.narrow ? body.y + body.height - height : Theme.space3 - 6
        spacing: Theme.space1

        Switcher {
            id: switcher
            width: 160
            currentIndex: row._actions.indexOf(row.action)
            Item {
                implicitHeight: Theme.controlHeight
                Button {
                    objectName: "modelAction"
                    x: row.narrow ? 0 : parent.width - width
                    size: "small"
                    text: row.need === "download" || row.need === "pull" ? row.t.downloadAndUse
                        : row.need === "signIn" ? row.t.checkAndUse
                        : row.need === "setUp" ? row.t.setUp : row.t.use
                    onClicked: row.act()
                }
            }
            Item {
                implicitHeight: Theme.controlHeight
                Row {
                    x: row.narrow ? 0 : parent.width - width
                    anchors.verticalCenter: parent.verticalCenter
                    spacing: Theme.space1
                    Icon { visible: !row.cleanupOff; name: "check"; size: 15; color: Theme.accent; anchors.verticalCenter: parent.verticalCenter }
                    Txt { text: row.cleanupOff ? row.t.firstInOrder : row.t.inUse; variant: "label"
                          tone: row.cleanupOff ? "tertiary" : "accent"; anchors.verticalCenter: parent.verticalCenter }
                }
            }
            Item {
                implicitHeight: Theme.controlHeight
                Row {
                    x: row.narrow ? 0 : parent.width - width
                    anchors.verticalCenter: parent.verticalCenter
                    spacing: Theme.space2
                    StatusText { text: row.t.cantRunShort; tone: "warning"; anchors.verticalCenter: parent.verticalCenter }
                    Button { objectName: "modelFix"; text: Words.fix; size: "small"; onClicked: row.panelRequested() }
                }
            }
            Column {
                spacing: Theme.space1
                topPadding: 4
                // A plain line: it changes every tick, too often for
                // MorphText's roll to settle.
                Txt { text: Words.percent(row.progress || 0); variant: "mono"; tone: "secondary" }
                ProgressBar { width: parent.width; value: row.progress || 0 }
            }
            Item {
                implicitHeight: Theme.controlHeight
                StatusText { x: row.narrow ? 0 : parent.width - width; anchors.verticalCenter: parent.verticalCenter
                             text: ModelText.checking; busy: true }
            }
            Item {
                implicitHeight: Theme.controlHeight
                Txt { x: row.narrow ? 0 : parent.width - width; anchors.verticalCenter: parent.verticalCenter
                      text: ModelText.tooLarge; variant: "small"; tone: "tertiary" }
            }
        }
        // An empty menu keeps its place, so the actions make a column.
        Item {
            width: 28
            height: Theme.controlHeight
            IconButton {
                objectName: "modelMenu"
                anchors.centerIn: parent
                visible: row.menuItems.length > 0
                iconName: "ellipsis"
                size: 28
                tooltip: Words.more
                onClicked: menu.open()
                Menu {
                    id: menu
                    items: row.menuItems
                    onPicked: id => row.picked(id)
                }
            }
        }
    }

    // Delete download asks first, as This computer's library does.
    InlineConfirm {
        id: confirm
        y: body.y + body.height + Theme.space3
        width: parent.width
        open: row.confirmingDelete && row.downloaded
        text: ModelText.deleteQuestion(row.entry.name)
        detail: ModelText.deleteBody
        confirmText: ModelText.deleteModel
        cancelText: Words.cancel
        onCancelled: row.confirmingDelete = false
        onConfirmed: {
            row.confirmingDelete = false
            ModelChoice.deleteDownload(row.entry.model)
        }
    }
}
