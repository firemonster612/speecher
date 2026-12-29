pragma ComponentBehavior: Bound
import QtQuick
import Speecher.Theme
import Speecher.Controls
import Speecher.Backend
import Speecher.Wording
import Speecher.App
import "words.js" as T

// Whether Speecher is ready to dictate, as Home's session card and setup's
// Ready step show it: one line while everything passes; otherwise every
// check with its fix, in two groups, what dictation needs and what it works
// without. A check's row is its HealthRow, the one its own page shows; the
// microphone, the speech service and pasting, which are not System.checks,
// come as items. Each permission pasting relies on is a check row of its own
// with what it turns on and its fix; pasting is a row only for what has no
// check, or for words that stay on the clipboard by choice. Each row opens the setting it is about, and a speech
// service that can't run has a Fix that opens its Services card. Everything
// reads Settings, System and Models as they show the settings, so setup's
// draft shows here too.
Column {
    id: root
    objectName: "readiness"

    // In setup: no Run setup again, and a link leads back to the assistant.
    property bool inSetup: false
    // Opens what a row is about, a page and the row on it to land on.
    property var openRow: (pageId, rowId) => Navigation.follow(pageId, rowId, inSetup ? "setup" : "")

    readonly property var t: T.text

    // The delivery steps, and the needs of those that are on which this
    // computer lacks now.
    readonly property var steps: System.deliverySteps
    readonly property var waiting: Schema.pasting.waitingNeeds(steps)
    // With nothing to deliver the words, dictation is for nothing.
    readonly property bool pastingNeeded: System.pastingOutcome === "nothing"
    // The check each missing need has, by check id: accessibility and the
    // virtual keyboard. Each is a row of its own, with what it turns on and
    // its fix.
    readonly property var waitingChecks: waiting.map(n => Schema.pasting.needs[n].check).filter(c => c)
    // Every check that applies here, by id, in two groups: what dictation
    // can't start without (a check core marks needed, or a need of the steps
    // while nothing else delivers) and what it works without. Microphone
    // access is the Microphone row's, and the virtual keyboard shows while a
    // step that is on relies on it.
    readonly property bool pressRelies: steps.some(s => s.on && s.needs.includes("virtualKeyboard"))
    readonly property var checks: System.checks.filter(c => Health.applies(c) && c.id !== "microphoneAccess"
                                                             && (c.id !== "virtualKeyboardHealth" || pressRelies))
    function isNeeded(c) {
        return c.needed || (pastingNeeded && waitingChecks.includes(c.id)) || (c.id === "globalShortcuts" && noShortcut)
    }
    // One can be set and isn't.
    readonly property bool noShortcut: Health.find(System.checks, "globalShortcuts").reason === "notSet"
    readonly property var neededChecks: checks.filter(c => isNeeded(c)).map(c => c.id)
    readonly property var optionalChecks: checks.filter(c => !isNeeded(c)).map(c => c.id)

    // Which speech service runs, and what is said of it, as the sidebar's
    // status says it.
    readonly property var working: DictationStatus.runner
    readonly property string speechState: DictationStatus.speechState
    readonly property var speechService: DictationStatus.speechService
    // While no service works and the first's problem is a sign-in, a model,
    // a runner or a server, the row opens that service's panel on Models,
    // and its Fix opens the fix sheet over the page.
    readonly property bool speechFixable: !working && !!speechService && ModelText.hasFix(speechService)
    readonly property var speechItem: ({
        id: "speech", title: ModelText.viewLabel("speech"), state: speechState,
        page: "models", row: speechFixable ? ModelText.panelRow("speech", speechService.id) : "",
        status: DictationStatus.speechStatus,
        fixLabel: speechFixable ? Words.fix : "", fixService: speechFixable ? speechService.id : ""
    })
    // The microphone, one row: access first, with its fix, then whether
    // the one chosen is there.
    readonly property var access: Health.find(System.checks, "microphoneAccess")
    readonly property bool accessFails: !Health.passes(access)
    readonly property var microphoneItem: ({
        id: "microphone", title: t.microphone, page: "audio", row: accessFails ? "microphoneAccess" : "audioDevice",
        state: accessFails ? access.state : !Audio.hasMicrophones || Microphones.deviceMissing ? "missing" : "ok",
        status: accessFails ? Health.status(access)
              : !Audio.hasMicrophones ? Schema.row("audioDevice").noneLabel
              : Microphones.deviceMissing ? Schema.row("audioDevice").missingLabel : Microphones.deviceName,
        help: accessFails ? Health.failure(access) || Health.detail(access) : "",
        fixLabel: accessFails ? Health.fix(access) : "",
        fixCheck: "microphoneAccess"
    })
    // Pasting, one row while a step that is on waits for a tool, which has
    // no check of its own (Wayland's clipboard helpers), or while the words
    // stay on the clipboard by choice: where they end up, and what is
    // missing by name with how to get it.
    readonly property var toolsWaiting: waiting.filter(n => !Schema.pasting.needs[n].check)
    readonly property var pastingItem: ({
        id: "pasting", title: Schema.page("pasting").title, page: "pasting", row: "",
        state: pastingNeeded ? "off" : "attention",
        status: Schema.pasting.outcomes[System.pastingOutcome],
        help: [t.needs(toolsWaiting.map(n => Schema.pasting.needs[n].label))]
            .concat(toolsWaiting.map(n => Schema.pasting.needs[n].repair || "")).filter(s => s).join(" ")
    })
    readonly property bool pastingDegraded: toolsWaiting.length > 0
                                            || (System.pastingOutcome !== "delivers" && waitingChecks.length === 0)
    readonly property int optionalOff: checks.filter(c => optionalChecks.includes(c.id) && !Health.passes(c)).length + optionalItems.length
    readonly property var neededItems: [microphoneItem, speechItem].concat(pastingDegraded && pastingNeeded ? [pastingItem] : [])
    readonly property var optionalItems: pastingDegraded && !pastingNeeded ? [pastingItem] : []

    // What dictation needs and doesn't have, as a caption names it, from the
    // same results as the rows. Not a shortcut: Start dictation needs none.
    readonly property var missing: checks.filter(c => c.needed && !Health.passes(c)).map(c => Schema.row(c.id).label.toLowerCase())
        .concat(accessFails ? [Schema.row("microphoneAccess").label.toLowerCase()] : [],
                !Audio.hasMicrophones ? [t.aMicrophone] : Microphones.deviceMissing ? [t.yourMicrophone] : [],
                speechState === "attention" ? [t.aSpeechService] : [],
                pastingNeeded ? [t.aWayToDeliver] : [])
    // Without microphone access or a microphone nothing can start; with no
    // working speech service it can, to try again, but isn't ready.
    readonly property bool cantStart: accessFails || checks.some(c => c.needed && !Health.passes(c)) || !Audio.hasMicrophones
    readonly property bool blocked: missing.length > 0
    readonly property bool allPass: !blocked && checks.every(Health.passes) && microphoneItem.state === "ok"
                                    && speechState === "ok" && !pastingDegraded

    // The fold opens for a landing on a row in it, which lands itself.
    function _land() { if (optionalChecks.includes(Navigation.pendingRow)) optional.open = true }
    Component.onCompleted: _land()
    Connections { target: Navigation; function onPendingRowChanged() { root._land() } }

    width: parent ? parent.width : implicitWidth

    component Checks: RowList {
        id: checkList
        // Nothing here stops dictation, so its states stay in plain ink.
        property bool optional: false
        delegate: HealthRow {
            id: checkRow
            objectName: "readiness_" + key
            required property string key
            required property int index
            first: checkRow.index === 0 && checkList.first
            statusTone: checkList.optional || Health.settledHere(check) ? "neutral" : States.tone(check.state ?? "")
            rowId: checkRow.key
            clickable: true
            // Off, accessibility says everything it turns on, as the line
            // other pages show links here.
            help: Health.failure(checkRow.check)
                  || (checkRow.key === "desktopAccessibility" && !Health.passes(checkRow.check)
                      ? Schema.pasting.accessibilityNotice(System.identifiesAppsWithoutAccessibility)
                      : Health.detail(checkRow.check))
            onClicked: root.openRow(checkRow.spec.page, checkRow.spec.opens || checkRow.spec.id)
            AccessibilityMenu { offered: checkRow.key === "desktopAccessibility" }
        }
    }
    component Items: RowList {
        id: items
        delegate: SettingRow {
            id: itemRow
            objectName: "readiness_" + key
            required property string key
            required property int index
            readonly property var item: items.entry(key)
            first: itemRow.index === 0 && items.first
            title: itemRow.item.title
            help: itemRow.item.help || ""
            clickable: true
            onClicked: root.openRow(itemRow.item.page, itemRow.item.row || "")
            Row {
                spacing: Theme.space3
                StateText { text: itemRow.item.status; stateId: itemRow.item.state; anchors.verticalCenter: parent.verticalCenter }
                Button {
                    visible: !!itemRow.item.fixLabel
                    text: itemRow.item.fixLabel || ""
                    size: "small"
                    anchors.verticalCenter: parent.verticalCenter
                    onClicked: itemRow.item.fixService ? sheet.openFor("speech", itemRow.item.fixService)
                                                       : System.fix(itemRow.item.fixCheck)
                }
            }
        }
    }

    Reveal {
        open: root.allPass
        SettingRow {
            first: true
            title: root.t.allWorking
            Button { visible: !root.inSetup; text: root.t.runSetupAgain; size: "small"; onClicked: Settings.act("runSetup") }
        }
    }
    Reveal {
        open: !root.allPass
        Column {
            width: parent.width
            Checks { values: root.neededChecks }
            Items { values: root.neededItems; first: root.neededChecks.length === 0 }
            Reveal {
                open: root.optionalChecks.length + root.optionalItems.length > 0
                Disclosure {
                    id: optional
                    objectName: "readinessOptional"
                    title: root.t.optional
                    trailingText: root.optionalOff > 0 ? root.t.off(root.optionalOff) : ""
                    Checks { values: root.optionalChecks; optional: true }
                    Items { values: root.optionalItems }
                }
            }
            SettingRow {
                shown: !root.inSetup
                title: root.t.setupAssistant
                help: root.t.setupAgainHelp
                Button { text: root.t.runSetupAgain; size: "small"; onClicked: Settings.act("runSetup") }
            }
        }
    }

    FixSheet { id: sheet; over: root }
}
