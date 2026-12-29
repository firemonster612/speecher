pragma ComponentBehavior: Bound
import QtQuick
import Speecher.Theme
import Speecher.Controls
import Speecher.Backend
import Speecher.Wording
import Speecher.App

// One model in Models' catalog: its name and badges, ratings, languages
// and download size, one action and a menu of the rest. Under the note,
// each model in the order shows its own choices. Its place in the order
// decides the action. A cleanup model reads In use, or Can't run with Fix,
// or Use, which checks the sign-in first where it is unknown, or Download and
// use. A speech model has several jobs, so it reads Use for… once it can run,
// and until then only what it needs: Download or Set up, or nothing while the
// group's heading offers the sign-in. A download's progress
// has Cancel beside it. The ratings
// and the action stay on the right; in a narrow row the languages and size go
// under the note. Its group decides which cells it shows and hands it the
// widest name among its rows, from which every row goes narrow alike, so a
// group's rows line up.
Item {
    id: row

    required property var entry          // a ModelsCatalog.catalogRows row
    required property string role
    // { ratings, languages, size }: the cells the group's rows show, empty
    // where this row has no value.
    required property var columns
    // The widest name or badge of the group's rows (ServiceGroup.widestName).
    required property real widestName
    property bool first: false
    // Fix, and Set up for a server or runner, open the service's panel.
    signal panelRequested()
    signal languagesRequested(Item at, var codes)

    readonly property var t: ModelsCatalog.words
    readonly property string service: entry.service
    readonly property int place: ModelText.order(role).indexOf(service)
    readonly property bool chosen: place >= 0 && ModelText.entryModel(role, service) === entry.model
    readonly property var running: ModelText.running(role)
    // A backup runs while the first can't.
    readonly property bool runs: chosen && !!running && running.id === service
    readonly property var pending: ModelChoice.pending[role]
    readonly property bool waiting: !!pending && pending.service === service && pending.model === entry.model
    readonly property bool downloaded: !entry.download || ModelText.isDownloaded(entry.download)
    readonly property var progress: entry.download ? Models.downloads[entry.download]
        : entry.pull && Models.pull.running && Models.pull.tag === entry.model ? ModelText.pullFraction : undefined
    readonly property bool downloading: progress !== undefined
    readonly property bool tooLarge: !!entry.local && entry.local.fit === "tooLarge" && !downloaded
    readonly property string need: ModelChoice.needs(role, service, entry.model)
    readonly property bool browserLogin: need === "setUp" && ModelText.usesChatGpt(service) && Accounts.chatGpt.available
        && (!chosen || ModelText.signInNeeded(role, service))
    // A speech model has more than one job to take, which Use for… offers; a
    // line under its name says those it has.
    readonly property bool severalJobs: role === "speech"
    readonly property bool dictates: chosen && place === 0
    readonly property bool duringCalls: severalJobs && MeetingModels.uses(MeetingModels.during, service, entry.model)
    readonly property bool afterCalls: severalJobs && MeetingModels.uses(MeetingModels.after, service, entry.model)
    readonly property var jobs: !severalJobs ? [] : [dictates ? MeetingModels.t.dictation : "", duringCalls ? MeetingModels.t.during : "",
                                                     afterCalls ? MeetingModels.t.after : ""].filter(job => job.length > 0)
    readonly property var jobItems: [
        { id: "dictation", label: MeetingModels.t.dictation, icon: dictates ? "check" : "" },
        { id: "during", label: MeetingModels.t.during, icon: duringCalls ? "check" : "",
          enabled: MeetingModels.canDuring(service), help: MeetingModels.canDuring(service) ? "" : MeetingModels.t.cantLive },
        { id: "after", label: MeetingModels.t.after, icon: afterCalls ? "check" : "" }
    ]
    function useFor(job) {
        if (job === "dictation") ModelChoice.choose(role, service, entry.model)
        else MeetingModels.choose(job, service, entry.model)
    }
    // What a speech model needs before it can take a job.
    readonly property bool unusable: severalJobs && need !== ""
    // Held back by its service's sign-in alone, which the group's heading
    // offers once for all its rows.
    readonly property bool held: unusable && (need === "signIn" || browserLogin)
    readonly property bool signedOut: need === "signIn" && ModelText.serviceOf(role, service).state === "signedOut"
    readonly property string problem: entry.download && !downloaded && !downloading ? ModelText.downloadProblem(entry.download) : ""
    readonly property bool cleanupOff: role === "refinement" && Settings.values.refinementEnabled === false
    readonly property string groupLabel: ModelText.groupLabel(role, service)

    // The one action, in the order a model moves through them.
    readonly property string action: downloading ? "progress"
        : waiting && pending.job === "chatGpt" ? "checking"
        : browserLogin || (unusable && !tooLarge) ? "button"
        : dictates && !runs && ModelText.firstCantRun(role) ? "cantRun"
        : !severalJobs && (dictates || runs) ? "inUse"
        : waiting && pending.job === "signIn" ? "checking"
        : tooLarge ? "tooLarge" : "button"
    readonly property string actionText: !severalJobs || unusable
        ? unusable ? need === "download" ? t.download : browserLogin || signedOut ? t.signIn : need === "signIn" ? t.checkSignIn : t.setUp
            : browserLogin ? t.signInAndUse
            : need === "download" || need === "pull" ? t.downloadAndUse
            : need === "setUp" ? t.setUp : t.use
        : MeetingModels.t.useFor
    readonly property var _actions: ["button", "inUse", "cantRun", "progress", "checking", "tooLarge"]

    // The menu: what else can be done with it here.
    readonly property var menuItems: {
        const items = []
        if (entry.local) items.push({ id: "details", label: showingDetails ? t.hideDetails : t.details, icon: "info" })
        if (chosen && place > 0) items.push({ id: "remove", label: t.removeBackup, icon: "x" })
        if (!chosen && place > 0 && !tooLarge && !unusable) items.push({ id: "setModel", label: t.useAsModel(groupLabel), icon: "replace" })
        if (place < 0 && need !== "setUp" && !tooLarge && !unusable) items.push({ id: "backup", label: t.addBackup, icon: "plus" })
        if (!severalJobs && entry.download && !downloaded && !downloading && !tooLarge) items.push({ id: "download", label: t.download, icon: "download" })
        if (entry.download && downloaded) {
            const quickCleanup = ModelText.isQuickCleanup(service)
            const help = quickCleanup ? ModelChoice.quickCleanupDeleteHelp : ""
            if (quickCleanup || !(chosen && place === 0))
                items.push({ id: "delete", label: t.deleteDownload, icon: "trash-2", enabled: !help, help: help })
        }
        return items
    }
    function picked(id) {
        if (id === "details") showingDetails = !showingDetails
        else if (id === "remove") ModelChoice.removeBackup(role, service)
        else if (id === "setModel") ModelChoice.setModel(role, service, entry.model)
        else if (id === "backup") ModelChoice.addBackup(role, service, entry.model)
        else if (id === "download") Models.download(entry.download)
        else if (id === "delete") confirmingDelete = true
    }
    function act() {
        if (unusable) {
            if (need === "download") Models.download(entry.download)
            else if (need === "signIn" && !signedOut) ModelText.checkSignIn(role, service)
            else {
                panelRequested()
                if (browserLogin) Accounts.startChatGpt()
            }
            return
        }
        if (need !== "setUp") return ModelChoice.choose(role, service, entry.model)
        panelRequested()
        if (!browserLogin) return
        if (chosen && place === 0) Accounts.startChatGpt()
        else ModelChoice.signInAndUse(role, service, entry.model)
    }
    property bool confirmingDelete: false
    property bool showingDetails: false

    // The ratings, the action and the menu are always on the right. The
    // languages and size sit between them where there is room, and in a narrow
    // row go under the note.
    readonly property bool hasDetails: columns.languages || columns.size
    readonly property int _ratingsWidth: columns.ratings ? ratings.width + Theme.space3 : 0
    // The action column's width in a wide row, the same for a job's rows so
    // the switch to narrow doesn't move it. Use for… is a short button.
    readonly property int _actionWidth: severalJobs ? 120 : 160
    readonly property int _wideActionWidth: _actionWidth + Theme.space1 + 28
    // Narrow once the group's widest name or badge would not fit beside the
    // facts and the action. A row's height never enters the calculation.
    // The details' width in a wide row, whichever layout is on.
    readonly property int wideDetailsWidth: (columns.languages ? 84 + Theme.space3 : 0) + (columns.size ? 64 + Theme.space3 : 0)
    readonly property bool narrow: hasDetails && width - Theme.rowInset * 2 - _ratingsWidth - wideDetailsWidth - _wideActionWidth - Theme.space4 < Math.max(200, widestName)

    // The name column, or the ratings beside it where they are taller.
    readonly property real _summaryHeight: Math.max(body.y - Theme.space3 + body.height, columns.ratings ? ratings.height : 0, actionSlot.height - Theme.space2)
    readonly property real _contentHeight: _summaryHeight + controls.height + details.height

    width: parent ? parent.width : 0
    implicitHeight: _contentHeight + Theme.space3 * 2 + confirm.height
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
            PropertyAction { value: 1 }
            PauseAnimation { duration: Theme.ms(900) }
            Ease { to: 0; duration: Theme.ms(400) }
        }
    }

    Column {
        id: body
        x: Theme.rowInset
        // The name's line is centred on the action's.
        y: Theme.space3 + Math.max(0, (24 - modelName.implicitHeight) / 2)
        width: row.width - Theme.rowInset * 2 - row._wideActionWidth - Theme.space4 - row._ratingsWidth - (row.narrow ? 0 : row.wideDetailsWidth)
        spacing: 2
        Flow {
            spacing: Theme.space2
            width: parent.width
            Txt {
                id: modelName
                width: Math.min(implicitWidth, parent.width)
                text: row.entry.name
                variant: "label"
                strong: true
                wrapMode: Text.Wrap
            }
            Repeater {
                model: ModelsCatalog.rowTags(row.role, row.entry)
                Badge {
                    required property var modelData
                    text: modelData.text
                    tone: modelData.tone
                }
            }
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
            id: detailsSlot
            visible: row.narrow
            width: parent.width
            height: cells.height
        }
        Txt {
            objectName: "modelProblem"
            width: parent.width
            visible: text.length > 0
            text: row.problem
            variant: "small"
            tone: "warning"
            wrapMode: Text.WordWrap
        }
        Row {
            visible: row.jobs.length > 0
            width: parent.width
            spacing: Theme.space1
            Icon { name: "check"; size: 13; color: Theme.positive; y: 1 }
            Txt {
                objectName: "modelJobs"
                width: parent.width - 13 - parent.spacing
                text: row.jobs.join(". ")
                variant: "small"
                tone: "positive"
                wrapMode: Text.WordWrap
            }
        }
    }

    Reveal {
        id: controls
        x: Theme.rowInset
        y: Theme.space3 + row._summaryHeight
        width: row.width - Theme.rowInset * 2
        open: row.chosen && !!(choices.item as ServiceChoiceRow)?.hasControls
        Deferred {
            id: choices
            when: row.chosen
            sourceComponent: ServiceChoiceRow {
                compact: true
                role: row.role
                modelData: row.service
                place: row.place
                onEdited: (field, value) => ModelChoice.setField(row.role, row.service, field, value)
            }
        }
    }

    Reveal {
        id: details
        x: Theme.rowInset
        y: controls.y + controls.height
        width: controls.width
        open: row.showingDetails
        Deferred {
            when: row.showingDetails
            sourceComponent: ModelDetails { entry: row.entry.local }
        }
    }

    Item {
        id: ratings
        visible: row.columns.ratings
        x: cells.wideX - Theme.space3 - width
        y: Theme.space3
        // The measures, their pips and the scores (RatingBars, compact).
        width: 178
        height: Math.max(bars.height, 20)
        RatingBars { id: bars; visible: !!row.entry.bars; bars: row.entry.bars || []; pipWidth: 6
                     color: row.action === "inUse" || row.jobs.length > 0 ? Theme.accent : Theme.textSecondary }
    }
    Row {
        id: cells
        // Where it starts in a wide row, and the ratings end in either.
        readonly property real wideX: row.width - Theme.rowInset - row._wideActionWidth - (row.narrow ? 0 : row.wideDetailsWidth)
        visible: row.hasDetails
        x: row.narrow ? Theme.rowInset : wideX
        y: row.narrow ? body.y + detailsSlot.y : Theme.space3
        spacing: Theme.space3
        LinkedText {
            id: languages
            objectName: "modelLanguages"
            visible: row.columns.languages && (!row.narrow || plainText.length > 0)
            width: row.narrow ? undefined : 84
            plainText: row.entry.languages.length ? ModelText.languageCount(row.entry.languages) : row.entry.languagesText || ""
            link: ModelText.languageLink(row.entry.languages)
            variant: "small"
            tone: "secondary"
            elide: Text.ElideRight
            onActivated: row.languagesRequested(languages, row.entry.languages)
        }
        Txt {
            id: size
            visible: row.columns.size
            width: row.narrow ? undefined : 64
            text: row.entry.sizeBytes ? ModelText.size(row.entry.sizeBytes) : ""
            variant: "small"
            tone: "secondary"
        }
    }

    Item {
        id: actionSlot
        x: row.width - Theme.rowInset - width
        y: Theme.space3 - 4
        width: row._actionWidth
        height: switcher.height

        // Beside the action, which ends on the card's inset.
        IconButton {
            objectName: "modelMenu"
            anchors.right: switcher.right
            anchors.rightMargin: switcher.implicitWidth > 0 ? switcher.implicitWidth + Theme.space1 : -6
            y: (Theme.controlHeight - height) / 2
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
        Switcher {
            id: switcher
            width: row._actionWidth
            currentIndex: row._actions.indexOf(row.action)
            // The first two are what most rows show; the rest are built when a
            // row first needs them.
            Item {
                implicitWidth: row.held ? 0 : actionButton.width
                implicitHeight: Theme.controlHeight
                Button {
                    id: actionButton
                    objectName: "modelAction"
                    x: parent.width - width
                    anchors.verticalCenter: parent.verticalCenter
                    size: "small"
                    enabled: !row.browserLogin || !Accounts.chatGpt.busy
                    visible: !row.held
                    readonly property bool asks: row.severalJobs && !row.unusable
                    text: row.actionText
                    onClicked: !asks ? row.act() : jobMenu.visible ? jobMenu.close() : jobMenu.open()
                    Menu {
                        id: jobMenu
                        objectName: "jobMenu"
                        minWidth: 250
                        items: row.jobItems
                        onPicked: id => row.useFor(id)
                    }
                }
            }
            Item {
                implicitWidth: inUse.width
                implicitHeight: Theme.controlHeight
                Row {
                    id: inUse
                    x: parent.width - width
                    anchors.verticalCenter: parent.verticalCenter
                    spacing: Theme.space1
                    Icon { visible: !row.cleanupOff; name: "check"; size: 15; color: Theme.accent; anchors.verticalCenter: parent.verticalCenter }
                    Txt { text: row.cleanupOff ? row.t.firstInOrder : ModelText.inUse; variant: "label"
                          tone: row.cleanupOff ? "tertiary" : "accent"; anchors.verticalCenter: parent.verticalCenter }
                }
            }
            Deferred {
                when: row.action === "cantRun"
                sourceComponent: Item {
                    implicitWidth: cantRun.width
                    implicitHeight: Theme.controlHeight
                    Row {
                        id: cantRun
                        x: parent.width - width
                        anchors.verticalCenter: parent.verticalCenter
                        spacing: Theme.space2
                        StatusText { text: row.t.cantRunShort; tone: "warning"; anchors.verticalCenter: parent.verticalCenter }
                        Button { objectName: "modelFix"; text: Words.fix; size: "small"; onClicked: row.panelRequested() }
                    }
                }
            }
            Deferred {
                when: row.action === "progress"
                sourceComponent: Column {
                    spacing: Theme.space1
                    Item {
                        width: row._actionWidth
                        height: cancel.height
                        Txt { text: Words.percent(row.progress || 0); variant: "mono"; tone: "secondary"; anchors.verticalCenter: parent.verticalCenter }
                        Button {
                            id: cancel
                            objectName: "modelCancel"
                            anchors.right: parent.right
                            size: "small"
                            text: Words.cancel
                            onClicked: row.entry.pull ? Models.cancelPull() : ModelChoice.cancelDownload(row.role, row.entry.download)
                        }
                    }
                    ProgressBar { width: row._actionWidth; value: row.progress || 0 }
                }
            }
            Deferred {
                when: row.action === "checking"
                sourceComponent: Item {
                    implicitWidth: checking.width
                    implicitHeight: Theme.controlHeight
                    StatusText { id: checking; x: parent.width - width; anchors.verticalCenter: parent.verticalCenter
                                 text: ModelText.checking; busy: true }
                }
            }
            Deferred {
                when: row.action === "tooLarge"
                sourceComponent: Item {
                    implicitWidth: tooLargeText.implicitWidth
                    implicitHeight: Math.max(Theme.controlHeight, tooLargeText.height)
                    Txt { id: tooLargeText; width: parent.width; anchors.verticalCenter: parent.verticalCenter
                          horizontalAlignment: Text.AlignRight; wrapMode: Text.WordWrap
                          text: ModelText.tooLarge; variant: "small"; tone: "tertiary" }
                }
            }
        }
    }

    // Delete download asks first, as This computer's library does.
    InlineConfirm {
        id: confirm
        y: Theme.space3 + row._contentHeight + Theme.space3
        width: parent.width
        open: row.confirmingDelete && row.downloaded
        text: ModelText.deleteQuestion(row.entry.name)
        detail: ModelText.deleteBody
        confirmText: ModelText.deleteModel
        cancelText: Words.cancel
        onCancelled: row.confirmingDelete = false
        onConfirmed: {
            row.confirmingDelete = false
            ModelChoice.deleteDownload(row.role, row.service, row.entry.download)
        }
    }
}
